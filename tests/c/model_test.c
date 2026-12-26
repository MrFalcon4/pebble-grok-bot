// Host tests for src/c/model.c with a mock persistent store.
#include "model.h"
#include "utf8.h"
#include "pebble.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

ShimSlot g_persist[512];

static int s_checks, s_fails;
#define CHECK(cond) do { s_checks++; if (!(cond)) { s_fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void wipe_persist(void) { memset(g_persist, 0, sizeof(g_persist)); }

static void load_bots(Model *m, const char *const *ids, const char *const *names, int n) {
  model_bots_begin(m, LINK_OK, n);
  for (int i = 0; i < n; i++) model_bots_item(m, i, n, ids[i], names[i]);
}

static void dump(const Model *m, char *out, size_t n) {
  size_t p = 0;
  out[0] = '\0';
  for (int i = 0; i < m->msg_count; i++) {
    int w = snprintf(out + p, n - p, "%s%c:%s", i ? "|" : "", m->msgs[i].role, m->msgs[i].text);
    if (w < 0 || (size_t)w >= n - p) break;
    p += (size_t)w;
  }
}

static void set(Model *m, const char *id, const char *enc) { model_set_thread(m, id, enc, strlen(enc)); }
static void merge(Model *m, const char *id, const char *enc) { model_merge_thread(m, id, enc, strlen(enc)); }

static void test_bot_list(void) {
  wipe_persist();
  Model *m = calloc(1, sizeof(Model));
  model_init(m);
  CHECK(m->count == 0 && m->link == LINK_LOADING);

  const char *ids[] = { "bot-a", "bot-b", "bot-c" };
  const char *names[] = { "Atlas", "Research", "" };
  load_bots(m, ids, names, 3);
  CHECK(m->count == 0);                    // not committed yet
  CHECK(model_bots_commit(m));
  CHECK(m->count == 3 && m->link == LINK_OK);
  CHECK(strcmp(m->bots[0].name, "Atlas") == 0);
  CHECK(strcmp(m->bots[2].name, "Grok Bot") == 0);   // empty name fallback
  CHECK(model_index_of(m, "bot-b") == 1);
  CHECK(model_index_of(m, "nope") == -1);
  CHECK(model_index_of(m, "") == -1);
  CHECK(model_index_of(m, NULL) == -1);

  // Same list again: unchanged.
  load_bots(m, ids, names, 3);
  CHECK(!model_bots_commit(m));

  // Incomplete transfer is not committed.
  m->selected = 2;
  model_bots_begin(m, LINK_OK, 2);
  CHECK(model_bots_item(m, 1, 2, "bot-c", "Planner"));
  CHECK(!model_bots_commit(m));
  CHECK(m->count == 3);

  // Invalid items rejected.
  model_bots_begin(m, LINK_OK, 2);
  CHECK(!model_bots_item(m, 2, 2, "x", "x"));
  CHECK(!model_bots_item(m, -1, 2, "x", "x"));
  CHECK(!model_bots_item(m, 0, 2, "", "x"));
  CHECK(!model_bots_item(m, 0, 3, "x", "x"));
  CHECK(!model_bots_item(m, 0, 2, NULL, "x"));

  // Selection follows the selected bot's id when the order changes.
  model_bots_begin(m, LINK_OK, 3);
  model_bots_item(m, 0, 3, "bot-c", "Planner");
  model_bots_item(m, 1, 3, "bot-a", "Atlas");
  model_bots_item(m, 2, 3, "bot-d", "Relay");
  CHECK(model_bots_commit(m));
  CHECK(m->count == 3 && m->selected == 0 && strcmp(m->bots[0].id, "bot-c") == 0);

  // Selected bot removed: falls back to last opened, else 0.
  strcpy(m->last_id, "bot-d");
  model_bots_begin(m, LINK_OK, 2);
  model_bots_item(m, 0, 2, "bot-a", "Atlas");
  model_bots_item(m, 1, 2, "bot-d", "Relay");
  CHECK(model_bots_commit(m));
  CHECK(m->selected == 1);

  // More than MAX_BOTS announced: capped.
  model_bots_begin(m, LINK_OK, 12);
  CHECK(m->incoming_total == MAX_BOTS);
  for (int i = 0; i < MAX_BOTS; i++) {
    char id[8];
    snprintf(id, sizeof(id), "id%d", i);
    CHECK(model_bots_item(m, i, 12, id, "N"));
  }
  CHECK(!model_bots_item(m, MAX_BOTS, 12, "idX", "N"));
  CHECK(model_bots_commit(m));
  CHECK(m->count == MAX_BOTS);

  // Long names/ids are truncated on UTF-8 boundaries and NUL-terminated.
  model_bots_begin(m, LINK_OK, 1);
  model_bots_item(m, 0, 1, "bot-a", "abcdefghijklmnopqrstuvwxyz\xC3\xA9" "0123456789");
  model_bots_commit(m);
  CHECK(strlen(m->bots[0].name) <= NAME_BYTES - 1);
  CHECK(utf8_valid(m->bots[0].name, strlen(m->bots[0].name)));

  // Signed out clears the list.
  model_bots_begin(m, LINK_SIGNED_OUT, 3);
  CHECK(model_bots_commit(m));
  CHECK(m->count == 0 && m->link == LINK_SIGNED_OUT);

  // Bogus link value becomes LOADING.
  model_bots_begin(m, 99, 0);
  model_bots_commit(m);
  CHECK(m->link == LINK_LOADING);
  free(m);
}

static void test_persistence(void) {
  wipe_persist();
  Model *a = calloc(1, sizeof(Model));
  Model *b = calloc(1, sizeof(Model));
  model_init(a);
  const char *ids[] = { "bot-a", "bot-b" };
  const char *names[] = { "Atlas", "Research" };
  load_bots(a, ids, names, 2);
  model_bots_commit(a);
  strcpy(a->last_id, "bot-b");
  set(a, "bot-b", "Umove it\x1e" "Adone\x1e" "Uthanks\x1e" "A\xC3\xA9 ok");
  CHECK(a->msg_count == 4);
  model_flush(a);

  model_init(b);
  model_load(b);
  CHECK(b->count == 2 && b->from_cache);
  CHECK(strcmp(b->bots[1].name, "Research") == 0);
  CHECK(b->selected == 1);
  CHECK(strcmp(b->thread_id, "bot-b") == 0);
  // Records survive the round trip (separators are restored).
  CHECK(b->msg_count == 4);
  char d[256];
  dump(b, d, sizeof(d));
  CHECK(strcmp(d, "U:move it|A:done|U:thanks|A:\xC3\xA9 ok") == 0);

  // Multi-paragraph agent text keeps its blank lines across persist/load.
  set(a, "bot-b", "Uask\x1e" "APara one\n\nPara two\n- item");
  model_flush(a);
  model_init(b);
  model_load(b);
  dump(b, d, sizeof(d));
  CHECK(b->msg_count == 2);
  CHECK(strcmp(d, "U:ask|A:Para one\n\nPara two\n- item") == 0);
  set(a, "bot-b", "Umove it\x1e" "Adone\x1e" "Uthanks\x1e" "A\xC3\xA9 ok");
  model_flush(a);

  // Legacy data saved with NUL separators still loads as separate records.
  for (uint32_t k = 31; k < 39; k++) {
    if (!g_persist[k].used) continue;
    for (int i = 0; i < g_persist[k].size; i++) {
      if (g_persist[k].data[i] == THREAD_RS) g_persist[k].data[i] = 0;
    }
  }
  Model *c = calloc(1, sizeof(Model));
  model_init(c);
  model_load(c);
  CHECK(c->msg_count == 4);

  // Uncertain state survives restart; transient states do not.
  a->chat_state = CHAT_UNCERTAIN;
  model_mark_dirty(a);
  model_flush(a);
  model_init(c);
  model_load(c);
  CHECK(c->chat_state == CHAT_UNCERTAIN);
  a->chat_state = CHAT_THINKING;
  model_mark_dirty(a);
  model_flush(a);
  model_init(c);
  model_load(c);
  CHECK(c->chat_state == CHAT_ONLINE);

  // Nothing saved: load leaves defaults.
  wipe_persist();
  model_init(c);
  model_load(c);
  CHECK(c->count == 0 && c->msg_count == 0);
  free(a); free(b); free(c);
}

static void test_local_user_and_eviction(void) {
  Model *m = calloc(1, sizeof(Model));
  model_init(m);
  set(m, "bot-a", "Ahi");
  model_add_local_user(m, "question?");
  char d[THREAD_BYTES];
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "A:hi|U:question?") == 0);
  CHECK(model_thread_has_user_text(m, "question?"));
  CHECK(!model_thread_has_user_text(m, "hi"));
  model_clear_thread(m);
  model_add_local_user(m, "first");
  dump(m, d, sizeof(d));
  CHECK(m->msg_count == 1 && strcmp(d, "U:first") == 0);

  // Fill past THREAD_BYTES: oldest records are dropped on record boundaries.
  char big[401];
  memset(big, 'x', 400);
  big[400] = '\0';
  for (int i = 0; i < 20; i++) {
    big[0] = (char)('a' + i);
    model_add_local_user(m, big);
  }
  CHECK(m->thread_len <= THREAD_BYTES - 1);
  CHECK(m->msg_count > 0 && m->msg_count < 21);
  CHECK(m->msgs[m->msg_count - 1].text[0] == 'a' + 19);
  for (int i = 0; i < m->msg_count; i++) {
    CHECK(m->msgs[i].role == 'U');
      CHECK(m->msgs[i].len == 400);          // never cut inside a record
  }
  // Kept records are consecutive and end with the newest.
  for (int i = 1; i < m->msg_count; i++) {
    CHECK(m->msgs[i].text[0] == m->msgs[i - 1].text[0] + 1);
  }

  // A single message larger than the buffer is refused.
  model_clear_thread(m);
  static char huge[THREAD_BYTES + 10];
  memset(huge, 'y', sizeof(huge) - 1);
  huge[sizeof(huge) - 1] = '\0';
  model_add_local_user(m, huge);
  CHECK(m->thread_len == 0);
  free(m);
}

static void test_merge(void) {
  Model *m = calloc(1, sizeof(Model));
  char d[THREAD_BYTES];
  model_init(m);

  // Restored thread with user messages; phone resends the same replies only.
  set(m, "bot-a", "Umove it\x1e" "Adone");
  merge(m, "bot-a", "Adone");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:move it|A:done") == 0);

  // Phone sends an empty thread on open (PKJS restarted): keep restored.
  merge(m, "bot-a", "");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:move it|A:done") == 0);

  // New reply arrives: appended once.
  merge(m, "bot-a", "Adone\x1e" "Aanything else?");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:move it|A:done|A:anything else?") == 0);
  merge(m, "bot-a", "Adone\x1e" "Aanything else?");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:move it|A:done|A:anything else?") == 0);

  // Phone has the full conversation including user messages: replace.
  merge(m, "bot-a", "Umove it\x1e" "Adone\x1e" "Aanything else?\x1e" "Uyes\x1e" "Aok");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:move it|A:done|A:anything else?|U:yes|A:ok") == 0);

  // Optimistic local user message not yet echoed by the phone.
  model_add_local_user(m, "later");
  merge(m, "bot-a", "Umove it\x1e" "Adone\x1e" "Aanything else?\x1e" "Uyes\x1e" "Aok");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:move it|A:done|A:anything else?|U:yes|A:ok|U:later") == 0);

  // Sliding window: incoming overlaps the tail of held.
  set(m, "bot-a", "Ua\x1e" "A1\x1e" "A2\x1e" "A3");
  merge(m, "bot-a", "A2\x1e" "A3\x1e" "A4");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:a|A:1|A:2|A:3|A:4") == 0);

  // Multi-paragraph replies stay one record through merge.
  set(m, "bot-a", "Uask\x1e" "APara one\n\nPara two");
  merge(m, "bot-a", "APara one\n\nPara two");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:ask|A:Para one\n\nPara two") == 0);
  merge(m, "bot-a", "APara one\n\nPara two\x1e" "ANext\n\nreply");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:ask|A:Para one\n\nPara two|A:Next\n\nreply") == 0);

  // Upgrade path: a cache that split one reply on blank lines is regrouped.
  set(m, "bot-a", "Uask\x1e" "APara one\x1e" "APara two\x1e" "Ubye\x1e" "ASee you");
  merge(m, "bot-a", "APara one\n\nPara two\x1e" "ASee you");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "U:ask|A:Para one\n\nPara two|U:bye|A:See you") == 0);

  // Different bot: replace.
  merge(m, "bot-b", "Aother");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "A:other") == 0 && strcmp(m->thread_id, "bot-b") == 0);

  // Empty held: take incoming.
  model_clear_thread(m);
  merge(m, "bot-c", "Ax");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "A:x") == 0);

  // Restored from storage, then opened: no duplicates.
  wipe_persist();
  set(m, "bot-a", "Uhello\x1e" "Ahi there\x1e" "Ubye\x1e" "Asee you");
  model_flush(m);
  Model *r = calloc(1, sizeof(Model));
  model_init(r);
  model_load(r);
  CHECK(r->msg_count == 4);
  merge(r, "bot-a", "");                               // PKJS sends its empty thread first
  merge(r, "bot-a", "Ahi there\x1e" "Asee you");        // then read_grok_bot replies
  dump(r, d, sizeof(d));
  CHECK(strcmp(d, "U:hello|A:hi there|U:bye|A:see you") == 0);
  merge(r, "bot-a", "Ahi there\x1e" "Asee you\x1e" "Anew one");
  dump(r, d, sizeof(d));
  CHECK(strcmp(d, "U:hello|A:hi there|U:bye|A:see you|A:new one") == 0);
  // Cached bots are preserved if the phone sends transient LINK_LOADING.
  const char *ids2[] = { "bot-a", "bot-b" };
  const char *names2[] = { "Atlas", "Research" };
  load_bots(m, ids2, names2, 2);
  CHECK(model_bots_commit(m));
  CHECK(m->count == 2);
  model_bots_begin(m, LINK_LOADING, 0);
  CHECK(!model_bots_commit(m));
  CHECK(m->count == 2 && m->from_cache && strcmp(m->bots[0].id, "bot-a") == 0);

  // Thread > THREAD_STORE_BYTES (2048 B): model_flush persists newest records on a
  // record boundary WITHOUT mutating the live in-memory thread buffer.
  wipe_persist();
  model_clear_thread(m);
  static char big_enc[THREAD_BYTES];
  size_t bp = 0;
  for (int i = 0; i < 12; i++) {
    if (i) big_enc[bp++] = THREAD_RS;
    bp += (size_t)snprintf(big_enc + bp, sizeof(big_enc) - bp, "Amsg%02d_", i);
    for (int j = 0; j < 240 && bp < sizeof(big_enc) - 1; j++) big_enc[bp++] = 'z';
  }
  big_enc[bp] = '\0';
  model_set_thread(m, "bot-a", big_enc, bp);
  CHECK(m->thread_len > 2048 && m->msg_count == 12);
  size_t live_len_before = m->thread_len;
  uint32_t rev_before = m->thread_rev;
  model_flush(m);
  CHECK(m->thread_len == live_len_before && m->msg_count == 12 && m->thread_rev == rev_before);

  Model *restored = calloc(1, sizeof(Model));
  model_init(restored);
  model_load(restored);
  CHECK(restored->msg_count > 0 && restored->msg_count < 12);
  CHECK(strncmp(restored->msgs[0].text, "msg", 3) == 0);
  CHECK(strncmp(restored->msgs[restored->msg_count - 1].text, "msg11_", 6) == 0);

  // Shrinking the thread deletes unused trailing thread chunk keys in persist store.
  set(m, "bot-a", "Ashort");
  model_flush(m);
  CHECK(g_persist[31].used);
  CHECK(!g_persist[32].used && !g_persist[38].used);

  // Local user eviction drops only the minimum oldest records on a NUL-separated buffer.
  model_clear_thread(m);
  char rec400[401];
  memset(rec400, 'q', 400);
  rec400[400] = '\0';
  for (int i = 0; i < 12; i++) {
    rec400[0] = (char)('a' + i);
    model_add_local_user(m, rec400);
  }
  // 4095 / 402 = 10 records fit; only 2 oldest should be evicted, not the whole thread!
  CHECK(m->msg_count == 10);
  CHECK(m->msgs[0].text[0] == 'c' && m->msgs[9].text[0] == 'l');

  // Merge with k == 0 causing eviction must not dereference shifted held pointers.
  model_clear_thread(m);
  for (int i = 0; i < 9; i++) {
    rec400[0] = (char)('A' + i);
    model_add_local_user(m, rec400);
  }
  static char inc_buf[1000];
  size_t ip = 0;
  inc_buf[ip++] = 'A';
  for (int j = 0; j < 400; j++) inc_buf[ip++] = '1';
  inc_buf[ip++] = THREAD_RS;
  inc_buf[ip++] = 'A';
  for (int j = 0; j < 400; j++) inc_buf[ip++] = '2';
  inc_buf[ip] = '\0';
  strcpy(m->thread_id, "bot-a");
  model_merge_thread(m, "bot-a", inc_buf, ip);
  CHECK(m->msg_count >= 9 && m->msgs[m->msg_count - 1].text[0] == '2');
  CHECK(m->msgs[m->msg_count - 2].text[0] == '1');

  // Selective dirty flush: marking only META does not overwrite bot keys.
  wipe_persist();
  model_init(restored);
  load_bots(restored, ids2, names2, 2);
  model_bots_commit(restored);
  model_flush(restored);
  CHECK(g_persist[10].used);
  g_persist[10].data[0] ^= 0xFF;  // sentinel mutation in mock flash
  strcpy(restored->last_id, "bot-b");
  model_mark_dirty_flags(restored, MODEL_DIRTY_META);
  model_flush(restored);
  // Bot slot 10 was untouched because only META was dirty.
  CHECK(g_persist[10].data[0] == (uint8_t)('b' ^ 0xFF));

  // Interleaved user message between split fragments must not duplicate the second fragment.
  set(m, "bot-a", "APara1\x1e" "Umid\x1e" "APara2");
  merge(m, "bot-a", "APara1\n\nPara2");
  dump(m, d, sizeof(d));
  CHECK(strcmp(d, "A:Para1\n\nPara2|U:mid") == 0);

  free(restored);
  free(r);
  free(m);
}

int main(void) {
  test_bot_list();
  test_persistence();
  test_local_user_and_eviction();
  test_merge();
  printf("model: %d checks, %d failures\n", s_checks, s_fails);
  return s_fails ? 1 : 0;
}
