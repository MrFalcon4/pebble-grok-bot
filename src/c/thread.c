#include "thread.h"
#include "utf8.h"
#include <string.h>

#define MAX_PARTS 64

void thread_rx_reset(ThreadRx *rx) {
  rx->len = 0;
  rx->buf[0] = '\0';
  rx->seq = 0;
  rx->parts = 0;
  rx->next_part = 0;
  rx->active = false;
  rx->complete = false;
}

bool thread_rx_begin(ThreadRx *rx, int32_t seq, int parts) {
  rx->len = 0;
  rx->buf[0] = '\0';
  rx->next_part = 0;
  rx->active = false;
  rx->complete = false;
  if (parts < 0 || parts > MAX_PARTS) return false;
  rx->seq = seq;
  rx->parts = parts;
  if (parts == 0) {
    rx->complete = true;
  } else {
    rx->active = true;
  }
  return true;
}

bool thread_rx_chunk(ThreadRx *rx, int32_t seq, int part, const char *text, size_t text_len) {
  if (!rx->active || seq != rx->seq || part != rx->next_part || !text) {
    rx->active = false;
    return false;
  }
  if (text_len > CHUNK_BYTES || rx->len + text_len > THREAD_BYTES - 1) {
    rx->active = false;
    return false;
  }
  memcpy(rx->buf + rx->len, text, text_len);
  rx->len += text_len;
  rx->buf[rx->len] = '\0';
  rx->next_part++;
  if (rx->next_part == rx->parts) {
    rx->active = false;
    // A finished transfer must be valid UTF-8; otherwise drop a partial tail.
    if (!utf8_valid(rx->buf, rx->len)) rx->len = utf8_trim_partial_tail(rx->buf, rx->len);
    rx->buf[rx->len] = '\0';
    rx->complete = true;
  }
  return true;
}

// Records are separated by RS in freshly received data. Parsing terminates
// each record in place, so a separator becomes NUL; both are treated as
// separators so an already parsed buffer can be parsed again (e.g. after a
// local append) without collapsing into one record.
int thread_parse(char *buf, size_t len, ThreadMsg *msgs, int max) {
  if (!buf || max <= 0) return 0;
  // Count records first so we can skip the oldest when there are too many.
  int total = 0;
  size_t start = 0;
  for (size_t i = 0; i <= len; i++) {
    if (i == len || (buf[i] == THREAD_RS || buf[i] == '\0')) {
      if (i > start) total++;
      start = i + 1;
    }
  }
  int skip = total > max ? total - max : 0;
  int count = 0;
  int seen = 0;
  start = 0;
  for (size_t i = 0; i <= len; i++) {
    if (i == len || (buf[i] == THREAD_RS || buf[i] == '\0')) {
      if (i > start) {
        if (seen++ >= skip && count < max) {
          char role = buf[start];
          size_t ts = start;
          if (role == 'U' || role == 'A' || role == 'N') {
            ts = start + 1;
          } else {
            role = 'A';
          }
          buf[i] = '\0';
          msgs[count].role = role;
          msgs[count].text = buf + ts;
          msgs[count].len = (uint16_t)(i - ts);
          count++;
        } else {
          buf[i] = '\0';
        }
      }
      start = i + 1;
    }
  }
  return count;
}
