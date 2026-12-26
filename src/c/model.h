// Bot list, selection, thread snapshot and persistence. No UI, no AppMessage.
#pragma once
#include <pebble.h>
#include "protocol.h"
#include "thread.h"

typedef struct {
  char id[ID_BYTES];
  char name[NAME_BYTES];
} Bot;

typedef struct {
  Bot bots[MAX_BOTS];
  int count;
  int link;                 // LINK_*
  bool from_cache;          // list came from persistent storage, not the phone yet
  char last_id[ID_BYTES];   // last opened bot
  int selected;             // list cursor

  // Incoming bot list (built across PCMD_BOTS + PCMD_BOT messages)
  Bot incoming[MAX_BOTS];
  int incoming_total;
  int incoming_link;
  bool incoming_active;
  uint8_t incoming_mask;

  // Thread of the open bot
  char thread_id[ID_BYTES];
  char thread_buf[THREAD_BYTES];
  size_t thread_len;
  ThreadMsg msgs[MAX_MSGS];
  int msg_count;
  uint32_t thread_rev;      // incremented whenever msgs/thread_buf change
  int chat_state;
  char note[NOTE_BYTES];
  ThreadRx rx;

  bool dirty;
  uint8_t dirty_mask;
} Model;

#define MODEL_DIRTY_META   (1u << 0)
#define MODEL_DIRTY_BOTS   (1u << 1)
#define MODEL_DIRTY_THREAD (1u << 2)
#define MODEL_DIRTY_ALL    (MODEL_DIRTY_META | MODEL_DIRTY_BOTS | MODEL_DIRTY_THREAD)

void model_init(Model *m);
void model_load(Model *m);
void model_mark_dirty(Model *m);
void model_mark_dirty_flags(Model *m, uint8_t flags);
bool model_is_dirty(const Model *m);
void model_flush(Model *m);          // write only dirty sections

// Bot list transfer
void model_bots_begin(Model *m, int link, int total);
bool model_bots_item(Model *m, int idx, int total, const char *id, const char *name);
bool model_bots_commit(Model *m);    // true if list changed

int model_index_of(const Model *m, const char *id);

// Thread
void model_set_thread(Model *m, const char *id, const char *encoded, size_t len);
// Like model_set_thread, but reconciles with a thread already held for the
// same bot (e.g. restored from persistent storage, which keeps the user's own
// messages that read_grok_bot never returns) instead of replacing it:
// - incoming empty: keep the held thread;
// - incoming contains every held record in order: incoming is newer, replace;
// - held contains every incoming record in order: nothing new, keep;
// - otherwise append the incoming records after the overlap, skipping any
//   incoming record already held, so replies are never duplicated.
void model_merge_thread(Model *m, const char *id, const char *encoded, size_t len);
void model_clear_thread(Model *m);
void model_add_local_user(Model *m, const char *text);
bool model_thread_has_user_text(const Model *m, const char *text);
