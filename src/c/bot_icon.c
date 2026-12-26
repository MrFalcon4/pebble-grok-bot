#include "bot_icon.h"
#include <stdbool.h>
#include <stddef.h>

static char lower_ascii(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool contains_ci(const char *hay, const char *needle) {
  if (!hay || !needle || !needle[0]) return false;
  for (size_t i = 0; hay[i]; i++) {
    size_t j = 0;
    while (needle[j] && hay[i + j] && lower_ascii(hay[i + j]) == needle[j]) j++;
    if (!needle[j]) return true;
  }
  return false;
}

static uint32_t hash_str(const char *s) {
  uint32_t h = 2166136261u;
  if (s) {
    for (size_t i = 0; s[i]; i++) {
      h ^= (uint8_t)s[i];
      h *= 16777619u;
    }
  }
  // Finalize avalanche so similar IDs (e.g. "bot-1", "bot-2") spread cleanly.
  h ^= h >> 16;
  h *= 0x85ebca6bu;
  h ^= h >> 13;
  h *= 0xc2b2ae35u;
  h ^= h >> 16;
  return h;
}

typedef struct {
  const char *kw;
  BotIconKind icon;
} KeywordRule;

static const KeywordRule s_rules[] = {
  { "atlas",    BOT_ICON_COMPASS },
  { "travel",   BOT_ICON_COMPASS },
  { "map",      BOT_ICON_COMPASS },
  { "trip",     BOT_ICON_COMPASS },
  { "world",    BOT_ICON_COMPASS },
  { "nav",      BOT_ICON_COMPASS },
  { "compass",  BOT_ICON_COMPASS },

  { "research", BOT_ICON_SEARCH },
  { "search",   BOT_ICON_SEARCH },
  { "find",     BOT_ICON_SEARCH },
  { "news",     BOT_ICON_SEARCH },
  { "web",      BOT_ICON_SEARCH },
  { "scout",    BOT_ICON_SEARCH },
  { "study",    BOT_ICON_SEARCH },

  { "plan",     BOT_ICON_CALENDAR },
  { "cal",      BOT_ICON_CALENDAR },
  { "sched",    BOT_ICON_CALENDAR },
  { "task",     BOT_ICON_CALENDAR },
  { "todo",     BOT_ICON_CALENDAR },
  { "remind",   BOT_ICON_CALENDAR },
  { "daily",    BOT_ICON_CALENDAR },
  { "agenda",   BOT_ICON_CALENDAR },

  { "code",     BOT_ICON_CODE },
  { "dev",      BOT_ICON_CODE },
  { "eng",      BOT_ICON_CODE },
  { "tech",     BOT_ICON_CODE },
  { "git",      BOT_ICON_CODE },
  { "hack",     BOT_ICON_CODE },
  { "build",    BOT_ICON_CODE },
  { "debug",    BOT_ICON_CODE },

  { "writ",     BOT_ICON_WRITE },
  { "note",     BOT_ICON_WRITE },
  { "doc",      BOT_ICON_WRITE },
  { "mail",     BOT_ICON_WRITE },
  { "draft",    BOT_ICON_WRITE },
  { "blog",     BOT_ICON_WRITE },
  { "edit",     BOT_ICON_WRITE },
  { "journal",  BOT_ICON_WRITE },

  { "relay",    BOT_ICON_CHAT },
  { "chat",     BOT_ICON_CHAT },
  { "msg",      BOT_ICON_CHAT },
  { "team",     BOT_ICON_CHAT },
  { "slack",    BOT_ICON_CHAT },
  { "comm",     BOT_ICON_CHAT },
  { "talk",     BOT_ICON_CHAT },

  { "work",     BOT_ICON_CHART },
  { "finan",    BOT_ICON_CHART },
  { "stock",    BOT_ICON_CHART },
  { "trade",    BOT_ICON_CHART },
  { "money",    BOT_ICON_CHART },
  { "biz",      BOT_ICON_CHART },
  { "sales",    BOT_ICON_CHART },
  { "stat",     BOT_ICON_CHART },
  { "market",   BOT_ICON_CHART },

  { "fit",      BOT_ICON_BOLT },
  { "health",   BOT_ICON_BOLT },
  { "run",      BOT_ICON_BOLT },
  { "gym",      BOT_ICON_BOLT },
  { "coach",    BOT_ICON_BOLT },
  { "fast",     BOT_ICON_BOLT },
  { "quick",    BOT_ICON_BOLT },
  { "bolt",     BOT_ICON_BOLT },
  { "home",     BOT_ICON_BOLT },
  { "life",     BOT_ICON_BOLT },

  { "grok",     BOT_ICON_SPARK },
  { "spark",    BOT_ICON_SPARK },
  { "star",     BOT_ICON_SPARK },
  { "assist",   BOT_ICON_SPARK },
  { "magic",    BOT_ICON_SPARK },
};

BotStyle bot_icon_style(const char *id, const char *name) {
  const char *key = (id && id[0]) ? id : (name ? name : "");
  uint32_t h = hash_str(key);

  BotStyle st;
  st.color_idx = (uint8_t)(h % BOT_COLOR_COUNT);
  st.icon = (BotIconKind)((h >> 8) % BOT_ICON_COUNT);

  if (name && name[0]) {
    size_t n = sizeof(s_rules) / sizeof(s_rules[0]);
    for (size_t i = 0; i < n; i++) {
      if (contains_ci(name, s_rules[i].kw)) {
        st.icon = s_rules[i].icon;
        break;
      }
    }
  }
  return st;
}
