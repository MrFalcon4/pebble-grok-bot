// Host tests for src/c/thread.c
#include "thread.h"
#include <stdio.h>
#include <string.h>

static int s_checks, s_fails;
#define CHECK(cond) do { s_checks++; if (!(cond)) { s_fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static bool chunk(ThreadRx *rx, int32_t seq, int part, const char *t) {
  return thread_rx_chunk(rx, seq, part, t, strlen(t));
}

static void test_reassembly(void) {
  ThreadRx rx;
  thread_rx_reset(&rx);
  CHECK(!rx.active && !rx.complete && rx.len == 0);
  CHECK(thread_rx_begin(&rx, 7, 3));
  CHECK(rx.active && !rx.complete);
  CHECK(chunk(&rx, 7, 0, "Uhello\x1e"));
  CHECK(!rx.complete);
  CHECK(chunk(&rx, 7, 1, "Ahi \xC3"));          // multi-byte char split across chunks
  CHECK(chunk(&rx, 7, 2, "\xA9!"));
  CHECK(rx.complete && !rx.active);
  CHECK(rx.len == strlen("Uhello\x1e" "Ahi \xC3\xA9!"));
  CHECK(strcmp(rx.buf, "Uhello\x1e" "Ahi \xC3\xA9!") == 0);

  // Newlines inside a record survive chunk reassembly.
  CHECK(thread_rx_begin(&rx, 11, 2));
  CHECK(chunk(&rx, 11, 0, "Afirst para\n"));
  CHECK(chunk(&rx, 11, 1, "\nsecond para"));
  CHECK(rx.complete && strcmp(rx.buf, "Afirst para\n\nsecond para") == 0);

  // Zero parts: empty thread, complete immediately.
  CHECK(thread_rx_begin(&rx, 8, 0));
  CHECK(rx.complete && !rx.active && rx.len == 0 && rx.buf[0] == '\0');

  // Invalid parts counts.
  CHECK(!thread_rx_begin(&rx, 9, -1));
  CHECK(!rx.active && !rx.complete);
  CHECK(!thread_rx_begin(&rx, 9, 65));
  CHECK(thread_rx_begin(&rx, 9, 64));
}

static void test_rejections(void) {
  ThreadRx rx;
  thread_rx_reset(&rx);
  // Chunk without begin.
  CHECK(!chunk(&rx, 1, 0, "x"));

  // Out-of-order part.
  CHECK(thread_rx_begin(&rx, 1, 3));
  CHECK(chunk(&rx, 1, 0, "a"));
  CHECK(!chunk(&rx, 1, 2, "c"));
  CHECK(!rx.active && !rx.complete);
  CHECK(!chunk(&rx, 1, 1, "b"));   // abandoned: stays rejected

  // Repeated part.
  CHECK(thread_rx_begin(&rx, 2, 2));
  CHECK(chunk(&rx, 2, 0, "a"));
  CHECK(!chunk(&rx, 2, 0, "a"));
  CHECK(!rx.active);

  // Wrong seq.
  CHECK(thread_rx_begin(&rx, 3, 2));
  CHECK(!chunk(&rx, 4, 0, "a"));
  CHECK(!rx.active);

  // NULL text.
  CHECK(thread_rx_begin(&rx, 3, 2));
  CHECK(!thread_rx_chunk(&rx, 3, 0, NULL, 0));

  // Oversize chunk (> CHUNK_BYTES).
  static char big[CHUNK_BYTES + 2];
  memset(big, 'x', sizeof(big) - 1);
  big[sizeof(big) - 1] = '\0';
  CHECK(thread_rx_begin(&rx, 5, 1));
  CHECK(!thread_rx_chunk(&rx, 5, 0, big, CHUNK_BYTES + 1));
  CHECK(!rx.active);
  CHECK(thread_rx_begin(&rx, 5, 1));
  CHECK(thread_rx_chunk(&rx, 5, 0, big, CHUNK_BYTES));
  CHECK(rx.complete && rx.len == CHUNK_BYTES);

  // Overflow of the thread buffer: 6 x 700 = 4200 > 4095.
  CHECK(thread_rx_begin(&rx, 6, 7));
  int ok = 0;
  for (int i = 0; i < 7; i++) {
    if (thread_rx_chunk(&rx, 6, i, big, CHUNK_BYTES)) ok++;
  }
  CHECK(ok == 5);                        // 5 x 700 = 3500 ok, 6th would be 4200
  CHECK(!rx.active && !rx.complete);
  CHECK(rx.len == 5 * CHUNK_BYTES);

  // Exactly filling the buffer is allowed: 5 x 700 + 595 = 4095.
  CHECK(thread_rx_begin(&rx, 7, 6));
  for (int i = 0; i < 5; i++) CHECK(thread_rx_chunk(&rx, 7, i, big, CHUNK_BYTES));
  CHECK(thread_rx_chunk(&rx, 7, 5, big, THREAD_BYTES - 1 - 5 * CHUNK_BYTES));
  CHECK(rx.complete && rx.len == THREAD_BYTES - 1);

  // A new begin discards a partial transfer.
  CHECK(thread_rx_begin(&rx, 8, 2));
  CHECK(chunk(&rx, 8, 0, "partial"));
  CHECK(thread_rx_begin(&rx, 9, 1));
  CHECK(rx.len == 0);
  CHECK(chunk(&rx, 9, 0, "new"));
  CHECK(rx.complete && strcmp(rx.buf, "new") == 0);

  // Invalid UTF-8 tail on completion is trimmed to a boundary.
  CHECK(thread_rx_begin(&rx, 10, 1));
  CHECK(chunk(&rx, 10, 0, "ok\xE2\x82"));
  CHECK(rx.complete && strcmp(rx.buf, "ok") == 0);
}

static void test_parse(void) {
  ThreadMsg m[MAX_MSGS];
  char buf[THREAD_BYTES];

  CHECK(thread_parse(NULL, 0, m, MAX_MSGS) == 0);
  strcpy(buf, "");
  CHECK(thread_parse(buf, 0, m, MAX_MSGS) == 0);

  strcpy(buf, "Uhello\x1e" "Ahi there\x1e" "Nnote");
  int n = thread_parse(buf, strlen(buf), m, MAX_MSGS);
  CHECK(n == 3);
  CHECK(m[0].role == 'U' && strcmp(m[0].text, "hello") == 0 && m[0].len == 5);
  CHECK(m[1].role == 'A' && strcmp(m[1].text, "hi there") == 0 && m[1].len == 8);
  CHECK(m[2].role == 'N' && strcmp(m[2].text, "note") == 0);

  // Unknown role: treated as agent, first byte kept.
  strcpy(buf, "plain\x1e\x1e" "Asecond");
  n = thread_parse(buf, strlen(buf), m, MAX_MSGS);
  CHECK(n == 2);
  CHECK(m[0].role == 'A' && strcmp(m[0].text, "plain") == 0);
  CHECK(m[1].role == 'A' && strcmp(m[1].text, "second") == 0);

  // Trailing separator and role-only record.
  strcpy(buf, "U\x1e" "Aa\x1e");
  n = thread_parse(buf, strlen(buf), m, MAX_MSGS);
  CHECK(n == 2);
  CHECK(m[0].role == 'U' && m[0].len == 0 && strcmp(m[0].text, "") == 0);

  // Multi-byte text preserved.
  strcpy(buf, "A\xF0\x9F\x98\x80 ok");
  n = thread_parse(buf, strlen(buf), m, MAX_MSGS);
  CHECK(n == 1 && strcmp(m[0].text, "\xF0\x9F\x98\x80 ok") == 0 && m[0].len == 7);

  // Blank lines inside one agent reply stay in that record.
  strcpy(buf, "APara one\n\nPara two\n- item\x1e" "Anext");
  n = thread_parse(buf, strlen(buf), m, MAX_MSGS);
  CHECK(n == 2);
  CHECK(m[0].role == 'A' && strcmp(m[0].text, "Para one\n\nPara two\n- item") == 0);
  CHECK(m[1].role == 'A' && strcmp(m[1].text, "next") == 0);

  CHECK(thread_parse(buf, strlen(buf), m, 0) == 0);
}

static void test_parse_cap(void) {
  ThreadMsg m[MAX_MSGS];
  static char buf[THREAD_BYTES];
  size_t p = 0;
  const int total = MAX_MSGS + 8;
  for (int i = 0; i < total; i++) {
    if (i) buf[p++] = THREAD_RS;
    p += (size_t)snprintf(buf + p, sizeof(buf) - p, "%cmsg%d", (i % 2) ? 'A' : 'U', i);
  }
  int n = thread_parse(buf, p, m, MAX_MSGS);
  CHECK(n == MAX_MSGS);
  char want[16];
  snprintf(want, sizeof(want), "msg%d", total - MAX_MSGS);
  CHECK(strcmp(m[0].text, want) == 0);                 // oldest kept is record 8
  snprintf(want, sizeof(want), "msg%d", total - 1);
  CHECK(strcmp(m[MAX_MSGS - 1].text, want) == 0);      // newest kept
  for (int i = 1; i < n; i++) CHECK(m[i].text > m[i - 1].text);
}

int main(void) {
  test_reassembly();
  test_rejections();
  test_parse();
  test_parse_cap();
  printf("thread: %d checks, %d failures\n", s_checks, s_fails);
  return s_fails ? 1 : 0;
}
