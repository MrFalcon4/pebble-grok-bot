#include "ui.h"
#include "bot_icon.h"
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

// Curated 64-color Pebble Time 2 palette with high legibility on dark UI.
static GColor palette_bg(uint8_t idx) {
  switch (idx % BOT_COLOR_COUNT) {
    case 0: return GColorPictonBlue;
    case 1: return GColorMediumAquamarine;
    case 2: return GColorChromeYellow;
    case 3: return GColorSunsetOrange;
    case 4: return GColorRichBrilliantLavender;
    case 5: return GColorCyan;
    case 6: return GColorRajah;
    default: return GColorLavenderIndigo;
  }
}

static GColor palette_fg(uint8_t idx) {
  switch (idx % BOT_COLOR_COUNT) {
    case 3: // GColorSunsetOrange
    case 7: // GColorLavenderIndigo
      return GColorWhite;
    default:
      return GColorBlack;
  }
}

GColor ui_bot_color(const char *id, const char *name) {
  return palette_bg(bot_icon_style(id, name).color_idx);
}

GColor ui_bot_fg(const char *id, const char *name) {
  return palette_fg(bot_icon_style(id, name).color_idx);
}

static void draw_bot_glyph(GContext *ctx, GPoint c, int radius, BotIconKind icon, GColor fg, GColor bg) {
  int cx = c.x;
  int cy = c.y;
  int s = (radius * 7) / 15;
  if (s < 4) s = 4;
  uint8_t sw = radius >= 18 ? 3 : 2;

  graphics_context_set_fill_color(ctx, fg);
  graphics_context_set_stroke_color(ctx, fg);
  graphics_context_set_stroke_width(ctx, sw);

  switch (icon) {
    case BOT_ICON_SPARK: {
      // Crisp 4-point AI star + tiny accent sparkle in upper right.
      int core = s >= 7 ? 2 : 1;
      graphics_fill_rect(ctx, GRect(cx - 1, cy - s, 3, 2 * s + 1), 1, GCornersAll);
      graphics_fill_rect(ctx, GRect(cx - s, cy - 1, 2 * s + 1, 3), 1, GCornersAll);
      graphics_fill_rect(ctx, GRect(cx - core, cy - core, 2 * core + 1, 2 * core + 1), 1, GCornersAll);
      int dot = s >= 10 ? 2 : 1;
      graphics_fill_rect(ctx, GRect(cx + s - 2 - dot, cy - s + 1, dot + 1, dot + 1), 0, GCornerNone);
      break;
    }

    case BOT_ICON_SEARCH: {
      // Magnifying glass: lens slightly upper-left + angled handle.
      int r_lens = (s * 3) / 5;
      if (r_lens < 3) r_lens = 3;
      GPoint lc = GPoint(cx - s / 4, cy - s / 4);
      graphics_draw_circle(ctx, lc, (uint16_t)r_lens);
      graphics_draw_line(ctx, GPoint(lc.x + r_lens - 1, lc.y + r_lens - 1),
                         GPoint(cx + s - 1, cy + s - 1));
      break;
    }

    case BOT_ICON_CALENDAR: {
      // Calendar card with top binding pegs and header bar.
      int w = 2 * s - 2;
      int h = 2 * s - 3;
      int x = cx - w / 2;
      int y = cy - h / 2 + 1;
      int hdr = s >= 7 ? 4 : 3;
      graphics_context_set_stroke_width(ctx, 2);
      graphics_draw_round_rect(ctx, GRect(x, y, w, h), 2);
      graphics_fill_rect(ctx, GRect(x, y, w, hdr), 1, GCornersAll);
      // Binding pegs
      graphics_fill_rect(ctx, GRect(x + 2, y - 2, 2, 3), 0, GCornerNone);
      graphics_fill_rect(ctx, GRect(x + w - 4, y - 2, 2, 3), 0, GCornerNone);
      if (s >= 6) {
        graphics_fill_rect(ctx, GRect(x + 3, y + hdr + 2, 2, 2), 0, GCornerNone);
        graphics_fill_rect(ctx, GRect(x + w - 5, y + hdr + 2, 2, 2), 0, GCornerNone);
      }
      break;
    }

    case BOT_ICON_CODE: {
      // Terminal prompt ">_"
      int dy = s / 2;
      graphics_draw_line(ctx, GPoint(cx - s + 1, cy - dy), GPoint(cx - 1, cy));
      graphics_draw_line(ctx, GPoint(cx - 1, cy), GPoint(cx - s + 1, cy + dy));
      graphics_draw_line(ctx, GPoint(cx + 1, cy + dy), GPoint(cx + s - 1, cy + dy));
      break;
    }

    case BOT_ICON_WRITE: {
      // Document sheet with text lines.
      int w = 2 * s - 4;
      int h = 2 * s - 1;
      int x = cx - w / 2;
      int y = cy - h / 2;
      graphics_context_set_stroke_width(ctx, 2);
      graphics_draw_round_rect(ctx, GRect(x, y, w, h), 2);
      int lx = x + 2;
      int lw = w - 4;
      if (lw > 1) {
        graphics_fill_rect(ctx, GRect(lx, y + 3, lw, 2), 0, GCornerNone);
        graphics_fill_rect(ctx, GRect(lx, y + 6, lw, 2), 0, GCornerNone);
        if (s >= 7) graphics_fill_rect(ctx, GRect(lx, y + 9, lw - 2, 2), 0, GCornerNone);
      }
      break;
    }

    case BOT_ICON_CHAT: {
      // Speech bubble with tail and subtle dots.
      int w = 2 * s - 1;
      int h = (s * 4) / 3;
      if (h < 7) h = 7;
      int x = cx - w / 2;
      int y = cy - h / 2 - 1;
      graphics_fill_rect(ctx, GRect(x, y, w, h), 3, GCornersAll);
      // Tail at bottom-left
      graphics_fill_rect(ctx, GRect(x + 2, y + h - 1, 3, 3), 0, GCornerNone);
      // Message dots inside bubble
      graphics_context_set_fill_color(ctx, bg);
      int dot_y = y + h / 2;
      if (s >= 7) {
        graphics_fill_circle(ctx, GPoint(cx - 3, dot_y), 1);
        graphics_fill_circle(ctx, GPoint(cx, dot_y), 1);
        graphics_fill_circle(ctx, GPoint(cx + 3, dot_y), 1);
      } else {
        graphics_fill_rect(ctx, GRect(cx - 2, dot_y, 2, 2), 0, GCornerNone);
        graphics_fill_rect(ctx, GRect(cx + 1, dot_y, 2, 2), 0, GCornerNone);
      }
      break;
    }

    case BOT_ICON_CHART: {
      // Three ascending bar-chart columns.
      int bw = s >= 7 ? 3 : 2;
      int gap = s >= 7 ? 2 : 1;
      int total_w = bw * 3 + gap * 2;
      int x0 = cx - total_w / 2;
      int base_y = cy + s - 2;
      int h1 = (s * 3) / 5;
      int h2 = (s * 11) / 10;
      int h3 = (s * 8) / 5;
      graphics_fill_rect(ctx, GRect(x0, base_y - h1, bw, h1), 1, GCornersAll);
      graphics_fill_rect(ctx, GRect(x0 + bw + gap, base_y - h2, bw, h2), 1, GCornersAll);
      graphics_fill_rect(ctx, GRect(x0 + 2 * (bw + gap), base_y - h3, bw, h3), 1, GCornersAll);
      break;
    }

    case BOT_ICON_BOLT: {
      // Lightning bolt.
      int dx = s / 2;
      graphics_draw_line(ctx, GPoint(cx + 1, cy - s + 1), GPoint(cx - dx, cy));
      graphics_draw_line(ctx, GPoint(cx - dx, cy), GPoint(cx + dx, cy));
      graphics_draw_line(ctx, GPoint(cx + dx, cy), GPoint(cx - 1, cy + s - 1));
      break;
    }

    case BOT_ICON_COMPASS: {
      // Compass ring + diagonal needle + center pivot.
      graphics_context_set_stroke_width(ctx, s >= 7 ? 2 : 1);
      graphics_draw_circle(ctx, c, (uint16_t)(s - 1));
      graphics_context_set_stroke_width(ctx, 2);
      int d = (s * 3) / 5;
      graphics_draw_line(ctx, GPoint(cx + d, cy - d), GPoint(cx - d, cy + d));
      graphics_fill_circle(ctx, c, s >= 7 ? 2 : 1);
      if (s >= 7) {
        graphics_context_set_fill_color(ctx, bg);
        graphics_fill_rect(ctx, GRect(cx, cy, 1, 1), 0, GCornerNone);
      }
      break;
    }

    case BOT_ICON_ROBOT:
    default: {
      // Minimal friendly robot head with antenna and glowing eyes.
      int w = 2 * s - 2;
      int h = s + 2;
      int x = cx - w / 2;
      int y = cy - h / 2 + 1;
      // Antenna
      graphics_context_set_stroke_width(ctx, 2);
      graphics_draw_line(ctx, GPoint(cx, y - 3), GPoint(cx, y));
      graphics_fill_circle(ctx, GPoint(cx, y - 3), 1);
      // Head/visor
      graphics_fill_rect(ctx, GRect(x, y, w, h), 3, GCornersAll);
      // Eyes in badge background color
      graphics_context_set_fill_color(ctx, bg);
      int ex = w / 4;
      int ey = y + h / 2;
      if (s >= 7) {
        graphics_fill_circle(ctx, GPoint(cx - ex, ey), 2);
        graphics_fill_circle(ctx, GPoint(cx + ex, ey), 2);
      } else {
        graphics_fill_rect(ctx, GRect(cx - ex - 1, ey - 1, 2, 2), 0, GCornerNone);
        graphics_fill_rect(ctx, GRect(cx + ex, ey - 1, 2, 2), 0, GCornerNone);
      }
      break;
    }
  }

  graphics_context_set_stroke_width(ctx, 1);
}

void ui_bot_avatar(GContext *ctx, GPoint center, int radius, const char *id, const char *name, bool selected) {
  BotStyle st = bot_icon_style(id, name);
  GColor bg = palette_bg(st.color_idx);
  GColor fg = palette_fg(st.color_idx);
  graphics_context_set_fill_color(ctx, bg);
  graphics_fill_circle(ctx, center, (uint16_t)radius);
  if (selected) {
    graphics_context_set_stroke_color(ctx, GColorWhite);
    graphics_context_set_stroke_width(ctx, 1);
    graphics_draw_circle(ctx, center, (uint16_t)radius);
  }
  draw_bot_glyph(ctx, center, radius, st.icon, fg, bg);
}

void ui_grok_emblem(GContext *ctx, GPoint center, int radius) {
  graphics_context_set_fill_color(ctx, GColorPictonBlue);
  graphics_fill_circle(ctx, center, (uint16_t)radius);
  graphics_context_set_stroke_color(ctx, GColorWhite);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_draw_circle(ctx, center, (uint16_t)radius);
  draw_bot_glyph(ctx, center, radius, BOT_ICON_SPARK, GColorWhite, GColorPictonBlue);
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
