// Host tests for src/c/utf8.c
#include "utf8.h"
#include <stdio.h>
#include <string.h>

static int s_checks, s_fails;
#define CHECK(cond) do { s_checks++; if (!(cond)) { s_fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void test_seq_len(void) {
  CHECK(utf8_seq_len('a') == 1);
  CHECK(utf8_seq_len(0x00) == 1);
  CHECK(utf8_seq_len(0x7F) == 1);
  CHECK(utf8_seq_len(0xC2) == 2);
  CHECK(utf8_seq_len(0xDF) == 2);
  CHECK(utf8_seq_len(0xE0) == 3);
  CHECK(utf8_seq_len(0xEF) == 3);
  CHECK(utf8_seq_len(0xF0) == 4);
  CHECK(utf8_seq_len(0xF4) == 4);
  CHECK(utf8_seq_len(0x80) == 0);   // continuation
  CHECK(utf8_seq_len(0xBF) == 0);
  CHECK(utf8_seq_len(0xF8) == 0);   // invalid lead
  CHECK(utf8_seq_len(0xFF) == 0);
}

static void test_valid(void) {
  CHECK(utf8_valid("", 0));
  CHECK(utf8_valid("hello", 5));
  CHECK(utf8_valid("\xC3\xA9", 2));                 // é
  CHECK(utf8_valid("\xE2\x82\xAC", 3));             // €
  CHECK(utf8_valid("\xF0\x9F\x98\x80", 4));         // 😀
  CHECK(utf8_valid("\xF4\x8F\xBF\xBF", 4));         // U+10FFFF
  CHECK(!utf8_valid("\xC3", 1));                    // truncated
  CHECK(!utf8_valid("\xE2\x82", 2));
  CHECK(!utf8_valid("\xF0\x9F\x98", 3));
  CHECK(!utf8_valid("\x80", 1));                    // stray continuation
  CHECK(!utf8_valid("a\xBF" "b", 3));
  CHECK(!utf8_valid("\xC0\xAF", 2));                // overlong
  CHECK(!utf8_valid("\xC1\xBF", 2));
  CHECK(!utf8_valid("\xE0\x80\xAF", 3));
  CHECK(!utf8_valid("\xE0\x9F\xBF", 3));
  CHECK(!utf8_valid("\xF0\x80\x80\xAF", 4));
  CHECK(!utf8_valid("\xED\xA0\x80", 3));            // surrogate U+D800
  CHECK(!utf8_valid("\xED\xBF\xBF", 3));            // surrogate U+DFFF
  CHECK(utf8_valid("\xED\x9F\xBF", 3));             // U+D7FF ok
  CHECK(!utf8_valid("\xF4\x90\x80\x80", 4));        // > U+10FFFF
  CHECK(!utf8_valid("\xF5\x80\x80\x80", 4));
  CHECK(!utf8_valid("\xFF", 1));
  CHECK(!utf8_valid("\xC3\x28", 2));                // bad continuation
}

static void test_trim(void) {
  CHECK(utf8_trim_partial_tail("", 0) == 0);
  CHECK(utf8_trim_partial_tail("abc", 3) == 3);
  CHECK(utf8_trim_partial_tail("\xC3\xA9", 2) == 2);
  CHECK(utf8_trim_partial_tail("\xC3\xA9", 1) == 0);          // cut 2-byte
  CHECK(utf8_trim_partial_tail("a\xE2\x82\xAC", 4) == 4);
  CHECK(utf8_trim_partial_tail("a\xE2\x82\xAC", 3) == 1);     // cut 3-byte after 2
  CHECK(utf8_trim_partial_tail("a\xE2\x82\xAC", 2) == 1);     // cut after 1
  CHECK(utf8_trim_partial_tail("\xF0\x9F\x98\x80", 4) == 4);
  CHECK(utf8_trim_partial_tail("\xF0\x9F\x98\x80", 3) == 0);
  CHECK(utf8_trim_partial_tail("\xF0\x9F\x98\x80", 2) == 0);
  CHECK(utf8_trim_partial_tail("\xF0\x9F\x98\x80", 1) == 0);
  CHECK(utf8_trim_partial_tail("ab\xF0\x9F\x98", 5) == 2);
  CHECK(utf8_trim_partial_tail("\x80\x80", 2) == 0);          // only continuations
  CHECK(utf8_trim_partial_tail("a\x80\x80\x80\x80", 5) == 1); // >3 stray continuations
}

static void test_copy(void) {
  char dst[8];
  CHECK(utf8_copy(dst, sizeof(dst), "hello") == 5 && strcmp(dst, "hello") == 0);
  CHECK(utf8_copy(dst, sizeof(dst), "1234567") == 7 && strcmp(dst, "1234567") == 0);
  CHECK(utf8_copy(dst, sizeof(dst), "12345678") == 7 && strcmp(dst, "1234567") == 0);
  // "abcde" + é (2 bytes) = 7 bytes; capacity 7 (6 + NUL) cuts the é entirely.
  CHECK(utf8_copy(dst, 7, "abcde\xC3\xA9") == 5 && strcmp(dst, "abcde") == 0);
  // capacity 8 keeps it.
  CHECK(utf8_copy(dst, 8, "abcde\xC3\xA9") == 7 && strcmp(dst, "abcde\xC3\xA9") == 0);
  // 4-byte emoji cut in the middle.
  CHECK(utf8_copy(dst, 6, "ab\xF0\x9F\x98\x80") == 2 && strcmp(dst, "ab") == 0);
  CHECK(utf8_copy(dst, 7, "ab\xF0\x9F\x98\x80") == 6);
  CHECK(utf8_copy(dst, 1, "abc") == 0 && dst[0] == '\0');
  CHECK(utf8_copy(dst, 0, "abc") == 0);
  CHECK(utf8_copy(dst, sizeof(dst), NULL) == 0 && dst[0] == '\0');
  CHECK(utf8_copy(dst, sizeof(dst), "") == 0 && dst[0] == '\0');
}

int main(void) {
  test_seq_len();
  test_valid();
  test_trim();
  test_copy();
  printf("utf8: %d checks, %d failures\n", s_checks, s_fails);
  return s_fails ? 1 : 0;
}
