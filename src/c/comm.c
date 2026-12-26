#include "comm.h"
#include "protocol.h"
#include "utf8.h"
#include <string.h>

#define INBOX_SIZE 1024
#define OUTBOX_SIZE 768
#define OUT_RETRIES 3
#define HELLO_BASE_MS 1500
#define HELLO_MAX_MS 10000

typedef struct {
  bool used;
  char id[ID_BYTES];
  char text[SEND_BYTES];
} OutSend;

typedef struct {
  bool used;
  uint8_t cmd;
  char id[ID_BYTES];
} OutNav;

static const uint32_t s_retry_delays[] = { 250, 600, 1200 };

static Model *s_m;
static char s_active_id[ID_BYTES]; // bot currently open on the watch
static char s_rx_id[ID_BYTES];     // bot id of the transfer being received
static int s_rx_state;             // chat state received with PCMD_THREAD
static bool s_rx_has_state;
static CommHandler s_handler;
static bool s_connected;
static bool s_phone_ready;         // got anything from PKJS

static OutSend s_pending_send;     // never overwritten by nav commands
static OutNav s_pending_nav;       // OPEN / CHECK / LEAVE (latest wins)
static uint16_t s_send_gen;
static uint16_t s_nav_gen;

static int s_out_tries;
static uint32_t s_hello_delay = HELLO_BASE_MS;
static AppTimer *s_retry_timer;
static AppTimer *s_hello_timer;

static void notify(CommEvent ev) { if (s_handler) s_handler(ev); }

typedef enum { FLIGHT_NONE, FLIGHT_HELLO, FLIGHT_SEND, FLIGHT_NAV } Flight;
static Flight s_flight;
static uint16_t s_flight_gen;
static bool s_hello_needed = true;

static void send_hello(void);
static void pump_out(void);

// ---------- outbound ----------

static bool out_begin(DictionaryIterator **it) {
  AppMessageResult r = app_message_outbox_begin(it);
  if (r != APP_MSG_OK) APP_LOG(APP_LOG_LEVEL_WARNING, "outbox_begin failed: %d", (int)r);
  return r == APP_MSG_OK;
}

static void cancel_retry(void) {
  if (s_retry_timer) {
    app_timer_cancel(s_retry_timer);
    s_retry_timer = NULL;
  }
}

static void cancel_hello(void) {
  if (s_hello_timer) {
    app_timer_cancel(s_hello_timer);
    s_hello_timer = NULL;
  }
}

static void retry_cb(void *ctx) {
  s_retry_timer = NULL;
  pump_out();
}

static void schedule_retry(uint32_t ms) {
  if (!s_connected) return;
  if (!s_retry_timer) s_retry_timer = app_timer_register(ms, retry_cb, NULL);
}

static uint32_t retry_delay_for(int attempt) {
  int idx = attempt > 0 ? attempt - 1 : 0;
  int max_idx = (int)(sizeof(s_retry_delays) / sizeof(s_retry_delays[0])) - 1;
  if (idx > max_idx) idx = max_idx;
  return s_retry_delays[idx];
}

static void fail_pending_send(bool uncertain, const char *note) {
  if (!s_pending_send.used) return;
  char id[ID_BYTES];
  memcpy(id, s_pending_send.id, ID_BYTES);
  s_pending_send.used = false;
  s_out_tries = 0;
  if (s_m && strncmp(s_m->thread_id, id, ID_BYTES) == 0 && s_m->chat_state == CHAT_SENDING) {
    s_m->chat_state = uncertain ? CHAT_UNCERTAIN : CHAT_ERROR;
    utf8_copy(s_m->note, NOTE_BYTES, note);
    if (uncertain) model_mark_dirty_flags(s_m, MODEL_DIRTY_THREAD);
    notify(COMM_EV_STATE);
  }
}

static bool has_pending_work(void) {
  return s_hello_needed || s_pending_send.used || s_pending_nav.used;
}

// Priority: hello -> pending user send -> latest nav command.
static void pump_out(void) {
  if (s_flight != FLIGHT_NONE || !s_connected) return;
  if (s_hello_needed) {
    DictionaryIterator *it;
    if (!out_begin(&it)) { schedule_retry(400); return; }
    dict_write_uint8(it, MESSAGE_KEY_hello, 1);
    if (app_message_outbox_send() == APP_MSG_OK) {
      s_flight = FLIGHT_HELLO;
    } else {
      schedule_retry(400);
    }
    return;
  }
  if (s_pending_send.used) {
    DictionaryIterator *it;
    if (!out_begin(&it)) { schedule_retry(retry_delay_for(s_out_tries + 1)); return; }
    dict_write_uint8(it, MESSAGE_KEY_cmd, WCMD_SEND);
    if (s_pending_send.id[0]) dict_write_cstring(it, MESSAGE_KEY_id, s_pending_send.id);
    dict_write_cstring(it, MESSAGE_KEY_text, s_pending_send.text);
    if (app_message_outbox_send() == APP_MSG_OK) {
      s_flight = FLIGHT_SEND;
      s_flight_gen = s_send_gen;
    } else if (++s_out_tries < OUT_RETRIES) {
      schedule_retry(retry_delay_for(s_out_tries));
    } else {
      fail_pending_send(false, "Could not reach phone");
    }
    return;
  }
  if (s_pending_nav.used) {
    DictionaryIterator *it;
    if (!out_begin(&it)) { schedule_retry(retry_delay_for(s_out_tries + 1)); return; }
    dict_write_uint8(it, MESSAGE_KEY_cmd, s_pending_nav.cmd);
    if (s_pending_nav.id[0]) dict_write_cstring(it, MESSAGE_KEY_id, s_pending_nav.id);
    if (app_message_outbox_send() == APP_MSG_OK) {
      s_flight = FLIGHT_NAV;
      s_flight_gen = s_nav_gen;
    } else if (++s_out_tries < OUT_RETRIES) {
      schedule_retry(retry_delay_for(s_out_tries));
    } else {
      s_pending_nav.used = false;
      s_out_tries = 0;
    }
  }
}

static bool queue_nav(uint8_t cmd, const char *id) {
  if (!s_connected) return false;
  s_pending_nav.used = true;
  s_pending_nav.cmd = cmd;
  utf8_copy(s_pending_nav.id, ID_BYTES, id ? id : "");
  s_nav_gen++;
  if (s_flight != FLIGHT_SEND) s_out_tries = 0;
  pump_out();
  return true;
}

bool comm_send_open(const char *id) {
  utf8_copy(s_active_id, ID_BYTES, id ? id : "");
  return queue_nav(WCMD_OPEN, id);
}

bool comm_send_text(const char *id, const char *text) {
  if (!s_connected || !id || !id[0] || !text || !text[0]) return false;
  if (s_pending_send.used) return false;
  s_pending_send.used = true;
  utf8_copy(s_pending_send.id, ID_BYTES, id);
  utf8_copy(s_pending_send.text, SEND_BYTES, text);
  s_send_gen++;
  s_out_tries = 0;
  pump_out();
  return true;
}

bool comm_send_check(const char *id) { return queue_nav(WCMD_CHECK, id); }

void comm_send_leave(void) {
  s_active_id[0] = '\0';
  queue_nav(WCMD_LEAVE, NULL);
}

static void hello_cb(void *ctx) {
  s_hello_timer = NULL;
  if (!s_phone_ready && s_connected) {
    s_hello_needed = true;
    pump_out();
    s_hello_delay = s_hello_delay < HELLO_MAX_MS / 2 ? s_hello_delay * 2 : HELLO_MAX_MS;
    s_hello_timer = app_timer_register(s_hello_delay, hello_cb, NULL);
  }
}

static void send_hello(void) {
  s_hello_needed = true;
  s_hello_delay = HELLO_BASE_MS;
  pump_out();
  cancel_hello();
  if (s_connected && !s_phone_ready) {
    s_hello_timer = app_timer_register(s_hello_delay, hello_cb, NULL);
  }
}

static void out_sent(DictionaryIterator *it, void *ctx) {
  Flight f = s_flight;
  uint16_t gen = s_flight_gen;
  s_flight = FLIGHT_NONE;
  s_out_tries = 0;
  if (f == FLIGHT_HELLO) {
    s_hello_needed = false;
  } else if (f == FLIGHT_SEND && s_pending_send.used && s_send_gen == gen) {
    s_pending_send.used = false;
  } else if (f == FLIGHT_NAV && s_pending_nav.used && s_nav_gen == gen) {
    s_pending_nav.used = false;
  }
  pump_out();
}

static bool failure_is_local(AppMessageResult reason) {
  return reason == APP_MSG_NOT_CONNECTED || reason == APP_MSG_APP_NOT_RUNNING ||
         reason == APP_MSG_BUSY || reason == APP_MSG_BUFFER_OVERFLOW ||
         reason == APP_MSG_OUT_OF_MEMORY || reason == APP_MSG_CLOSED;
}

static void out_failed(DictionaryIterator *it, AppMessageResult reason, void *ctx) {
  Flight f = s_flight;
  uint16_t gen = s_flight_gen;
  s_flight = FLIGHT_NONE;
  APP_LOG(APP_LOG_LEVEL_WARNING, "outbox failed: f=%d reason=%d", (int)f, (int)reason);
  if (f == FLIGHT_HELLO) {
    // Let hello_cb drive exponential backoff instead of hammering every 500ms.
    if (s_connected && !s_phone_ready && !s_hello_timer) {
      s_hello_timer = app_timer_register(s_hello_delay, hello_cb, NULL);
    }
    return;
  }
  if (f == FLIGHT_SEND) {
    if (s_pending_send.used && s_send_gen == gen) {
      if (++s_out_tries >= OUT_RETRIES || !s_connected) {
        bool uncertain = !failure_is_local(reason);
        fail_pending_send(uncertain, uncertain ? "Phone did not confirm" : "Could not reach phone");
      } else {
        schedule_retry(retry_delay_for(s_out_tries));
        return;
      }
    }
  } else if (f == FLIGHT_NAV) {
    if (s_pending_nav.used && s_nav_gen == gen) {
      if (++s_out_tries >= OUT_RETRIES || !s_connected) {
        s_pending_nav.used = false;
        s_out_tries = 0;
      } else {
        schedule_retry(retry_delay_for(s_out_tries));
        return;
      }
    }
  }
  if (has_pending_work()) schedule_retry(retry_delay_for(1));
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

static bool id_matches_active(const char *id) {
  return !s_active_id[0] || strncmp(s_active_id, id, ID_BYTES) == 0;
}

static void handle_thread_done(void) {
  Model *m = s_m;
  if (!m->rx.complete) return;
  if (!id_matches_active(s_rx_id)) return;
  if (s_rx_has_state) m->chat_state = s_rx_state;
  m->note[0] = '\0';
  model_merge_thread(m, s_rx_id, m->rx.buf, m->rx.len);
  notify(COMM_EV_THREAD);
}

static void in_received(DictionaryIterator *iter, void *ctx) {
  Model *m = s_m;
  if (!s_phone_ready) {
    s_phone_ready = true;
    cancel_hello();
  }
  int32_t cmd;
  if (!tuple_int(iter, MESSAGE_KEY_cmd, &cmd)) return;
  int32_t v, idx, total, seq, part, parts;

  switch (cmd) {
    case PCMD_BOTS:
      if (!tuple_int(iter, MESSAGE_KEY_status, &v) || !tuple_int(iter, MESSAGE_KEY_total, &total)) return;
      model_bots_begin(m, (int)v, (int)total);
      if (m->incoming_total == 0) {
        if (model_bots_commit(m) || m->count == 0) notify(COMM_EV_BOTS);
      }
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
      if (!id || !id_matches_active(id)) return;
      if (!thread_rx_begin(&m->rx, seq, (int)parts)) return;
      utf8_copy(s_rx_id, ID_BYTES, id);
      s_rx_has_state = tuple_int(iter, MESSAGE_KEY_status, &v) && v >= 0 && v <= CHAT_MAX;
      if (s_rx_has_state) s_rx_state = (int)v;
      if (parts == 0) {
        handle_thread_done();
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
      if (tuple_int(iter, MESSAGE_KEY_status, &v) && v >= 0 && v <= CHAT_MAX) {
        m->chat_state = (int)v;
        if (m->chat_state == CHAT_UNCERTAIN) model_mark_dirty_flags(m, MODEL_DIRTY_THREAD);
      }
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
  if (!connected) {
    cancel_retry();
    cancel_hello();
    if (s_pending_send.used) {
      bool in_flight = (s_flight == FLIGHT_SEND);
      fail_pending_send(in_flight, in_flight ? "Phone disconnected" : "No phone connected");
    }
    s_pending_nav.used = false;
  } else if (!was) {
    s_phone_ready = false;
    // Re-attach the open chat on reconnect in case PKJS restarted while offline.
    if (s_active_id[0]) {
      s_pending_nav.used = true;
      s_pending_nav.cmd = WCMD_OPEN;
      utf8_copy(s_pending_nav.id, ID_BYTES, s_active_id);
      s_nav_gen++;
    }
    send_hello();
  }
  notify(COMM_EV_CONN);
}

bool comm_connected(void) { return s_connected; }

void comm_init(Model *m, CommHandler handler) {
  s_m = m;
  s_handler = handler;
  s_active_id[0] = '\0';
  s_rx_id[0] = '\0';
  s_rx_has_state = false;
  s_flight = FLIGHT_NONE;
  s_phone_ready = false;
  memset(&s_pending_send, 0, sizeof(s_pending_send));
  memset(&s_pending_nav, 0, sizeof(s_pending_nav));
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
  cancel_retry();
  cancel_hello();
  s_handler = NULL;
}
