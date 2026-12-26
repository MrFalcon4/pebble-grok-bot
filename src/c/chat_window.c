#include "chat_window.h"
#include "ui.h"
#include "comm.h"
#include "utf8.h"
#include <string.h>

#define DICTATION_BYTES 512
#define BUBBLE_PAD_X 8
#define BUBBLE_PAD_Y 4
#define MSG_GAP 6
#define BUBBLE_MAX_W 160
#define SCROLL_STEP 40

static Window *s_win;
static Layer *s_layer;
static Model *s_m;
static char s_bot_id[ID_BYTES];
static int s_scroll;          // px from top of content
static bool s_stick_bottom = true;
static DictationSession *s_dict;

static bool s_menu;
static int s_menu_sel;

static bool s_touch_down;
static int16_t s_tx, s_ty, s_ty_last;
static bool s_touch_moved;

static const Bot *current_bot(void) {
  int i = model_index_of(s_m, s_bot_id);
  return i >= 0 ? &s_m->bots[i] : NULL;
}

static bool thread_is_ours(void) {
  return strncmp(s_m->thread_id, s_bot_id, ID_BYTES) == 0;
}

// ---------- layout ----------

typedef struct {
  int content_top;
  int content_bottom;   // exclusive
  int bar_top;
  int bar_bottom;
} Layout;

static Layout layout_for(GRect b) {
  Layout l;
  l.content_top = HEADER_H;
  l.bar_bottom = b.size.h;
  l.bar_top = b.size.h - MICBAR_H;
  l.content_bottom = l.bar_top;
  return l;
}

static int msg_height(const ThreadMsg *msg) {
  int max_w = (msg->role == 'U' ? BUBBLE_MAX_W : 176) - 2 * BUBBLE_PAD_X;
  GSize sz = ui_measure(msg->text, FONT_KEY_GOTHIC_18, max_w);
  return sz.h + 2 * BUBBLE_PAD_Y;
}

static int content_height(void) {
  if (!thread_is_ours()) return 0;
  int h = 6;
  for (int i = 0; i < s_m->msg_count; i++) h += msg_height(&s_m->msgs[i]) + MSG_GAP;
  if (s_m->chat_state == CHAT_THINKING || s_m->chat_state == CHAT_SENDING) h += 30;
  return h + 2;
}

static void clamp_scroll(const Layout *l) {
  int view = l->content_bottom - l->content_top;
  int max = content_height() - view;
  if (max < 0) max = 0;
  if (s_stick_bottom) s_scroll = max;
  if (s_scroll > max) s_scroll = max;
  if (s_scroll < 0) s_scroll = 0;
}

// ---------- drawing ----------

static const char *status_label(void) {
  if (!comm_connected()) return "NO PHONE";
  switch (s_m->chat_state) {
    case CHAT_SENDING: return "SENDING";
    case CHAT_THINKING: return "THINKING";
    case CHAT_UNCERTAIN: return "UNCERTAIN";
    case CHAT_ERROR: return "ERROR";
    case CHAT_NO_REPLY: return "NO REPLY";
    default: return "ONLINE";
  }
}

static void draw_header(GContext *ctx, GRect b) {
  const Bot *bot = current_bot();
  const char *name = bot ? bot->name : "Grok Bot";
  ui_avatar(ctx, GPoint(20, 16), 11, name, false);

  const char *st = status_label();
  GSize ss = ui_measure(st, FONT_KEY_GOTHIC_14_BOLD, 100);
  int pill_w = ss.w + 12;
  if (pill_w < 30) pill_w = 30;
  GRect pill = GRect(b.size.w - 6 - pill_w, 7, pill_w, 18);
  bool accent = comm_connected() && (s_m->chat_state == CHAT_SENDING || s_m->chat_state == CHAT_THINKING);
  bool warn = comm_connected() && s_m->chat_state == CHAT_UNCERTAIN;
  if (accent) {
    ui_fill_round(ctx, pill, 8, GColorPictonBlue);
  } else if (warn) {
    ui_fill_round(ctx, pill, 8, GColorWhite);
  } else {
    graphics_context_set_stroke_color(ctx, GColorLightGray);
    graphics_draw_round_rect(ctx, pill, 8);
  }
  ui_text(ctx, st, FONT_KEY_GOTHIC_14_BOLD, GRect(pill.origin.x, pill.origin.y - 2, pill.size.w, 18),
          (accent || warn) ? GColorBlack : GColorLightGray, GTextAlignmentCenter,
          GTextOverflowModeTrailingEllipsis);

  int name_w = pill.origin.x - 38 - 4;
  ui_text(ctx, name, FONT_KEY_GOTHIC_18_BOLD, GRect(38, 3, name_w, 26), GColorWhite,
          GTextAlignmentLeft, GTextOverflowModeTrailingEllipsis);
  graphics_context_set_stroke_color(ctx, GColorDarkGray);
  graphics_draw_line(ctx, GPoint(0, HEADER_H - 1), GPoint(b.size.w, HEADER_H - 1));
}

static void draw_bubble(GContext *ctx, GRect b, const ThreadMsg *msg, int y) {
  bool user = msg->role == 'U';
  bool note = msg->role == 'N';
  int max_outer = user ? BUBBLE_MAX_W : 176;
  int max_w = max_outer - 2 * BUBBLE_PAD_X;
  GSize sz = ui_measure(msg->text, FONT_KEY_GOTHIC_18, max_w);
  int w = sz.w + 2 * BUBBLE_PAD_X;
  if (w > max_outer) w = max_outer;
  if (w < 28) w = 28;
  int h = sz.h + 2 * BUBBLE_PAD_Y;
  int x = user ? b.size.w - 8 - w : 8;
  if (note) x = (b.size.w - w) / 2;
  GRect r = GRect(x, y, w, h);
  if (user) {
    ui_fill_round(ctx, r, 8, GColorWhite);
  } else if (note) {
    graphics_context_set_stroke_color(ctx, GColorLightGray);
    graphics_draw_round_rect(ctx, r, 8);
  } else {
    ui_fill_round(ctx, r, 8, GColorDarkGray);
  }
  ui_text(ctx, msg->text, FONT_KEY_GOTHIC_18, GRect(x + BUBBLE_PAD_X, y + BUBBLE_PAD_Y - 3, w - 2 * BUBBLE_PAD_X, sz.h + 6),
          user ? GColorBlack : (note ? GColorLightGray : GColorWhite), GTextAlignmentLeft,
          GTextOverflowModeWordWrap);
}

static void draw_typing(GContext *ctx, int y) {
  GRect r = GRect(8, y, 46, 24);
  ui_fill_round(ctx, r, 8, GColorDarkGray);
  graphics_context_set_fill_color(ctx, GColorLightGray);
  for (int i = 0; i < 3; i++) graphics_fill_circle(ctx, GPoint(19 + i * 12, y + 12), 3);
}

static void draw_messages(GContext *ctx, GRect b, GRect full, const Layout *l) {
  clamp_scroll(l);
  // Clip to the content area.
  GRect clip = GRect(0, l->content_top, b.size.w, l->content_bottom - l->content_top);
  graphics_context_set_fill_color(ctx, GColorBlack);
  int y = l->content_top + 6 - s_scroll;
  int count = thread_is_ours() ? s_m->msg_count : 0;
  if (count == 0 && !(thread_is_ours() && (s_m->chat_state == CHAT_THINKING || s_m->chat_state == CHAT_SENDING))) {
    const char *hint = s_m->note[0] && thread_is_ours() ? s_m->note : "Press SELECT and speak to send a message.";
    ui_text(ctx, hint, FONT_KEY_GOTHIC_18, GRect(16, l->content_top + 40, b.size.w - 32, 80), GColorLightGray,
            GTextAlignmentCenter, GTextOverflowModeWordWrap);
  }
  for (int i = 0; i < count; i++) {
    const ThreadMsg *msg = &s_m->msgs[i];
    int h = msg_height(msg);
    if (y + h > clip.origin.y && y < clip.origin.y + clip.size.h) draw_bubble(ctx, b, msg, y);
    y += h + MSG_GAP;
  }
  if (count > 0 && thread_is_ours() && (s_m->chat_state == CHAT_THINKING || s_m->chat_state == CHAT_SENDING)) {
    if (y + 24 > clip.origin.y && y < clip.origin.y + clip.size.h) draw_typing(ctx, y);
  }
  // Repaint header/bar areas that bubbles may have overlapped.
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, GRect(0, 0, b.size.w, l->content_top), 0, GCornerNone);
  graphics_fill_rect(ctx, GRect(0, l->content_bottom, b.size.w, full.size.h - l->content_bottom), 0, GCornerNone);
}

static void draw_bar(GContext *ctx, GRect b, const Layout *l) {
  GRect bar = GRect(6, l->bar_top + 3, b.size.w - 12, MICBAR_H - 7);
  bool enabled = comm_connected();
  ui_fill_round(ctx, bar, 8, enabled ? GColorWhite : GColorDarkGray);
  GColor fg = enabled ? GColorBlack : GColorLightGray;
  const char *label;
#ifdef GROKBOT_DEMO
  label = "SELECT  Send demo";
#else
  label = enabled ? "SELECT  Talk" : "No phone";
#endif
  GSize ls = ui_measure(label, FONT_KEY_GOTHIC_18_BOLD, 160);
  int total = ls.w + 20;
  int x = bar.origin.x + (bar.size.w - total) / 2;
  ui_mic_glyph(ctx, GPoint(x + 6, bar.origin.y + bar.size.h / 2 + 1), fg);
  ui_text(ctx, label, FONT_KEY_GOTHIC_18_BOLD, GRect(x + 20, bar.origin.y - 1, ls.w + 6, 26), fg,
          GTextAlignmentLeft, GTextOverflowModeTrailingEllipsis);
}

#define MENU_ITEMS 2
#define MENU_TITLE_H 34
#define MENU_ROW_H 36
#define MENU_ROW_DRAW_H 32

// Geometry shared by drawing and touch hit-testing.
static GRect menu_panel(GRect b, const Layout *l) {
  int w = b.size.w - 24;
  int h = MENU_TITLE_H + MENU_ITEMS * MENU_ROW_H + 6;
  int top = l->content_top + ((l->content_bottom - l->content_top) - h) / 2;
  return GRect(12, top, w, h);
}

static GRect menu_row(GRect panel, int i) {
  return GRect(panel.origin.x + 8, panel.origin.y + MENU_TITLE_H + i * MENU_ROW_H,
               panel.size.w - 16, MENU_ROW_DRAW_H);
}

// Row index under (x, y), or -1. The gap between rows counts as the row above.
static int menu_hit(GRect b, int x, int y) {
  Layout l = layout_for(b);
  GRect panel = menu_panel(b, &l);
  if (!grect_contains_point(&panel, &(GPoint){ x, y })) return -1;
  for (int i = 0; i < MENU_ITEMS; i++) {
    GRect r = menu_row(panel, i);
    if (x >= r.origin.x && x < r.origin.x + r.size.w &&
        y >= r.origin.y && y < r.origin.y + MENU_ROW_H) return i;
  }
  return -1;
}

static void draw_menu(GContext *ctx, GRect b, const Layout *l) {
  static const char *items[MENU_ITEMS] = { "Check replies", "Switch bot" };
  GRect panel = menu_panel(b, l);
  int w = panel.size.w;
  int top = panel.origin.y;
  ui_fill_round(ctx, panel, 8, GColorBlack);
  graphics_context_set_stroke_color(ctx, GColorWhite);
  graphics_draw_round_rect(ctx, panel, 8);
  graphics_draw_round_rect(ctx, GRect(panel.origin.x + 1, panel.origin.y + 1, w - 2, panel.size.h - 2), 7);
  ui_text(ctx, "Options", FONT_KEY_GOTHIC_18_BOLD, GRect(panel.origin.x + 12, top + 2, w - 24, 26),
          GColorLightGray, GTextAlignmentLeft, GTextOverflowModeTrailingEllipsis);
  for (int i = 0; i < MENU_ITEMS; i++) {
    GRect r = menu_row(panel, i);
    if (i == s_menu_sel) {
      ui_fill_round(ctx, r, 6, GColorWhite);
    } else {
      ui_fill_round(ctx, r, 6, GColorDarkGray);
    }
    ui_text(ctx, items[i], FONT_KEY_GOTHIC_18_BOLD, GRect(r.origin.x + 10, r.origin.y + 1, r.size.w - 20, 26),
            i == s_menu_sel ? GColorBlack : GColorWhite, GTextAlignmentLeft, GTextOverflowModeTrailingEllipsis);
  }
}

static void layer_update(Layer *layer, GContext *ctx) {
  GRect full = layer_get_bounds(layer);
  GRect b = layer_get_unobstructed_bounds(layer);
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, full, 0, GCornerNone);
  Layout l = layout_for(b);
  draw_messages(ctx, b, full, &l);
  draw_header(ctx, b);
  draw_bar(ctx, b, &l);
  if (s_menu) draw_menu(ctx, b, &l);
}

// ---------- dictation ----------

static void submit_text(const char *text) {
  if (!comm_connected()) return;
  if (s_m->chat_state == CHAT_SENDING) return;
  if (!thread_is_ours()) {
    model_clear_thread(s_m);
    utf8_copy(s_m->thread_id, ID_BYTES, s_bot_id);
  }
  model_add_local_user(s_m, text);
  s_m->chat_state = CHAT_SENDING;
  s_m->note[0] = '\0';
  s_stick_bottom = true;
  comm_send_text(s_bot_id, text);
  layer_mark_dirty(s_layer);
}

static void dictation_cb(DictationSession *session, DictationSessionStatus status, char *transcription, void *ctx) {
  if (status == DictationSessionStatusSuccess && transcription && transcription[0]) {
    char text[SEND_BYTES];
    utf8_copy(text, sizeof(text), transcription);
    // Collapse newlines.
    for (char *p = text; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
    submit_text(text);
  } else if (status != DictationSessionStatusSuccess) {
    APP_LOG(APP_LOG_LEVEL_INFO, "dictation status %d", (int)status);
  }
}

static void start_talk(void) {
  if (s_menu) return;
  if (!comm_connected()) {
    utf8_copy(s_m->note, NOTE_BYTES, "No phone connected");
    layer_mark_dirty(s_layer);
    return;
  }
#ifdef GROKBOT_DEMO
  submit_text("Move the design review to Thursday");
  return;
#endif
  if (!s_dict) {
    s_dict = dictation_session_create(DICTATION_BYTES, dictation_cb, NULL);
    if (!s_dict) {
      APP_LOG(APP_LOG_LEVEL_WARNING, "dictation unavailable");
      return;
    }
    APP_LOG(APP_LOG_LEVEL_INFO, "dictation created heap used=%u", (unsigned)heap_bytes_used());
  }
  DictationSessionStatus st = dictation_session_start(s_dict);
  if (st != DictationSessionStatusSuccess) APP_LOG(APP_LOG_LEVEL_WARNING, "dictation start %d", (int)st);
}

#ifdef GROKBOT_DEMO
void chat_window_demo_send(const char *text) { submit_text(text); }
#endif

// ---------- input ----------

static void scroll_by(int dy) {
  GRect b = layer_get_unobstructed_bounds(s_layer);
  Layout l = layout_for(b);
  int view = l.content_bottom - l.content_top;
  int max = content_height() - view;
  if (max < 0) max = 0;
  s_scroll += dy;
  if (s_scroll < 0) s_scroll = 0;
  if (s_scroll > max) s_scroll = max;
  s_stick_bottom = s_scroll >= max;
  layer_mark_dirty(s_layer);
}

static void menu_activate(void) {
  int sel = s_menu_sel;
  s_menu = false;
  if (sel == 0) {
    if (comm_connected()) comm_send_check(s_bot_id);
  } else {
    window_stack_pop(true);
  }
  layer_mark_dirty(s_layer);
}

static void up_click(ClickRecognizerRef r, void *ctx) {
  if (s_menu) { s_menu_sel = 0; layer_mark_dirty(s_layer); return; }
  scroll_by(-SCROLL_STEP);
}
static void down_click(ClickRecognizerRef r, void *ctx) {
  if (s_menu) { s_menu_sel = 1; layer_mark_dirty(s_layer); return; }
  scroll_by(SCROLL_STEP);
}
static void select_click(ClickRecognizerRef r, void *ctx) {
  if (s_menu) { menu_activate(); return; }
  start_talk();
}
static void select_long(ClickRecognizerRef r, void *ctx) {
  s_menu = !s_menu;
  s_menu_sel = 0;
  layer_mark_dirty(s_layer);
}
static void back_click(ClickRecognizerRef r, void *ctx) {
  if (s_menu) { s_menu = false; layer_mark_dirty(s_layer); return; }
  window_stack_pop(true);
}

static void click_config(void *ctx) {
  window_single_repeating_click_subscribe(BUTTON_ID_UP, 120, up_click);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 120, down_click);
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click);
  window_long_click_subscribe(BUTTON_ID_SELECT, 500, select_long, NULL);
  window_single_click_subscribe(BUTTON_ID_BACK, back_click);
}

void chat_window_touch(const TouchEvent *e) {
  if (!s_layer) return;
  if (e->non_navigational) return;
  GRect b = layer_get_unobstructed_bounds(s_layer);
  Layout l = layout_for(b);
  if (e->type == TouchEvent_Touchdown) {
    s_touch_down = true;
    s_touch_moved = false;
    s_tx = e->x; s_ty = e->y; s_ty_last = e->y;
  } else if (e->type == TouchEvent_PositionUpdate && s_touch_down) {
    int dy = e->y - s_ty_last;
    s_ty_last = e->y;
    if (abs(e->y - s_ty) > 8 || abs(e->x - s_tx) > 8) s_touch_moved = true;
    if (!s_menu && s_touch_moved) scroll_by(-dy);
  } else if (e->type == TouchEvent_Liftoff && s_touch_down) {
    s_touch_down = false;
    if (s_touch_moved) {
      if (s_tx < 30 && e->x - s_tx > 60 && abs(e->y - s_ty) < 40 && !s_menu) window_stack_pop(true);
      return;
    }
    if (s_menu) {
      // Tap on a menu row activates it; tap outside the panel closes.
      // A tap on the panel title does nothing.
      GRect panel = menu_panel(b, &l);
      GPoint pt = GPoint(e->x, e->y);
      int hit = menu_hit(b, e->x, e->y);
      if (hit >= 0) {
        s_menu_sel = hit;
        menu_activate();
      } else if (!grect_contains_point(&panel, &pt)) {
        s_menu = false;
      }
      layer_mark_dirty(s_layer);
      return;
    }
    if (e->y >= l.bar_top && e->y < l.bar_bottom) start_talk();
  }
}

static void win_load(Window *w) {
  Layer *root = window_get_root_layer(w);
  s_layer = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_layer, layer_update);
  layer_add_child(root, s_layer);
}

static void win_unload(Window *w) {
  if (s_dict) {
    dictation_session_destroy(s_dict);
    s_dict = NULL;
  }
  layer_destroy(s_layer);
  s_layer = NULL;
  comm_send_leave();
}

static void win_appear(Window *w) {
  s_stick_bottom = true;
  layer_mark_dirty(s_layer);
}

void chat_window_open(Model *m, const char *bot_id) {
  s_m = m;
  bool same = strncmp(m->thread_id, bot_id, ID_BYTES) == 0;
  utf8_copy(s_bot_id, ID_BYTES, bot_id);
  utf8_copy(m->last_id, ID_BYTES, bot_id);
  model_mark_dirty(m);
  if (!same) {
    model_clear_thread(m);
    utf8_copy(m->thread_id, ID_BYTES, bot_id);
    m->chat_state = CHAT_ONLINE;
  }
  m->note[0] = '\0';
  s_menu = false;
  s_scroll = 0;
  s_stick_bottom = true;
  if (!s_win) {
    s_win = window_create();
    window_set_background_color(s_win, GColorBlack);
    window_set_window_handlers(s_win, (WindowHandlers){ .load = win_load, .unload = win_unload, .appear = win_appear });
    window_set_click_config_provider(s_win, click_config);
  }
  window_stack_push(s_win, true);
  comm_send_open(s_bot_id);
}

void chat_window_refresh(void) {
  if (s_layer) layer_mark_dirty(s_layer);
}

bool chat_window_is_open(void) {
  return s_win && window_stack_get_top_window() == s_win;
}

const char *chat_window_bot_id(void) { return s_bot_id; }

void chat_window_destroy(void) {
  if (s_win) window_destroy(s_win);
  s_win = NULL;
}
