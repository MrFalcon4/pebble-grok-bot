#include "model.h"
#include "utf8.h"
#include <stdlib.h>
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

static bool is_sep(char c, char sep) { return c == sep || c == '\0'; }

void model_init(Model *m) {
  memset(m, 0, sizeof(*m));
  m->link = LINK_LOADING;
  m->chat_state = CHAT_ONLINE;
  thread_rx_reset(&m->rx);
}

static void reparse(Model *m) {
  m->msg_count = thread_parse(m->thread_buf, m->thread_len, m->msgs, MAX_MSGS);
  m->thread_rev++;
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

void model_mark_dirty_flags(Model *m, uint8_t flags) {
  m->dirty_mask |= flags;
  if (m->dirty_mask) m->dirty = true;
}

void model_mark_dirty(Model *m) {
  model_mark_dirty_flags(m, MODEL_DIRTY_ALL);
}

bool model_is_dirty(const Model *m) {
  return m->dirty || m->dirty_mask != 0;
}

void model_flush(Model *m) {
  if (!m->dirty && !m->dirty_mask) return;
  uint8_t mask = m->dirty_mask ? m->dirty_mask : MODEL_DIRTY_ALL;
  m->dirty = false;
  m->dirty_mask = 0;

  if (!persist_exists(PK_SCHEMA) || persist_read_int(PK_SCHEMA) != SCHEMA_VERSION) {
    persist_write_int(PK_SCHEMA, SCHEMA_VERSION);
  }

  if (mask & (MODEL_DIRTY_META | MODEL_DIRTY_BOTS)) {
    Meta meta;
    memset(&meta, 0, sizeof(meta));
    meta.version = SCHEMA_VERSION;
    meta.count = (uint8_t)m->count;
    meta.link = (uint8_t)m->link;
    memcpy(meta.last_id, m->last_id, ID_BYTES);
    persist_write_data(PK_META, &meta, sizeof(meta));
  }

  if (mask & MODEL_DIRTY_BOTS) {
    for (int i = 0; i < m->count; i++) {
      persist_write_data(PK_BOT_BASE + i, &m->bots[i], sizeof(Bot));
    }
    for (int i = m->count; i < MAX_BOTS; i++) {
      if (persist_exists(PK_BOT_BASE + i)) persist_delete(PK_BOT_BASE + i);
    }
  }

  if (mask & MODEL_DIRTY_THREAD) {
    // Persist the newest slice up to THREAD_STORE_BYTES without mutating the
    // live in-memory thread buffer (which holds up to THREAD_BYTES).
    size_t start = 0;
    size_t save_len = m->thread_len;
    if (save_len > THREAD_STORE_BYTES) {
      size_t cut = save_len - THREAD_STORE_BYTES;
      size_t i = cut;
      while (i < save_len && !is_sep(m->thread_buf[i], THREAD_RS)) i++;
      if (i < save_len) i++;
      else i = cut;
      while (i < save_len && ((unsigned char)m->thread_buf[i] & 0xC0) == 0x80) i++;
      start = i;
      save_len -= start;
    }
    ThreadHdr h;
    memset(&h, 0, sizeof(h));
    h.version = SCHEMA_VERSION;
    h.state = (uint8_t)m->chat_state;
    h.len = (uint16_t)save_len;
    memcpy(h.id, m->thread_id, ID_BYTES);
    persist_write_data(PK_THREAD_HDR, &h, sizeof(h));
    // thread_parse replaced record separators (RS) with NUL terminators in
    // memory. Store RS again so a restored thread still splits into records.
    size_t off = 0;
    uint32_t chunk_idx = 0;
    uint8_t chunk[PERSIST_DATA_MAX_LENGTH];
    while (off < save_len) {
      size_t n = save_len - off;
      if (n > PERSIST_DATA_MAX_LENGTH) n = PERSIST_DATA_MAX_LENGTH;
      for (size_t i = 0; i < n; i++) {
        char c = m->thread_buf[start + off + i];
        chunk[i] = (uint8_t)(c == '\0' ? THREAD_RS : c);
      }
      persist_write_data(PK_THREAD_BASE + chunk_idx, chunk, n);
      off += n;
      chunk_idx++;
    }
    for (uint32_t k = chunk_idx; k < THREAD_CHUNKS; k++) {
      if (persist_exists(PK_THREAD_BASE + k)) persist_delete(PK_THREAD_BASE + k);
    }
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

  // Never wipe a cached/known bot list when the phone reports transient LOADING.
  if (m->incoming_link == LINK_LOADING && m->count > 0) {
    m->from_cache = true;
    return false;
  }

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
  if (changed) model_mark_dirty_flags(m, MODEL_DIRTY_META | MODEL_DIRTY_BOTS);
  return changed;
}

void model_set_thread(Model *m, const char *id, const char *encoded, size_t len) {
  if (len > THREAD_BYTES - 1) len = utf8_trim_partial_tail(encoded, THREAD_BYTES - 1);
  if (encoded != m->thread_buf) memmove(m->thread_buf, encoded, len);
  m->thread_len = len;
  m->thread_buf[len] = '\0';
  utf8_copy(m->thread_id, ID_BYTES, id);
  reparse(m);
  model_mark_dirty_flags(m, MODEL_DIRTY_THREAD);
}


// ---------- thread merge ----------

#define MERGE_MAX_RECS 64

typedef struct {
  uint16_t off;
  uint16_t len;
  char role;
} Rec;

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
        recs[n].off = (uint16_t)ts;
        recs[n].len = (uint16_t)(i - ts);
        n++;
      }
      start = i + 1;
    }
  }
  return n;
}

static bool rec_eq(const char *abuf, const Rec *a, const char *bbuf, const Rec *b) {
  return a->role == b->role && a->len == b->len && memcmp(abuf + a->off, bbuf + b->off, a->len) == 0;
}

// True if every record of a appears in b in the same order.
static bool is_subsequence(const char *abuf, const Rec *a, int na, const char *bbuf, const Rec *b, int nb) {
  int j = 0;
  for (int i = 0; i < nb && j < na; i++) {
    if (rec_eq(abuf, &a[j], bbuf, &b[i])) j++;
  }
  return j == na;
}

static bool held_contains(const char *hbuf, const Rec *held, int nh, const char *ibuf, const Rec *r) {
  for (int i = 0; i < nh; i++) {
    if (rec_eq(hbuf, &held[i], ibuf, r)) return true;
  }
  return false;
}

static size_t append_record(Model *m, char role, const char *text, size_t text_len) {
  size_t need = text_len + 1 + (m->thread_len > 0 ? 1 : 0);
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
  m->thread_buf[p++] = role;
  memmove(m->thread_buf + p, text, text_len);
  p += text_len;
  m->thread_len = p;
  m->thread_buf[p] = '\0';
  return need;
}

// Older phone builds split one multi-paragraph reply on blank lines, so a
// restored watch cache can hold "Para1" and "Para2" as separate agent bubbles.
// If the phone now sends the rejoined reply, fold those fragments back together
// and keep the user's own messages in place.
static bool agent_eq(const char *hbuf, const Rec *held, const char *src, const Rec *in) {
  return held->len == in->len && memcmp(hbuf + held->off, src + in->off, in->len) == 0;
}

// True if held agents [begin, end) joined with "\n\n" equal the incoming reply.
static bool join_eq(const char *hbuf, const Rec *held, const int *agent_idx, int begin, int end,
                    const char *src, const Rec *in) {
  size_t pos = 0;
  int k;
  if (end <= begin) return false;
  for (k = begin; k < end; k++) {
    const Rec *r = &held[agent_idx[k]];
    if (k > begin) {
      if (pos + 2 > in->len || src[in->off + pos] != '\n' || src[in->off + pos + 1] != '\n') return false;
      pos += 2;
    }
    if (pos + r->len > in->len || memcmp(hbuf + r->off, src + in->off + pos, r->len) != 0) return false;
    pos += r->len;
  }
  return pos == in->len;
}

static bool try_regroup_split_replies(Model *m, const char *src, const Rec *held, int nh,
                                      const Rec *in, int ni) {
  int i;
  for (i = 0; i < ni; i++) {
    if (in[i].role != 'A') return false;
  }
  if (ni == 0 || nh == 0) return false;

  int agent_idx[MERGE_MAX_RECS];
  int na = 0;
  for (i = 0; i < nh; i++) {
    if (held[i].role == 'A') agent_idx[na++] = i;
  }
  if (na == 0) return false;

  int starts[MERGE_MAX_RECS];
  int ends[MERGE_MAX_RECS];
  int drop = -1;
  int matched = 0;
  bool regrouped = false;

  for (int start0 = 0; start0 < na; start0++) {
    int h = start0;
    int nmatch = 0;
    bool ok = true;
    bool did_join = false;
    for (i = 0; i < ni && ok; i++) {
      if (h >= na) break;
      int begin = h;
      if (agent_eq(m->thread_buf, &held[agent_idx[h]], src, &in[i])) {
        h++;
      } else {
        int end = h + 1;
        while (end <= na && !join_eq(m->thread_buf, held, agent_idx, begin, end, src, &in[i])) end++;
        if (end > na || end == begin + 1) { ok = false; break; }
        h = end;
        did_join = true;
      }
      if (nmatch >= MERGE_MAX_RECS) { ok = false; break; }
      starts[nmatch] = begin;
      ends[nmatch] = h;
      nmatch++;
    }
    if (ok && nmatch > 0 && h == na && did_join) {
      drop = start0;
      matched = nmatch;
      regrouped = true;
      break;
    }
  }
  if (!regrouped) return false;

  char *rebuilt = malloc(THREAD_BYTES);
  if (!rebuilt) return false;
  size_t p = 0;
  int ai = 0;
  int group = 0;
  for (i = 0; i < nh; i++) {
    char role = held[i].role;
    const char *text = m->thread_buf + held[i].off;
    uint16_t tlen = held[i].len;
    if (role == 'A') {
      if (ai < drop) { ai++; continue; }
      if (group < matched && ai == starts[group]) {
        text = src + in[group].off;
        tlen = in[group].len;
        int last = ends[group] - 1;
        ai++;
        while (ai <= last && i + 1 < nh && held[i + 1].role == 'A') {
          i++;
          ai++;
        }
        group++;
      } else {
        ai++;
      }
    }
    size_t need = (size_t)tlen + 1 + (p > 0 ? 1 : 0);
    if (p + need > THREAD_BYTES - 1) break;
    if (p > 0) rebuilt[p++] = THREAD_RS;
    rebuilt[p++] = role;
    memcpy(rebuilt + p, text, tlen);
    p += tlen;
  }
  for (i = matched; i < ni; i++) {
    size_t need = (size_t)in[i].len + 1 + (p > 0 ? 1 : 0);
    if (p + need > THREAD_BYTES - 1) break;
    if (p > 0) rebuilt[p++] = THREAD_RS;
    rebuilt[p++] = 'A';
    memcpy(rebuilt + p, src + in[i].off, in[i].len);
    p += in[i].len;
  }
  rebuilt[p] = '\0';
  model_set_thread(m, m->thread_id, rebuilt, p);
  free(rebuilt);
  return true;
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
  if (is_subsequence(m->thread_buf, held, nh, encoded, in, ni)) { // incoming is newer/complete
    model_set_thread(m, id, encoded, len);
    return;
  }
  if (is_subsequence(encoded, in, ni, m->thread_buf, held, nh)) return; // nothing new: keep held
  if (try_regroup_split_replies(m, encoded, held, nh, in, ni)) return;

  // Partial overlap: append incoming records after the largest suffix/prefix
  // overlap, skipping records already held.
  int k = nh < ni ? nh : ni;
  for (; k > 0; k--) {
    bool match = true;
    for (int j = 0; j < k; j++) {
      if (!rec_eq(m->thread_buf, &held[nh - k + j], encoded, &in[j])) { match = false; break; }
    }
    if (match) break;
  }

  // Precompute duplicates before append_record can shift m->thread_buf.
  uint64_t skip_mask = 0;
  if (k == 0) {
    for (int i = 0; i < ni; i++) {
      if (held_contains(m->thread_buf, held, nh, encoded, &in[i])) {
        skip_mask |= (1ULL << (unsigned)i);
      }
    }
  }

  // Copy encoded aside only in the rare case that it aliases m->thread_buf.
  const char *src = encoded;
  char *aside = NULL;
  if (encoded >= m->thread_buf && encoded < m->thread_buf + THREAD_BYTES) {
    aside = malloc(len);
    if (!aside) return;
    memcpy(aside, encoded, len);
    src = aside;
  }

  bool changed = false;
  for (int i = k; i < ni; i++) {
    if (k == 0 && (skip_mask & (1ULL << (unsigned)i))) continue;
    if (append_record(m, in[i].role, src + in[i].off, in[i].len) > 0) changed = true;
  }
  free(aside);
  if (changed) {
    reparse(m);
    model_mark_dirty_flags(m, MODEL_DIRTY_THREAD);
  }
}

void model_clear_thread(Model *m) {
  m->thread_len = 0;
  m->thread_buf[0] = '\0';
  m->msg_count = 0;
  m->thread_id[0] = '\0';
  m->thread_rev++;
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
  size_t need = tl + 1 + (m->thread_len > 0 ? 1 : 0);
  if (need > THREAD_BYTES - 1) return;
  if (m->thread_len + need > THREAD_BYTES - 1) {
    // Drop oldest records until it fits (handles both RS and NUL separators).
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
  m->thread_buf[p++] = 'U';
  memcpy(m->thread_buf + p, text, tl);
  p += tl;
  m->thread_len = p;
  m->thread_buf[p] = '\0';
  reparse(m);
  model_mark_dirty_flags(m, MODEL_DIRTY_THREAD);
}
