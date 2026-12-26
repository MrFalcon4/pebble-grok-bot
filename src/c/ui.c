#include "ui.h"
#include "utf8.h"
#include <string.h>

void ui_fill_round(GContext *ctx, GRect r, uint16_t radius, GColor color) {
  graphics_context_set_fill_color(ctx, color);
  graphics_fill_rect(ctx, r, radius, GCornersAll);
}

void ui_text(GContext *ctx, const char *text, const char *font_key, GRect box, GColor color,
             GTextAlignment align, GTextOverflowMode overflow) {
  graphics_context_set_text_color(ctx, color);
  graphics_draw_text(ctx, text, fonts_get_system_font(font_key), box, overflow, align, NULL);
}

GSize ui_measure(const char *text, const char *font_key, int width) {
  return graphics_text_layout_get_content_size(text, fonts_get_system_font(font_key),
                                               GRect(0, 0, width, 2000),
                                               GTextOverflowModeWordWrap, GTextAlignmentLeft);
}

void ui_monogram(const char *name, char *out, size_t out_size) {
  out[0] = '\0';
  if (!name || !name[0] || out_size < 5) return;
  // Skip leading spaces.
  while (*name == ' ') name++;
  if (!*name) return;
  int n = utf8_seq_len((unsigned char)*name);
  if (n <= 0 || (size_t)n >= out_size) n = 1;
  for (int k = 1; k < n; k++) {
    if (!name[k]) { n = k; break; }
  }
  memcpy(out, name, (size_t)n);
  out[n] = '\0';
  if (n == 1 && out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 'a' + 'A');
}

void ui_avatar(GContext *ctx, GPoint center, int radius, const char *name, bool inverted) {
  graphics_context_set_fill_color(ctx, inverted ? GColorBlack : GColorWhite);
  graphics_fill_circle(ctx, center, (uint16_t)radius);
  char mono[5];
  ui_monogram(name, mono, sizeof(mono));
  GRect box = GRect(center.x - radius, center.y - radius - 3, radius * 2, radius * 2);
  ui_text(ctx, mono, radius >= 14 ? FONT_KEY_GOTHIC_18_BOLD : FONT_KEY_GOTHIC_14_BOLD, box,
          inverted ? GColorWhite : GColorBlack, GTextAlignmentCenter, GTextOverflowModeTrailingEllipsis);
}

void ui_mic_glyph(GContext *ctx, GPoint c, GColor color) {
  graphics_context_set_fill_color(ctx, color);
  graphics_context_set_stroke_color(ctx, color);
  graphics_context_set_stroke_width(ctx, 2);
  // Capsule body
  graphics_fill_rect(ctx, GRect(c.x - 3, c.y - 8, 7, 11), 3, GCornersAll);
  // Cradle arc: drawn as a U from two lines and a bottom bar (small, crisp)
  graphics_draw_line(ctx, GPoint(c.x - 6, c.y - 1), GPoint(c.x - 6, c.y + 3));
  graphics_draw_line(ctx, GPoint(c.x + 6, c.y - 1), GPoint(c.x + 6, c.y + 3));
  graphics_draw_line(ctx, GPoint(c.x - 6, c.y + 3), GPoint(c.x + 6, c.y + 3));
  graphics_draw_line(ctx, GPoint(c.x, c.y + 3), GPoint(c.x, c.y + 6));
  graphics_context_set_stroke_width(ctx, 1);
}
