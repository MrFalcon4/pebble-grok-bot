#include "home_window.h"
#include "chat_window.h"
#include "ui.h"
#include "comm.h"
#include <string.h>

// 200x228: header 32 + 4 rows x 49 = 228, so four rows fit exactly and a
// fifth row never shows as a clipped sliver at the bottom.
#define ROW_H 49
#define LIST_TOP HEADER_H

static Window *s_win;
static Layer *s_layer;
static Model *s_m;
static int s_scroll;       // index of first visible row

// Touch tracking
static bool s_touch_down;
static int16_t s_tx, s_ty, s_ty_last;
static int s_scroll_px_acc;
static bool s_touch_moved;

static int visible_rows(int16_t h) {
  int n = (h - LIST_TOP) / ROW_H;
  return n < 1 ? 1 : n;
}

static void clamp_scroll(int16_t h) {
  int vis = visible_rows(h);
  if (s_m->selected < s_scroll) s_scroll = s_m->selected;
  if (s_m->selected >= s_scroll + vis) s_scroll = s_m->selected - vis + 1;
  int max_scroll = s_m->count - vis;
  if (max_scroll < 0) max_scroll = 0;
  if (s_scroll > max_scroll) s_scroll = max_scroll;
  if (s_scroll < 0) s_scroll = 0;
}

static void preview_for(const Model *m, const Bot *b, char *out, size_t out_size) {
  if (strncmp(m->thread_id, b->id, ID_BYTES) == 0 && m->msg_count > 0) {
    const char *src = m->msgs[m->msg_count - 1].text;
    size_t j = 0;
    bool prev_space = true;
    for (size_t i = 0; src[i] && j + 1 < out_size; i++) {
      char c = src[i];
      if (c == '\n' || c == '\r' || c == '\t') c = ' ';
      if (c == ' ') {
        if (prev_space) continue;
        prev_space = true;
      } else {
        prev_space = false;
      }
      out[j++] = c;
    }
    if (j > 0) {
      out[j] = '\0';
      return;
    }
  }
  snprintf(out, out_size, "Tap to talk");
}

static void draw_header(GContext *ctx, GRect b) {
  ui_text(ctx, "Grok Bot", FONT_KEY_GOTHIC_24_BOLD, GRect(10, -4, 140, 30), GColorWhite,
          GTextAlignmentLeft, GTextOverflowModeTrailingEllipsis);
  // Status dot: mint = connected, hollow = waiting, gray = problem
  GPoint dot = GPoint(b.size.w - 18, 15);
  bool phone = comm_connected();
  if (phone && s_m->link == LINK_OK && !s_m->from_cache) {
    graphics_context_set_fill_color(ctx, GColorMediumAquamarine);
    graphics_fill_circle(ctx, dot, 4);
  } else if (phone && (s_m->link == LINK_LOADING || s_m->from_cache)) {
    graphics_context_set_stroke_color(ctx, GColorWhite);
    graphics_context_set_stroke_width(ctx, 2);
    graphics_draw_circle(ctx, dot, 4);
    graphics_context_set_stroke_width(ctx, 1);
  } else {
    graphics_context_set_fill_color(ctx, GColorLightGray);
    graphics_fill_circle(ctx, dot, 4);
  }
  graphics_context_set_stroke_color(ctx, GColorDarkGray);
  graphics_draw_line(ctx, GPoint(0, HEADER_H - 1), GPoint(b.size.w, HEADER_H - 1));
}

static void draw_setup(GContext *ctx, GRect b, const char *title, const char *body) {
  int top = LIST_TOP + 18;
  ui_grok_emblem(ctx, GPoint(b.size.w / 2, top + 22), 22);
  ui_text(ctx, title, FONT_KEY_GOTHIC_24_BOLD, GRect(8, top + 50, b.size.w - 16, 32), GColorWhite,
          GTextAlignmentCenter, GTextOverflowModeTrailingEllipsis);
  ui_text(ctx, body, FONT_KEY_GOTHIC_18, GRect(12, top + 84, b.size.w - 24, b.size.h - top - 86),
          GColorLightGray, GTextAlignmentCenter, GTextOverflowModeWordWrap);
}

static void draw_row(GContext *ctx, GRect b, int i, int y) {
  const Bot *bot = &s_m->bots[i];
  bool sel = i == s_m->selected;
  GRect card = GRect(6, y + 3, b.size.w - 12, ROW_H - 6);
  if (sel) {
    ui_fill_round(ctx, card, 8, GColorDarkGray);
    graphics_context_set_stroke_color(ctx, ui_bot_color(bot->id, bot->name));
    graphics_draw_round_rect(ctx, card, 8);
  }
  ui_bot_avatar(ctx, GPoint(card.origin.x + 22, y + ROW_H / 2), 15, bot->id, bot->name, sel);
  int tx = card.origin.x + 44;
  int tw = card.size.w - 50;
  ui_text(ctx, bot->name, FONT_KEY_GOTHIC_18_BOLD, GRect(tx, y + 2, tw, 24), GColorWhite,
          GTextAlignmentLeft, GTextOverflowModeTrailingEllipsis);
  char preview[44];
  preview_for(s_m, bot, preview, sizeof(preview));
  ui_text(ctx, preview, FONT_KEY_GOTHIC_14, GRect(tx, y + 24, tw, 18), GColorLightGray,
          GTextAlignmentLeft, GTextOverflowModeTrailingEllipsis);
}

static void layer_update(Layer *layer, GContext *ctx) {
  GRect b = layer_get_unobstructed_bounds(layer);
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, layer_get_bounds(layer), 0, GCornerNone);
  draw_header(ctx, b);

  if (!comm_connected() && s_m->count == 0) {
    draw_setup(ctx, b, "No phone", "Connect your phone to reach your Grok Bots.");
    return;
  }
  switch (s_m->link) {
    case LINK_SIGNED_OUT:
      draw_setup(ctx, b, "Sign in", "Sign in to Grok Bot in the Pebble app settings.");
      return;
    case LINK_CHOOSE_BOT:
      draw_setup(ctx, b, "Choose a bot", "Pick a default bot in Grok Bot settings in the Pebble app.");
      return;
    case LINK_NO_PLUGIN:
      draw_setup(ctx, b, "Plugin missing", "Install the Grok Bot plugin in the Pebble app.");
      return;
    case LINK_NO_API:
      draw_setup(ctx, b, "Update needed", "Update the Pebble phone app to use plugins.");
      return;
    case LINK_EMPTY:
      draw_setup(ctx, b, "No bots", "No Grok Bots found on your account yet.");
      return;
    default:
      break;
  }
  if (s_m->count == 0) {
    ui_text(ctx, "Loading bots...", FONT_KEY_GOTHIC_18, GRect(10, LIST_TOP + 60, b.size.w - 20, 26),
            GColorLightGray, GTextAlignmentCenter, GTextOverflowModeTrailingEllipsis);
    return;
  }

  clamp_scroll(b.size.h);
  int vis = visible_rows(b.size.h);
  for (int i = s_scroll; i < s_m->count && i < s_scroll + vis; i++) {
    int y = LIST_TOP + (i - s_scroll) * ROW_H;
    if (y + ROW_H > b.size.h) break;   // never draw a partially visible row
    draw_row(ctx, b, i, y);
  }
  // Scroll indicator
  if (s_m->count > vis) {
    int track_h = b.size.h - LIST_TOP - 4;
    int thumb_h = track_h * vis / s_m->count;
    if (thumb_h < 8) thumb_h = 8;
    int thumb_y = LIST_TOP + 2 + (track_h - thumb_h) * s_scroll / (s_m->count - vis);
    graphics_context_set_fill_color(ctx, GColorLightGray);
    graphics_fill_rect(ctx, GRect(b.size.w - 3, thumb_y, 2, thumb_h), 1, GCornersAll);
  }
}

static void open_selected(void) {
  if (chat_window_is_open()) return;
  if (s_m->count == 0 || s_m->selected < 0 || s_m->selected >= s_m->count) return;
  if (s_m->link != LINK_OK && !s_m->from_cache) return;
  chat_window_open(s_m, s_m->bots[s_m->selected].id);
}

static void move_sel(int d) {
  if (s_m->count == 0) return;
  int n = s_m->selected + d;
  if (n < 0) n = 0;
  if (n >= s_m->count) n = s_m->count - 1;
  if (n == s_m->selected) return;
  s_m->selected = n;
  layer_mark_dirty(s_layer);
}

static void up_click(ClickRecognizerRef r, void *ctx) { move_sel(-1); }
static void down_click(ClickRecognizerRef r, void *ctx) { move_sel(1); }
static void select_click(ClickRecognizerRef r, void *ctx) { open_selected(); }

static void click_config(void *ctx) {
  window_single_repeating_click_subscribe(BUTTON_ID_UP, 150, up_click);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 150, down_click);
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click);
}

void home_window_touch(const TouchEvent *e) {
  if (!s_layer || window_stack_get_top_window() != s_win) return;
  if (e->non_navigational) return;
  GRect b = layer_get_unobstructed_bounds(s_layer);
  if (e->type == TouchEvent_Touchdown) {
    s_touch_down = true;
    s_touch_moved = false;
    s_tx = e->x;
    s_ty = e->y;
    s_ty_last = e->y;
    s_scroll_px_acc = 0;
  } else if (e->type == TouchEvent_PositionUpdate && s_touch_down) {
    int dy = e->y - s_ty_last;
    s_ty_last = e->y;
    if (abs(e->y - s_ty) > 8 || abs(e->x - s_tx) > 8) s_touch_moved = true;
    s_scroll_px_acc -= dy;
    while (s_scroll_px_acc >= ROW_H) { move_sel(1); s_scroll_px_acc -= ROW_H; }
    while (s_scroll_px_acc <= -ROW_H) { move_sel(-1); s_scroll_px_acc += ROW_H; }
  } else if (e->type == TouchEvent_Liftoff && s_touch_down) {
    s_touch_down = false;
    if (s_touch_moved || e->y < LIST_TOP || e->y >= b.size.h) return;
    int row = s_scroll + (e->y - LIST_TOP) / ROW_H;
    if (row >= 0 && row < s_m->count) {
      s_m->selected = row;
      layer_mark_dirty(s_layer);
      open_selected();
    }
  }
}

static void win_appear(Window *w) {
  layer_mark_dirty(s_layer);
}

static void win_load(Window *w) {
  Layer *root = window_get_root_layer(w);
  s_layer = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_layer, layer_update);
  layer_add_child(root, s_layer);
}

static void win_unload(Window *w) {
  layer_destroy(s_layer);
  s_layer = NULL;
}

void home_window_push(Model *m) {
  s_m = m;
  s_win = window_create();
  window_set_background_color(s_win, GColorBlack);
  window_set_window_handlers(s_win, (WindowHandlers){ .load = win_load, .unload = win_unload, .appear = win_appear });
  window_set_click_config_provider(s_win, click_config);
  window_stack_push(s_win, false);
}

void home_window_refresh(void) {
  if (s_layer) layer_mark_dirty(s_layer);
}

bool home_window_is_top(void) {
  return s_win && window_stack_get_top_window() == s_win;
}

void home_window_destroy(void) {
  if (s_win) window_destroy(s_win);
  s_win = NULL;
}
