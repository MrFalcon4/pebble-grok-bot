// Deterministic bot icon and accent color selection. Pure C, host-testable.
#pragma once
#include <stdint.h>

typedef enum {
  BOT_ICON_SPARK = 0,     // 4-point AI spark (Grok / AI / Assistant)
  BOT_ICON_SEARCH,        // Magnifying glass (Research / Search / News)
  BOT_ICON_CALENDAR,      // Calendar card (Planner / Schedule / Tasks)
  BOT_ICON_CODE,          // Terminal prompt >_ (Code / Dev / Tech)
  BOT_ICON_WRITE,         // Document lines (Writing / Notes / Mail)
  BOT_ICON_CHAT,          // Speech bubble (Relay / Chat / Team)
  BOT_ICON_CHART,         // Ascending bars (Work / Finance / Stats)
  BOT_ICON_BOLT,          // Lightning bolt (Fitness / Quick / Home)
  BOT_ICON_COMPASS,       // Compass dial (Atlas / Travel / Map)
  BOT_ICON_ROBOT,         // Minimal robot face (Agent / fallback)
  BOT_ICON_COUNT
} BotIconKind;

#define BOT_COLOR_COUNT 8

typedef struct {
  BotIconKind icon;
  uint8_t color_idx;      // 0..BOT_COLOR_COUNT-1
} BotStyle;

// Pick a semantic icon (based on bot name keywords, else hashed from id/name)
// and a stable color index from the 8-color Pebble Time 2 palette.
BotStyle bot_icon_style(const char *id, const char *name);
