#pragma once
#include <pebble.h>
#include "model.h"

void home_window_push(Model *m);
void home_window_refresh(void);     // model changed
void home_window_destroy(void);
bool home_window_is_top(void);
void home_window_touch(const TouchEvent *e);
