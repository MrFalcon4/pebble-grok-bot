#pragma once
#include <pebble.h>
#include "model.h"

void chat_window_open(Model *m, const char *bot_id);
void chat_window_refresh(void);
void chat_window_destroy(void);
bool chat_window_is_open(void);
const char *chat_window_bot_id(void);
#ifdef GROKBOT_DEMO
void chat_window_demo_send(const char *text);
#endif
void chat_window_touch(const TouchEvent *e);
