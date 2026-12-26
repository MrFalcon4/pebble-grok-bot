// Shared drawing helpers and layout constants for the 200x228 emery screen.
#pragma once
#include <pebble.h>

#define SCREEN_W 200
#define HEADER_H 32
#define MICBAR_H 36

void ui_fill_round(GContext *ctx, GRect r, uint16_t radius, GColor color);
void ui_text(GContext *ctx, const char *text, const char *font_key, GRect box, GColor color,
             GTextAlignment align, GTextOverflowMode overflow);
GSize ui_measure(const char *text, const char *font_key, int width);

// Circular monogram avatar: filled circle with the first letter of name.
void ui_avatar(GContext *ctx, GPoint center, int radius, const char *name, bool inverted);

// Bot accent color and contrasting foreground color from Pebble's 64-color palette.
GColor ui_bot_color(const char *id, const char *name);
GColor ui_bot_fg(const char *id, const char *name);

// Colorful circular vector icon badge for a bot (scales cleanly for list and header).
void ui_bot_avatar(GContext *ctx, GPoint center, int radius, const char *id, const char *name, bool selected);

// Brand Grok spark emblem for setup screens.
void ui_grok_emblem(GContext *ctx, GPoint center, int radius);

// Microphone glyph centered at c, height about 14 px.
void ui_mic_glyph(GContext *ctx, GPoint c, GColor color);

// First UTF-8 character of name, uppercased if ASCII, into out (>= 5 bytes).
void ui_monogram(const char *name, char *out, size_t out_size);
