// AppMessage link to PKJS: validated inbound messages, queued outbound requests.
#pragma once
#include <pebble.h>
#include "model.h"

typedef enum {
  COMM_EV_BOTS,     // bot list or link status changed
  COMM_EV_THREAD,   // thread of the open bot replaced
  COMM_EV_STATE,    // chat state / note changed
  COMM_EV_CONN      // phone connection changed
} CommEvent;

typedef void (*CommHandler)(CommEvent ev);

void comm_init(Model *m, CommHandler handler);
void comm_deinit(void);
bool comm_connected(void);

bool comm_send_open(const char *id);
bool comm_send_text(const char *id, const char *text);
bool comm_send_check(const char *id);
void comm_send_leave(void);
