// Small UTF-8 helpers. Pure C, host-testable.
#pragma once
#include <stdbool.h>
#include <stddef.h>

// Length in bytes of the UTF-8 sequence starting with byte b (1..4), or 0 if b
// is a continuation or invalid lead byte.
int utf8_seq_len(unsigned char b);

// True if s[0..len) is well-formed UTF-8 (no overlongs, surrogates or > U+10FFFF).
bool utf8_valid(const char *s, size_t len);

// Largest n <= len such that s[0..n) does not end inside a multi-byte sequence.
size_t utf8_trim_partial_tail(const char *s, size_t len);

// Copy src into dst (capacity dst_size, including NUL), truncating on a
// character boundary. Always NUL-terminates when dst_size > 0.
// Returns bytes written, excluding NUL.
size_t utf8_copy(char *dst, size_t dst_size, const char *src);
