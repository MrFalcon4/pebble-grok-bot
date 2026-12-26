#include "comm.h"
#include "protocol.h"
#include "utf8.h"
#include <string.h>

#define INBOX_SIZE 1536
#define OUTBOX_SIZE 1024
#define OUT_RETRIES 3
#define HELLO_RETRY_MS 1500

typedef struct {
  bool used;
  uint8_t cmd;
  char id[ID_BYTES];
  char text[SEND_BYTES];
} OutReq;

static Model *s_m;
static char s_rx_id[ID_BYTES];   // bot id of the transfer being received
static CommHandler s_handler;
static bool s_connected;
static bool s_phone_ready;     // got anything from PKJS
static OutReq s_pending;       // request waiting for the outbox

static int s_out_tries;
static AppTimer *s_retry_timer;
static AppTimer *s_hello_timer;

static void notify(CommEvent ev) { if (s_handler) s_handler(ev); }

typedef enum { FLIGHT_NONE, FLIGHT_HELLO, FLIGHT_REQ } Flight;
static Flight s_flight;
static OutReq s_inflight;
static bool s_hello_needed = true;

static void send_hello(void);

// ---------- outbound ----------

static bool out_begin(DictionaryIterator **it) {
  AppMessageResult r = app_message_outbox_begin(it);
  if (r != APP_MSG_OK) APP_LOG(APP_LOG_LEVEL_WARNING, "outbox_begin failed: %d", (int)r);
  return r == APP_MSG_OK;
}

static void pump_out(void);

static void retry_cb(void *ctx) {
  s_retry_timer = NULL;
  pump_out();
}

static void schedule_retry(uint32_t ms) {
  if (!s_retry_timer) s_retry_timer = app_timer_register(ms, retry_cb, NULL);
}

// hello goes first; then at most one pending request (latest wins).
static void pump_out(void) {
  if (s_flight != FLIGHT_NONE || !s_connected) return;
  if (s_hello_needed) {
    DictionaryIterator *it;
    if (!out_begin(&it)) { schedule_retry(500); return; }
    dict_write_uint8(it, MESSAGE_KEY_hello, 1);
    if (app_message_outbox_send() == APP_MSG_OK) {
      s_flight = FLIGHT_HELLO;
    } else {
      schedule_retry(500);
    }
    return;
  }
  if (!s_pending.used) return;
  DictionaryIterator *it;
  if (!out_begin(&it)) { schedule_retry(400); return; }
  dict_write_uint8(it, MESSAGE_KEY_cmd, s_pending.cmd);
  if (s_pending.id[0]) dict_write_cstring(it, MESSAGE_KEY_id, s_pending.id);
  if (s_pending.cmd == WCMD_SEND) dict_write_cstring(it, MESSAGE_KEY_text, s_pending.text);
  if (app_message_outbox_send() == APP_MSG_OK) {
    s_flight = FLIGHT_REQ;
    s_inflight = s_pending;
  } else if (++s_out_tries < OUT_RETRIES) {
    schedule_retry(400);
  } else {
    s_pending.used = false;
  }
}

static bool queue_req(uint8_t cmd, const char *id, const char *text) {
  if (!s_connected) return false;
  s_pending.used = true;
  s_pending.cmd = cmd;
  utf8_copy(s_pending.id, ID_BYTES, id ? id : "");
  utf8_copy(s_pending.text, SEND_BYTES, text ? text : "");
  s_out_tries = 0;
  pump_out();
  return true;
}

bool comm_send_open(const char *id) { return queue_req(WCMD_OPEN, id, NULL); }
bool comm_send_text(const char *id, const char *text) {
  if (!text || !text[0]) return false;
  return queue_req(WCMD_SEND, id, text);
}
bool comm_send_check(const char *id) { return queue_req(WCMD_CHECK, id, NULL); }
void comm_send_leave(void) { queue_req(WCMD_LEAVE, NULL, NULL); }

static void hello_cb(void *ctx) {
  s_hello_timer = NULL;
  if (!s_phone_ready && s_connected) {
    s_hello_needed = true;
    pump_out();
    s_hello_timer = app_timer_register(HELLO_RETRY_MS * 2, hello_cb, NULL);
  }
}

static void send_hello(void) {
  s_hello_needed = true;
  pump_out();
  if (!s_hello_timer) s_hello_timer = app_timer_register(HELLO_RETRY_MS * 2, hello_cb, NULL);
}

static void out_sent(DictionaryIterator *it, void *ctx) {
  Flight f = s_flight;
  s_flight = FLIGHT_NONE;
  if (f == FLIGHT_HELLO) s_hello_needed = false;
  // Clear only if no newer request replaced the one in flight.
  if (f == FLIGHT_REQ && s_pending.used && s_pending.cmd == s_inflight.cmd &&
      strcmp(s_pending.id, s_inflight.id) == 0 && strcmp(s_pending.text, s_inflight.text) == 0) {
    s_pending.used = false;
  }
  pump_out();
}

static void out_failed(DictionaryIterator *it, AppMessageResult reason, void *ctx) {
  Flight f = s_flight;
  s_flight = FLIGHT_NONE;
  APP_LOG(APP_LOG_LEVEL_WARNING, "outbox failed: %d", (int)reason);
  if (f == FLIGHT_REQ && ++s_out_tries >= OUT_RETRIES) s_pending.used = false;
  schedule_retry(500);
}

// ---------- inbound ----------

static const char *tuple_str(const DictionaryIterator *iter, uint32_t key, size_t max_len) {
  Tuple *t = dict_find(iter, key);
  if (!t || t->type != TUPLE_CSTRING || t->length == 0 || t->length > max_len) return NULL;
  if (((const char *)t->value)[t->length - 1] != '\0') return NULL;
  return t->value->cstring;
}

static bool tuple_int(const DictionaryIterator *iter, uint32_t key, int32_t *out) {
  Tuple *t = dict_find(iter, key);
  if (!t) return false;
  switch (t->type) {
    case TUPLE_INT:
    case TUPLE_UINT:
      if (t->length == 1) *out = t->value->uint8;
      else if (t->length == 2) *out = t->value->uint16;
      else if (t->length == 4) *out = (int32_t)t->value->uint32;
      else return false;
      if (t->type == TUPLE_INT) {
        if (t->length == 1) *out = t->value->int8;
        else if (t->length == 2) *out = t->value->int16;
      }
      return true;
    default:
      return false;
  }
}

static void handle_thread_done(void) {
  Model *m = s_m;
  if (!m->rx.complete) return;
  model_merge_thread(m, s_rx_id, m->rx.buf, m->rx.len);
  notify(COMM_EV_THREAD);
}

static void in_received(DictionaryIterator *iter, void *ctx) {
  Model *m = s_m;
  s_phone_ready = true;
  int32_t cmd;
  if (!tuple_int(iter, MESSAGE_KEY_cmd, &cmd)) return;
  int32_t v, idx, total, seq, part, parts;

  switch (cmd) {
    case PCMD_BOTS:
      if (!tuple_int(iter, MESSAGE_KEY_status, &v) || !tuple_int(iter, MESSAGE_KEY_total, &total)) return;
      model_bots_begin(m, (int)v, (int)total);
      if (m->incoming_total == 0 && model_bots_commit(m)) notify(COMM_EV_BOTS);
      else if (m->incoming_total == 0) notify(COMM_EV_BOTS);
      return;

    case PCMD_BOT: {
      if (!tuple_int(iter, MESSAGE_KEY_idx, &idx) || !tuple_int(iter, MESSAGE_KEY_total, &total)) return;
      const char *id = tuple_str(iter, MESSAGE_KEY_id, ID_BYTES);
      const char *name = tuple_str(iter, MESSAGE_KEY_name, NAME_BYTES * 2);
      if (!id) return;
      if (!model_bots_item(m, (int)idx, (int)total, id, name)) return;
      if (model_bots_commit(m)) notify(COMM_EV_BOTS);
      return;
    }

    case PCMD_THREAD: {
      if (!tuple_int(iter, MESSAGE_KEY_seq, &seq) || !tuple_int(iter, MESSAGE_KEY_parts, &parts)) return;
      const char *id = tuple_str(iter, MESSAGE_KEY_id, ID_BYTES);
      if (!id) return;
      if (!thread_rx_begin(&m->rx, seq, (int)parts)) return;
      utf8_copy(s_rx_id, ID_BYTES, id);
      if (tuple_int(iter, MESSAGE_KEY_status, &v) && v >= 0 && v <= CHAT_MAX) m->chat_state = (int)v;
      m->note[0] = '\0';
      if (parts == 0) {
        model_merge_thread(m, id, "", 0);
        notify(COMM_EV_THREAD);
      }
      return;
    }

    case PCMD_CHUNK: {
      if (!tuple_int(iter, MESSAGE_KEY_seq, &seq) || !tuple_int(iter, MESSAGE_KEY_part, &part)) return;
      Tuple *t = dict_find(iter, MESSAGE_KEY_text);
      if (!t || t->type != TUPLE_CSTRING || t->length == 0 || t->length > CHUNK_BYTES + 1) return;
      if (((const char *)t->value)[t->length - 1] != '\0') return;
      if (!thread_rx_chunk(&m->rx, seq, (int)part, t->value->cstring, (size_t)t->length - 1)) {
        APP_LOG(APP_LOG_LEVEL_WARNING, "chunk rejected seq=%ld part=%ld", (long)seq, (long)part);
        return;
      }
      handle_thread_done();
      return;
    }

    case PCMD_STATE: {
      const char *id = tuple_str(iter, MESSAGE_KEY_id, ID_BYTES);
      if (!id || strncmp(id, m->thread_id, ID_BYTES) != 0) return;
      if (tuple_int(iter, MESSAGE_KEY_status, &v) && v >= 0 && v <= CHAT_MAX) m->chat_state = (int)v;
      const char *note = tuple_str(iter, MESSAGE_KEY_text, NOTE_BYTES * 2);
      utf8_copy(m->note, NOTE_BYTES, note ? note : "");
      notify(COMM_EV_STATE);
      return;
    }
    default:
      return;
  }
}

static void in_dropped(AppMessageResult reason, void *ctx) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "inbox dropped: %d", (int)reason);
}

static void conn_changed(bool connected) {
  bool was = s_connected;
  s_connected = connected;
  if (connected && !was) {
    s_phone_ready = false;
    send_hello();
  }
  notify(COMM_EV_CONN);
}

bool comm_connected(void) { return s_connected; }

void comm_init(Model *m, CommHandler handler) {
  s_m = m;
  s_handler = handler;
  memset(&s_pending, 0, sizeof(s_pending));
  app_message_register_inbox_received(in_received);
  app_message_register_inbox_dropped(in_dropped);
  app_message_register_outbox_sent(out_sent);
  app_message_register_outbox_failed(out_failed);
  AppMessageResult r = app_message_open(INBOX_SIZE, OUTBOX_SIZE);
  if (r != APP_MSG_OK) APP_LOG(APP_LOG_LEVEL_ERROR, "app_message_open failed: %d", (int)r);
  connection_service_subscribe((ConnectionHandlers){ .pebble_app_connection_handler = conn_changed });
  s_connected = connection_service_peek_pebble_app_connection();
  send_hello();
  APP_LOG(APP_LOG_LEVEL_INFO, "comm: inbox=%d outbox=%d connected=%d heap used=%u free=%u",
          INBOX_SIZE, OUTBOX_SIZE, (int)s_connected, (unsigned)heap_bytes_used(), (unsigned)heap_bytes_free());
}

void comm_deinit(void) {
  connection_service_unsubscribe();
  if (s_retry_timer) app_timer_cancel(s_retry_timer);
  if (s_hello_timer) app_timer_cancel(s_hello_timer);
  s_retry_timer = s_hello_timer = NULL;
  s_handler = NULL;
}
