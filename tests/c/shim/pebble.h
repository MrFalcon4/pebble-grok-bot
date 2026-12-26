// Minimal host stand-in for the Pebble SDK pieces model.c uses: an in-memory
// persist store with the real per-key size limit (256 bytes).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PERSIST_DATA_MAX_LENGTH 256

typedef struct { bool used; int size; uint8_t data[PERSIST_DATA_MAX_LENGTH]; } ShimSlot;
extern ShimSlot g_persist[512];

static inline bool persist_exists(uint32_t key) { return key < 512 && g_persist[key].used; }
static inline int persist_get_size(uint32_t key) { return persist_exists(key) ? g_persist[key].size : -1; }
static inline int persist_delete(uint32_t key) { if (key < 512) g_persist[key].used = false; return 0; }
static inline int persist_write_data(uint32_t key, const void *d, size_t n) {
  if (key >= 512 || n > PERSIST_DATA_MAX_LENGTH) return -1;
  g_persist[key].used = true; g_persist[key].size = (int)n; memcpy(g_persist[key].data, d, n); return (int)n;
}
static inline int persist_read_data(uint32_t key, void *d, size_t n) {
  if (!persist_exists(key)) return -1;
  size_t m = (size_t)g_persist[key].size < n ? (size_t)g_persist[key].size : n;
  memcpy(d, g_persist[key].data, m); return (int)m;
}
static inline int persist_write_int(uint32_t key, int32_t v) { return persist_write_data(key, &v, sizeof(v)); }
static inline int32_t persist_read_int(uint32_t key) {
  int32_t v = 0;
  if (persist_get_size(key) == (int)sizeof(v)) persist_read_data(key, &v, sizeof(v));
  return v;
}
