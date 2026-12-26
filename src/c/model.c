#include "model.h"
#include "utf8.h"
#include <string.h>

// Persistent storage layout (schema 1). Each value <= PERSIST_DATA_MAX_LENGTH.
#define SCHEMA_VERSION 1
#define PK_SCHEMA 1
#define PK_META 2          // Meta
#define PK_BOT_BASE 10     // one Bot per key: 10..10+MAX_BOTS-1
#define PK_THREAD_HDR 30   // ThreadHdr
#define PK_THREAD_BASE 31  // thread bytes: 31..31+THREAD_CHUNKS-1
#define THREAD_CHUNKS 8
#define THREAD_STORE_BYTES (THREAD_CHUNKS * PERSIST_DATA_MAX_LENGTH)

typedef struct {
  uint8_t version;
  uint8_t count;
  uint8_t link;
  uint8_t reserved;
  char last_id[ID_BYTES];
} Meta;

typedef struct {
  uint8_t version;
  uint8_t state;
  uint16_t len;
  char id[ID_BYTES];
} ThreadHdr;

void model_init(Model *m) {
  memset(m, 0, sizeof(*m));
  m->link = LINK_LOADING;
  m->chat_state = CHAT_ONLINE;
  thread_rx_reset(&m->rx);
}

static void reparse(Model *m) {
  m->msg_count = thread_parse(m->thread_buf, m->thread_len, m->msgs, MAX_MSGS);
}

void model_load(Model *m) {
  if (!persist_exists(PK_SCHEMA) || persist_read_int(PK_SCHEMA) != SCHEMA_VERSION) return;
  Meta meta;
  if (persist_get_size(PK_META) == (int)sizeof(meta) &&
      persist_read_data(PK_META, &meta, sizeof(meta)) == (int)sizeof(meta) &&
      meta.version == SCHEMA_VERSION && meta.count <= MAX_BOTS) {
    int n = 0;
    for (int i = 0; i < meta.count; i++) {
      Bot b;
      if (persist_get_size(PK_BOT_BASE + i) != (int)sizeof(b)) break;
      if (persist_read_data(PK_BOT_BASE + i, &b, sizeof(b)) != (int)sizeof(b)) break;
      b.id[ID_BYTES - 1] = '\0';
      b.name[NAME_BYTES - 1] = '\0';
      if (b.id[0] == '\0') break;
      m->bots[n++] = b;
    }
    m->count = n;
    meta.last_id[ID_BYTES - 1] = '\0';
    memcpy(m->last_id, meta.last_id, ID_BYTES);
    if (n > 0) {
      m->link = LINK_OK;
      m->from_cache = true;
    }
    int li = model_index_of(m, m->last_id);
    m->selected = li >= 0 ? li : 0;
  }

  ThreadHdr h;
  if (persist_get_size(PK_THREAD_HDR) == (int)sizeof(h) &&
      persist_read_data(PK_THREAD_HDR, &h, sizeof(h)) == (int)sizeof(h) &&
      h.version == SCHEMA_VERSION && h.len <= THREAD_STORE_BYTES) {
    size_t got = 0;
    bool ok = true;
    while (got < h.len) {
      uint32_t key = PK_THREAD_BASE + (uint32_t)(got / PERSIST_DATA_MAX_LENGTH);
      size_t want = h.len - got;
      if (want > PERSIST_DATA_MAX_LENGTH) want = PERSIST_DATA_MAX_LENGTH;
      int r = persist_read_data(key, m->thread_buf + got, want);
      if (r != (int)want) { ok = false; break; }
      got += want;
    }
    if (ok) {
      // Data saved before separators were preserved contains NUL where RS was.
      for (size_t i = 0; i < h.len; i++) {
        if (m->thread_buf[i] == '\0') m->thread_buf[i] = THREAD_RS;
      }
      m->thread_len = utf8_trim_partial_tail(m->thread_buf, h.len);
      m->thread_buf[m->thread_len] = '\0';
      h.id[ID_BYTES - 1] = '\0';
      memcpy(m->thread_id, h.id, ID_BYTES);
      // A state that was mid-flight when the app closed is stale now.
      m->chat_state = (h.state == CHAT_UNCERTAIN) ? CHAT_UNCERTAIN : CHAT_ONLINE;
      reparse(m);
    } else {
      m->thread_len = 0;
      m->thread_buf[0] = '\0';
    }
  }
}

void model_mark_dirty(Model *m) { m->dirty = true; }

void model_flush(Model *m) {
  if (!m->dirty) return;
  m->dirty = false;
  persist_write_int(PK_SCHEMA, SCHEMA_VERSION);

  Meta meta;
  memset(&meta, 0, sizeof(meta));
  meta.version = SCHEMA_VERSION;
  meta.count = (uint8_t)m->count;
  meta.link = (uint8_t)m->link;
  memcpy(meta.last_id, m->last_id, ID_BYTES);
  persist_write_data(PK_META, &meta, sizeof(meta));
  for (int i = 0; i < m->count; i++) {
    persist_write_data(PK_BOT_BASE + i, &m->bots[i], sizeof(Bot));
  }
  for (int i = m->count; i < MAX_BOTS; i++) {
    if (persist_exists(PK_BOT_BASE + i)) persist_delete(PK_BOT_BASE + i);
  }

  size_t len = m->thread_len;
  if (len > THREAD_STORE_BYTES) {
    // Keep the newest bytes, starting at a record boundary if possible.
    size_t cut = len - THREAD_STORE_BYTES;
    size_t i = cut;
    while (i < len && m->thread_buf[i] != THREAD_RS) i++;
    if (i < len) i++;
    else i = cut;
    while (i < len && ((unsigned char)m->thread_buf[i] & 0xC0) == 0x80) i++;
    memmove(m->thread_buf, m->thread_buf + i, len - i);
    len -= i;
    m->thread_len = len;
    m->thread_buf[len] = '\0';
    reparse(m);
  }
  ThreadHdr h;
  memset(&h, 0, sizeof(h));
  h.version = SCHEMA_VERSION;
  h.state = (uint8_t)m->chat_state;
  h.len = (uint16_t)len;
  memcpy(h.id, m->thread_id, ID_BYTES);
  persist_write_data(PK_THREAD_HDR, &h, sizeof(h));
  // thread_parse replaced record separators (RS) with NUL terminators in
  // memory. Store RS again so a restored thread still splits into records.
  size_t off = 0;
  uint8_t chunk[PERSIST_DATA_MAX_LENGTH];
  while (off < len) {
    size_t n = len - off;
    if (n > PERSIST_DATA_MAX_LENGTH) n = PERSIST_DATA_MAX_LENGTH;
    for (size_t i = 0; i < n; i++) {
      char c = m->thread_buf[off + i];
      chunk[i] = (uint8_t)(c == '\0' ? THREAD_RS : c);
    }
    persist_write_data(PK_THREAD_BASE + (uint32_t)(off / PERSIST_DATA_MAX_LENGTH), chunk, n);
    off += n;
  }
}

int model_index_of(const Model *m, const char *id) {
  if (!id || !id[0]) return -1;
  for (int i = 0; i < m->count; i++) {
    if (strncmp(m->bots[i].id, id, ID_BYTES) == 0) return i;
  }
  return -1;
}

void model_bots_begin(Model *m, int link, int total) {
  m->incoming_active = true;
  m->incoming_link = (link >= 0 && link <= LINK_MAX) ? link : LINK_LOADING;
  m->incoming_total = (total < 0) ? 0 : (total > MAX_BOTS ? MAX_BOTS : total);
  m->incoming_mask = 0;
  memset(m->incoming, 0, sizeof(m->incoming));
  if (m->incoming_link != LINK_OK) m->incoming_total = 0;
}

bool model_bots_item(Model *m, int idx, int total, const char *id, const char *name) {
  if (!m->incoming_active || !id || !id[0]) return false;
  if (idx < 0 || idx >= m->incoming_total || idx >= MAX_BOTS) return false;
  if (total != m->incoming_total && !(total > MAX_BOTS && m->incoming_total == MAX_BOTS)) return false;
  utf8_copy(m->incoming[idx].id, ID_BYTES, id);
  utf8_copy(m->incoming[idx].name, NAME_BYTES, (name && name[0]) ? name : "Grok Bot");
  m->incoming_mask |= (uint8_t)(1u << idx);
  return true;
}

bool model_bots_commit(Model *m) {
  if (!m->incoming_active) return false;
  uint8_t want = (uint8_t)((1u << m->incoming_total) - 1u);
  if (m->incoming_total == 8) want = 0xFF;
  if ((m->incoming_mask & want) != want) return false;   // incomplete: keep waiting
  m->incoming_active = false;

  bool changed = m->from_cache || m->count != m->incoming_total || m->link != m->incoming_link;
  for (int i = 0; !changed && i < m->incoming_total; i++) {
    if (strcmp(m->bots[i].id, m->incoming[i].id) || strcmp(m->bots[i].name, m->incoming[i].name)) changed = true;
  }
  char sel_id[ID_BYTES] = "";
  if (m->selected >= 0 && m->selected < m->count) memcpy(sel_id, m->bots[m->selected].id, ID_BYTES);
  memcpy(m->bots, m->incoming, sizeof(Bot) * (size_t)m->incoming_total);
  m->count = m->incoming_total;
  m->link = m->incoming_link;
  m->from_cache = false;
  int si = model_index_of(m, sel_id);
  if (si < 0) si = model_index_of(m, m->last_id);
  m->selected = si >= 0 ? si : 0;
  if (changed) model_mark_dirty(m);
  return changed;
}

void model_set_thread(Model *m, const char *id, const char *encoded, size_t len) {
  if (len > THREAD_BYTES - 1) len = utf8_trim_partial_tail(encoded, THREAD_BYTES - 1);
  if (encoded != m->thread_buf) memmove(m->thread_buf, encoded, len);
  m->thread_len = len;
  m->thread_buf[len] = '\0';
  utf8_copy(m->thread_id, ID_BYTES, id);
  reparse(m);
  model_mark_dirty(m);
}


// ---------- thread merge ----------

#define MERGE_MAX_RECS 64

typedef struct {
  char role;
  const char *text;
  uint16_t len;
} Rec;

static bool is_sep(char c, char sep) { return c == sep || c == '\0'; }

// Split buf into records. sep is RS for freshly received data, or NUL for a
// buffer that thread_parse already terminated in place.
static int split_records(const char *buf, size_t len, char sep, Rec *recs, int max) {
  int n = 0;
  size_t start = 0;
  for (size_t i = 0; i <= len; i++) {
    if (i == len || is_sep(buf[i], sep)) {
      if (i > start && n < max) {
        char role = buf[start];
        size_t ts = start;
        if (role == 'U' || role == 'A' || role == 'N') ts = start + 1;
        else role = 'A';
        recs[n].role = role;
        recs[n].text = buf + ts;
        recs[n].len = (uint16_t)(i - ts);
        n++;
      }
      start = i + 1;
    }
  }
  return n;
}

static bool rec_eq(const Rec *a, const Rec *b) {
  return a->role == b->role && a->len == b->len && memcmp(a->text, b->text, a->len) == 0;
}

// True if every record of a appears in b in the same order.
static bool is_subsequence(const Rec *a, int na, const Rec *b, int nb) {
  int j = 0;
  for (int i = 0; i < nb && j < na; i++) {
    if (rec_eq(&a[j], &b[i])) j++;
  }
  return j == na;
}

static bool held_contains(const Rec *held, int nh, const Rec *r) {
  for (int i = 0; i < nh; i++) {
    if (rec_eq(&held[i], r)) return true;
  }
  return false;
}

static size_t append_record(Model *m, const Rec *r) {
  size_t need = (size_t)r->len + 1 + (m->thread_len > 0 ? 1 : 0);
  if (need > THREAD_BYTES - 1) return 0;
  if (m->thread_len + need > THREAD_BYTES - 1) {
    size_t cut = 0;
    while (cut < m->thread_len && m->thread_len - cut + need > THREAD_BYTES - 1) {
      while (cut < m->thread_len && !is_sep(m->thread_buf[cut], THREAD_RS)) cut++;
      if (cut < m->thread_len) cut++;
    }
    memmove(m->thread_buf, m->thread_buf + cut, m->thread_len - cut);
    m->thread_len -= cut;
  }
  size_t p = m->thread_len;
  if (p > 0) m->thread_buf[p++] = THREAD_RS;
  m->thread_buf[p++] = r->role;
  memmove(m->thread_buf + p, r->text, r->len);
  p += r->len;
  m->thread_len = p;
  m->thread_buf[p] = '\0';
  return need;
}

void model_merge_thread(Model *m, const char *id, const char *encoded, size_t len) {
  bool same = id && m->thread_id[0] && strncmp(m->thread_id, id, ID_BYTES) == 0;
  if (!same || m->thread_len == 0 || m->msg_count == 0) {
    model_set_thread(m, id, encoded, len);
    return;
  }
  if (len > THREAD_BYTES - 1) len = utf8_trim_partial_tail(encoded, THREAD_BYTES - 1);

  static Rec held[MERGE_MAX_RECS];
  static Rec in[MERGE_MAX_RECS];
  // Held records are NUL-terminated by thread_parse; a locally appended
  // record keeps its leading RS, which is_sep treats as a separator too.
  int nh = split_records(m->thread_buf, m->thread_len, '\0', held, MERGE_MAX_RECS);
  int ni = split_records(encoded, len, THREAD_RS, in, MERGE_MAX_RECS);
  if (nh == 0) {
    model_set_thread(m, id, encoded, len);
    return;
  }
  if (ni == 0) return;                                   // nothing new: keep held
  if (is_subsequence(held, nh, in, ni)) {                 // incoming is newer/complete
    model_set_thread(m, id, encoded, len);
    return;
  }
  if (is_subsequence(in, ni, held, nh)) return;           // nothing new: keep held

  // Partial overlap: append incoming records after the largest suffix/prefix
  // overlap, skipping records already held.
  int k = nh < ni ? nh : ni;
  for (; k > 0; k--) {
    bool match = true;
    for (int j = 0; j < k; j++) {
      if (!rec_eq(&held[nh - k + j], &in[j])) { match = false; break; }
    }
    if (match) break;
  }
  // Copy incoming records to append into a scratch area? They point into
  // encoded, which may alias thread_buf. Copy encoded aside first if so.
  static char aside[THREAD_BYTES];
  if (encoded == m->thread_buf || (encoded > m->thread_buf && encoded < m->thread_buf + THREAD_BYTES)) {
    memcpy(aside, encoded, len);
    ni = split_records(aside, len, THREAD_RS, in, MERGE_MAX_RECS);
  }
  bool changed = false;
  for (int i = k; i < ni; i++) {
    if (k == 0 && held_contains(held, nh, &in[i])) continue;
    append_record(m, &in[i]);
    changed = true;
  }
  if (changed) {
    reparse(m);
    model_mark_dirty(m);
  }
}

void model_clear_thread(Model *m) {
  m->thread_len = 0;
  m->thread_buf[0] = '\0';
  m->msg_count = 0;
  m->thread_id[0] = '\0';
}

bool model_thread_has_user_text(const Model *m, const char *text) {
  for (int i = 0; i < m->msg_count; i++) {
    if (m->msgs[i].role == 'U' && strcmp(m->msgs[i].text, text) == 0) return true;
  }
  return false;
}

// Append a local optimistic user message (RS "U" text).
void model_add_local_user(Model *m, const char *text) {
  size_t tl = strlen(text);
  size_t need = tl + 2;
  if (need > THREAD_BYTES - 1) return;
  if (m->thread_len + need > THREAD_BYTES - 1) {
    // Drop oldest records until it fits.
    size_t cut = 0;
    while (cut < m->thread_len && m->thread_len - cut + need > THREAD_BYTES - 1) {
      while (cut < m->thread_len && m->thread_buf[cut] != THREAD_RS) cut++;
      if (cut < m->thread_len) cut++;
    }
    memmove(m->thread_buf, m->thread_buf + cut, m->thread_len - cut);
    m->thread_len -= cut;
  }
  size_t p = m->thread_len;
  if (p > 0) m->thread_buf[p++] = THREAD_RS;
  m->thread_buf[p++] = 'U';
  memcpy(m->thread_buf + p, text, tl);
  p += tl;
  m->thread_len = p;
  m->thread_buf[p] = '\0';
  reparse(m);
  model_mark_dirty(m);
}
