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

// ---------- layout & geometry cache ----------

typedef struct {
  int content_top;
  int content_bottom;   // exclusive
  int bar_top;
  int bar_bottom;
} Layout;

typedef struct {
  uint16_t w;
  uint16_t h;
  uint16_t text_h;
  int32_t y;            // offset from content top
} BubbleGeo;

static BubbleGeo s_geo[MAX_MSGS];
static int s_geo_count;
static int s_geo_content_h;
static uint32_t s_geo_rev;
static int s_geo_width;
static bool s_geo_typing;
static bool s_geo_valid;
static bool s_waiting_reply;      // true after user sends, for haptic pulse on arrival
static uint32_t s_seen_rev;       // last thread_rev positioned on screen

static const char *s_pill_label_cache;
static int s_pill_w_cache;
static const char *s_bar_label_cache;
static int s_bar_w_cache;

static char s_color_id[ID_BYTES];
static char s_color_name[NAME_BYTES];
static GColor s_color_bg;
static GColor s_color_fg;
static bool s_color_valid;

static void ensure_bot_colors(const char *name) {
  if (s_color_valid && strncmp(s_color_id, s_bot_id, ID_BYTES) == 0 &&
      strncmp(s_color_name, name, NAME_BYTES) == 0) {
    return;
  }
  utf8_copy(s_color_id, ID_BYTES, s_bot_id);
  utf8_copy(s_color_name, NAME_BYTES, name);
  s_color_bg = ui_bot_color(s_bot_id, name);
  s_color_fg = ui_bot_fg(s_bot_id, name);
  s_color_valid = true;
}

static Layout layout_for(GRect b) {
  Layout l;
  l.content_top = HEADER_H;
  l.bar_bottom = b.size.h;
  l.bar_top = b.size.h - MICBAR_H;
  l.content_bottom = l.bar_top;
  return l;
}

static bool is_typing_state(void) {
  return thread_is_ours() && (s_m->chat_state == CHAT_THINKING || s_m->chat_state == CHAT_SENDING);
}

static void ensure_layout(int view_w) {
  bool ours = thread_is_ours();
  bool typing = is_typing_state();
  if (s_geo_valid && s_geo_width == view_w && s_geo_typing == typing &&
      ((!ours && s_geo_count == 0) || (ours && s_geo_rev == s_m->thread_rev && s_geo_count == s_m->msg_count))) {
    return;
  }
  s_geo_valid = true;
  s_geo_width = view_w;
  s_geo_typing = typing;
  if (!ours) {
    s_geo_count = 0;
    s_geo_content_h = 0;
    return;
  }
  s_geo_rev = s_m->thread_rev;
  int count = s_m->msg_count;
  if (count > MAX_MSGS) count = MAX_MSGS;
  s_geo_count = count;
  GFont font = fonts_get_system_font(FONT_KEY_GOTHIC_18);
  int y = 6;
  for (int i = 0; i < count; i++) {
    const ThreadMsg *msg = &s_m->msgs[i];
    int max_outer = msg->role == 'U' ? BUBBLE_MAX_W : 176;
    if (max_outer > view_w - 16) max_outer = view_w - 16;
    int max_w = max_outer - 2 * BUBBLE_PAD_X;
    GSize sz = graphics_text_layout_get_content_size(msg->text, font, GRect(0, 0, max_w, 8192),
                                                     GTextOverflowModeWordWrap, GTextAlignmentLeft);
    int w = sz.w + 2 * BUBBLE_PAD_X;
    if (w > max_outer) w = max_outer;
    if (w < 28) w = 28;
    int h = sz.h + 2 * BUBBLE_PAD_Y;
    s_geo[i].w = (uint16_t)w;
    s_geo[i].h = (uint16_t)h;
    s_geo[i].text_h = (uint16_t)sz.h;
    s_geo[i].y = y;
    y += h + MSG_GAP;
  }
  if (typing) y += 30;
  s_geo_content_h = y + 2;
}

static void clamp_scroll(int view_w, const Layout *l) {
  ensure_layout(view_w);
  int view = l->content_bottom - l->content_top;
  int max = s_geo_content_h - view;
  if (max < 0) max = 0;
  bool rev_changed = thread_is_ours() && s_seen_rev != s_m->thread_rev;
  if (rev_changed) s_seen_rev = s_m->thread_rev;
  if (s_stick_bottom) {
    // When a new multi-paragraph reply taller than the viewport arrives, land at
    // its top so the user starts reading from paragraph 1 instead of the end.
    if (rev_changed && s_geo_count > 0 && !s_geo_typing &&
        s_m->msgs[s_geo_count - 1].role == 'A' && s_geo[s_geo_count - 1].h > view - 8) {
      s_scroll = s_geo[s_geo_count - 1].y - 4;
      s_stick_bottom = false;
    } else {
      s_scroll = max;
    }
  }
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
  ensure_bot_colors(name);
  ui_bot_avatar(ctx, GPoint(20, 16), 11, s_bot_id, name, false);

  const char *st = status_label();
  if (st != s_pill_label_cache) {
    GSize ss = ui_measure(st, FONT_KEY_GOTHIC_14_BOLD, 100);
    s_pill_w_cache = ss.w + 12;
    if (s_pill_w_cache < 30) s_pill_w_cache = 30;
    s_pill_label_cache = st;
  }
  int pill_w = s_pill_w_cache;
  GRect pill = GRect(b.size.w - 6 - pill_w, 7, pill_w, 18);
  bool accent = comm_connected() && (s_m->chat_state == CHAT_SENDING || s_m->chat_state == CHAT_THINKING);
  bool warn = comm_connected() && s_m->chat_state == CHAT_UNCERTAIN;
  GColor pill_fg = GColorLightGray;
  if (accent) {
    ui_fill_round(ctx, pill, 8, s_color_bg);
    pill_fg = s_color_fg;
  } else if (warn) {
    ui_fill_round(ctx, pill, 8, GColorWhite);
    pill_fg = GColorBlack;
  } else {
    graphics_context_set_stroke_color(ctx, GColorLightGray);
    graphics_draw_round_rect(ctx, pill, 8);
  }
  ui_text(ctx, st, FONT_KEY_GOTHIC_14_BOLD, GRect(pill.origin.x, pill.origin.y - 2, pill.size.w, 18),
          pill_fg, GTextAlignmentCenter, GTextOverflowModeTrailingEllipsis);

  int name_w = pill.origin.x - 38 - 4;
  ui_text(ctx, name, FONT_KEY_GOTHIC_18_BOLD, GRect(38, 3, name_w, 26), GColorWhite,
          GTextAlignmentLeft, GTextOverflowModeTrailingEllipsis);
  graphics_context_set_stroke_color(ctx, GColorDarkGray);
  graphics_draw_line(ctx, GPoint(0, HEADER_H - 1), GPoint(b.size.w, HEADER_H - 1));
}

static void draw_bubble(GContext *ctx, GRect b, const ThreadMsg *msg, const BubbleGeo *g, int y) {
  bool user = msg->role == 'U';
  bool note = msg->role == 'N';
  int w = g->w;
  int h = g->h;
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
  ui_text(ctx, msg->text, FONT_KEY_GOTHIC_18,
          GRect(x + BUBBLE_PAD_X, y + BUBBLE_PAD_Y - 3, w - 2 * BUBBLE_PAD_X, g->text_h + 6),
          user ? GColorBlack : (note ? GColorLightGray : GColorWhite), GTextAlignmentLeft,
          GTextOverflowModeWordWrap);
}

static void draw_typing(GContext *ctx, int y) {
  const Bot *bot = current_bot();
  ensure_bot_colors(bot ? bot->name : "Grok Bot");
  GRect r = GRect(8, y, 46, 24);
  ui_fill_round(ctx, r, 8, GColorDarkGray);
  graphics_context_set_fill_color(ctx, s_color_bg);
  for (int i = 0; i < 3; i++) graphics_fill_circle(ctx, GPoint(19 + i * 12, y + 12), 3);
}

static void draw_messages(GContext *ctx, GRect b, GRect full, const Layout *l) {
  clamp_scroll(b.size.w, l);
  int clip_top = l->content_top;
  int clip_bottom = l->content_bottom;
  int view = clip_bottom - clip_top;
  int count = s_geo_count;
  if (count == 0 && !s_geo_typing) {
    const char *hint = s_m->note[0] && thread_is_ours() ? s_m->note : "Press SELECT and speak to send a message.";
    ui_text(ctx, hint, FONT_KEY_GOTHIC_18, GRect(16, clip_top + 40, b.size.w - 32, 80), GColorLightGray,
            GTextAlignmentCenter, GTextOverflowModeWordWrap);
  }
  int base_y = clip_top - s_scroll;
  int typing_y = base_y + 6;
  for (int i = 0; i < count; i++) {
    int y = base_y + s_geo[i].y;
    int h = s_geo[i].h;
    if (y + h > clip_top && y < clip_bottom) draw_bubble(ctx, b, &s_m->msgs[i], &s_geo[i], y);
    typing_y = y + h + MSG_GAP;
  }
  if (count > 0 && s_geo_typing) {
    if (typing_y + 24 > clip_top && typing_y < clip_bottom) draw_typing(ctx, typing_y);
  }
  // Repaint header/bar areas that bubbles may have overlapped.
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, GRect(0, 0, b.size.w, clip_top), 0, GCornerNone);
  graphics_fill_rect(ctx, GRect(0, clip_bottom, b.size.w, full.size.h - clip_bottom), 0, GCornerNone);

  // Subtle right-edge scroll indicator for multi-screen threads and long replies.
  if (s_geo_content_h > view && view > 16) {
    int max_scroll = s_geo_content_h - view;
    int track_h = view - 6;
    int thumb_h = (track_h * view) / s_geo_content_h;
    if (thumb_h < 10) thumb_h = 10;
    if (thumb_h > track_h) thumb_h = track_h;
    int thumb_y = clip_top + 3 + (int)(((int64_t)(track_h - thumb_h) * s_scroll) / max_scroll);
    graphics_context_set_fill_color(ctx, GColorLightGray);
    graphics_fill_rect(ctx, GRect(b.size.w - 3, thumb_y, 2, thumb_h), 1, GCornersAll);
  }
}

static void draw_bar(GContext *ctx, GRect b, const Layout *l) {
  GRect bar = GRect(6, l->bar_top + 3, b.size.w - 12, MICBAR_H - 7);
  bool enabled = comm_connected();
  ui_fill_round(ctx, bar, 8, enabled ? GColorWhite : GColorDarkGray);
  GColor fg = enabled ? GColorBlack : GColorLightGray;
  const char *label = enabled ? "Press Select to talk" : "No phone";
  if (label != s_bar_label_cache) {
    // Measure against the full bar width so a longer label is not wrapped or
    // clipped by an artificially small layout box.
    GSize ls = ui_measure(label, FONT_KEY_GOTHIC_18_BOLD, bar.size.w);
    s_bar_w_cache = ls.w;
    s_bar_label_cache = label;
  }
  int total = s_bar_w_cache + 20;
  int x = bar.origin.x + (bar.size.w - total) / 2;
  ui_mic_glyph(ctx, GPoint(x + 6, bar.origin.y + bar.size.h / 2 + 1), fg);
  ui_text(ctx, label, FONT_KEY_GOTHIC_18_BOLD, GRect(x + 20, bar.origin.y - 1, s_bar_w_cache + 6, 26), fg,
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
  if (!comm_connected() || !text || !text[0]) return;
  if (s_m->chat_state == CHAT_SENDING) return;
  if (!comm_send_text(s_bot_id, text)) return;
  if (!thread_is_ours()) {
    model_clear_thread(s_m);
    utf8_copy(s_m->thread_id, ID_BYTES, s_bot_id);
  }
  model_add_local_user(s_m, text);
  s_m->chat_state = CHAT_SENDING;
  s_m->note[0] = '\0';
  s_stick_bottom = true;
  s_waiting_reply = true;
  layer_mark_dirty(s_layer);
}

static void dictation_cb(DictationSession *session, DictationSessionStatus status, char *transcription, void *ctx) {
  if (status == DictationSessionStatusSuccess && transcription && transcription[0]) {
    char text[SEND_BYTES];
    utf8_copy(text, sizeof(text), transcription);
    // Normalize whitespace/control bytes and trim both ends so we never send empty text.
    for (char *p = text; *p; p++) {
      unsigned char ch = (unsigned char)*p;
      if (ch == '\n' || ch == '\r' || ch == '\t' || ch < 0x20 || ch == 0x7f) *p = ' ';
    }
    char *start = text;
    while (*start == ' ') start++;
    size_t len = strlen(start);
    while (len > 0 && start[len - 1] == ' ') start[--len] = '\0';
    if (len > 0) submit_text(start);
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
  if (s_m->chat_state == CHAT_SENDING) return;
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
  if (!s_layer) return;
  GRect b = layer_get_unobstructed_bounds(s_layer);
  Layout l = layout_for(b);
  ensure_layout(b.size.w);
  int view = l.content_bottom - l.content_top;
  int max = s_geo_content_h - view;
  if (max < 0) max = 0;
  int next = s_scroll + dy;
  if (next < 0) next = 0;
  if (next > max) next = max;
  s_stick_bottom = next >= max;
  if (next == s_scroll) return;
  s_scroll = next;
  layer_mark_dirty(s_layer);
}

static void menu_activate(void) {
  int sel = s_menu_sel;
  s_menu = false;
  if (sel == 0) {
    if (comm_connected() && comm_send_check(s_bot_id)) {
      utf8_copy(s_m->note, NOTE_BYTES, "Checking...");
    }
  } else {
    window_stack_pop(true);
  }
  if (s_layer) layer_mark_dirty(s_layer);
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
      if (s_layer) layer_mark_dirty(s_layer);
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
  s_geo_valid = false;
  s_color_valid = false;
  s_waiting_reply = false;
  if (s_bot_id[0]) {
    comm_send_leave();
    s_bot_id[0] = '\0';
  }
}

static void win_appear(Window *w) {
  if (s_layer) layer_mark_dirty(s_layer);
}

void chat_window_open(Model *m, const char *bot_id) {
  s_m = m;
  bool same = strncmp(m->thread_id, bot_id, ID_BYTES) == 0;
  utf8_copy(s_bot_id, ID_BYTES, bot_id);
  utf8_copy(m->last_id, ID_BYTES, bot_id);
  model_mark_dirty_flags(m, MODEL_DIRTY_META);
  if (!same) {
    model_clear_thread(m);
    utf8_copy(m->thread_id, ID_BYTES, bot_id);
    m->chat_state = CHAT_ONLINE;
  }
  m->note[0] = '\0';
  s_menu = false;
  s_scroll = 0;
  s_stick_bottom = true;
  s_geo_valid = false;
  s_color_valid = false;
  s_waiting_reply = (m->chat_state == CHAT_SENDING || m->chat_state == CHAT_THINKING);
  s_seen_rev = m->thread_rev - 1;
  if (!s_win) {
    s_win = window_create();
    window_set_background_color(s_win, GColorBlack);
    window_set_window_handlers(s_win, (WindowHandlers){ .load = win_load, .unload = win_unload, .appear = win_appear });
    window_set_click_config_provider(s_win, click_config);
  }
  if (!window_stack_contains_window(s_win)) window_stack_push(s_win, true);
  comm_send_open(s_bot_id);
}

void chat_window_refresh(void) {
  if (s_waiting_reply && s_m && thread_is_ours()) {
    if (s_m->chat_state == CHAT_ONLINE && s_m->msg_count > 0 &&
        s_m->msgs[s_m->msg_count - 1].role == 'A') {
      s_waiting_reply = false;
      vibes_short_pulse();
    } else if (s_m->chat_state == CHAT_ERROR || s_m->chat_state == CHAT_NO_REPLY ||
               s_m->chat_state == CHAT_UNCERTAIN) {
      s_waiting_reply = false;
    }
  }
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
