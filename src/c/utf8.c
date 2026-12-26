#include "utf8.h"
#include <stdbool.h>
#include <string.h>

int utf8_seq_len(unsigned char b) {
  if (b < 0x80) return 1;
  if ((b & 0xE0) == 0xC0) return 2;
  if ((b & 0xF0) == 0xE0) return 3;
  if ((b & 0xF8) == 0xF0) return 4;
  return 0;
}

bool utf8_valid(const char *s, size_t len) {
  size_t i = 0;
  while (i < len) {
    unsigned char b = (unsigned char)s[i];
    int n = utf8_seq_len(b);
    if (n == 0 || i + (size_t)n > len) return false;
    unsigned int cp = n == 1 ? b : (unsigned int)(b & (0x7F >> n));
    for (int k = 1; k < n; k++) {
      unsigned char c = (unsigned char)s[i + (size_t)k];
      if ((c & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (unsigned int)(c & 0x3F);
    }
    if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000)) return false;
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    i += (size_t)n;
  }
  return true;
}

size_t utf8_trim_partial_tail(const char *s, size_t len) {
  // Walk back over continuation bytes (at most 3) to the lead byte.
  if (len == 0) return 0;
  size_t back = 0;
  while (back < 3 && back < len && ((unsigned char)s[len - 1 - back] & 0xC0) == 0x80) back++;
  if (back == len && back > 0 && ((unsigned char)s[0] & 0xC0) == 0x80) return 0;
  if (back == 0) {
    // Ends on a lead byte: complete only if it is a single-byte character.
    if (len > 0 && utf8_seq_len((unsigned char)s[len - 1]) != 1) return len - 1;
    return len;
  }
  // The byte before the continuation bytes is at index len - 1 - back.
  size_t lead = len - 1 - back;
  int n = utf8_seq_len((unsigned char)s[lead]);
  if (n == 0) return lead;                 // stray continuation bytes: drop them
  if ((size_t)n == back + 1) return len;   // sequence complete
  return lead;                             // sequence cut short
}

size_t utf8_copy(char *dst, size_t dst_size, const char *src) {
  if (dst_size == 0) return 0;
  if (!src) { dst[0] = '\0'; return 0; }
  size_t max = dst_size - 1;
  size_t len = 0;
  while (len < dst_size && src[len]) len++;
  if (len > max) len = utf8_trim_partial_tail(src, max);
  memcpy(dst, src, len);
  dst[len] = '\0';
  return len;
}
