#include <pebble.h>
#include "model.h"
#include "comm.h"
#include "home_window.h"
#include "chat_window.h"

static Model s_model;
static AppTimer *s_save_timer;

#define SAVE_DELAY_MS 3000

static void save_cb(void *ctx) {
  s_save_timer = NULL;
  model_flush(&s_model);
}

static void schedule_save(void) {
  if (!model_is_dirty(&s_model)) return;
  if (s_save_timer) app_timer_reschedule(s_save_timer, SAVE_DELAY_MS);
  else s_save_timer = app_timer_register(SAVE_DELAY_MS, save_cb, NULL);
}

static void refresh_active(void) {
  if (chat_window_is_open()) chat_window_refresh();
  else home_window_refresh();
}

static void on_comm(CommEvent ev) {
  switch (ev) {
    case COMM_EV_BOTS:
      // If the open bot vanished from the list, nothing to do here; sends are
      // validated by id on the phone.
      break;
    case COMM_EV_THREAD:
    case COMM_EV_STATE:
    case COMM_EV_CONN:
      break;
  }
  refresh_active();
  schedule_save();
}

static void touch_handler(const TouchEvent *e, void *ctx) {
  if (chat_window_is_open()) chat_window_touch(e);
  else home_window_touch(e);
}

static void unobstructed_did_change(void *ctx) {
  refresh_active();
}

static void init(void) {
  model_init(&s_model);
  model_load(&s_model);
  APP_LOG(APP_LOG_LEVEL_INFO, "init: cached bots=%d heap used=%u free=%u",
          s_model.count, (unsigned)heap_bytes_used(), (unsigned)heap_bytes_free());
  home_window_push(&s_model);
  comm_init(&s_model, on_comm);
#ifdef PBL_TOUCH
  if (touch_service_is_enabled()) touch_service_subscribe(touch_handler, NULL);
#endif
  unobstructed_area_service_subscribe((UnobstructedAreaHandlers){ .did_change = unobstructed_did_change }, NULL);
}

static void deinit(void) {
  APP_LOG(APP_LOG_LEVEL_INFO, "deinit: heap used=%u free=%u", (unsigned)heap_bytes_used(), (unsigned)heap_bytes_free());
  unobstructed_area_service_unsubscribe();
#ifdef PBL_TOUCH
  touch_service_unsubscribe();
#endif
  if (s_save_timer) app_timer_cancel(s_save_timer);
  s_save_timer = NULL;
  model_flush(&s_model);
  comm_deinit();
  chat_window_destroy();
  home_window_destroy();
  APP_LOG(APP_LOG_LEVEL_INFO, "deinit done: heap used=%u", (unsigned)heap_bytes_used());
}

int main(void) {
  init();
  app_event_loop();
  deinit();
  return 0;
}
