// Thread transfer reassembly and parsing. Pure C, host-testable.
//
// A transfer is PCMD_THREAD {seq, parts} followed by parts PCMD_CHUNK
// {seq, part, text} in order. Chunks are UTF-8-safe pieces of one encoded
// thread: records separated by RS (0x1e), each "<role><text>" with role
// 'U' (user), 'A' (agent) or 'N' (note).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "protocol.h"

typedef struct {
  char buf[THREAD_BYTES];
  size_t len;
  int32_t seq;
  int parts;
  int next_part;
  bool active;     // receiving
  bool complete;   // buf holds a finished transfer
} ThreadRx;

typedef struct {
  char role;          // 'U', 'A', 'N'
  const char *text;   // points into the thread buffer
  uint16_t len;
} ThreadMsg;

void thread_rx_reset(ThreadRx *rx);

// Start a transfer. parts must be 0..64. Returns false if invalid.
bool thread_rx_begin(ThreadRx *rx, int32_t seq, int parts);

// Append chunk `part` of transfer `seq`. Returns false (and abandons the
// transfer) on wrong seq/part, oversize chunk, or overflow.
bool thread_rx_chunk(ThreadRx *rx, int32_t seq, int part, const char *text, size_t text_len);

// Parse buf into msgs (capacity max). RS and NUL both separate records. If there are more records than max,
// the newest max are kept. Returns count.
int thread_parse(char *buf, size_t len, ThreadMsg *msgs, int max);
