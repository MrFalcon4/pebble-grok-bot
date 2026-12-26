// Host tests for src/c/bot_icon.c
#include "bot_icon.h"
#include <stdio.h>

static int s_checks, s_fails;
#define CHECK(cond) do { s_checks++; if (!(cond)) { s_fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void test_keywords(void) {
  CHECK(bot_icon_style("demo-atlas", "Atlas").icon == BOT_ICON_COMPASS);
  CHECK(bot_icon_style("demo-research", "Research").icon == BOT_ICON_SEARCH);
  CHECK(bot_icon_style("demo-slow", "Planner").icon == BOT_ICON_CALENDAR);
  CHECK(bot_icon_style("demo-relay", "Relay").icon == BOT_ICON_CHAT);
  CHECK(bot_icon_style("demo-writing", "Writing").icon == BOT_ICON_WRITE);
  CHECK(bot_icon_style("id-1", "Code Helper").icon == BOT_ICON_CODE);
  CHECK(bot_icon_style("id-2", "Work Finance").icon == BOT_ICON_CHART);
  CHECK(bot_icon_style("id-3", "Fitness Coach").icon == BOT_ICON_BOLT);
  CHECK(bot_icon_style("id-4", "Grok").icon == BOT_ICON_SPARK);
  // Case-insensitive matching
  CHECK(bot_icon_style("id-5", "DAILY TASKS").icon == BOT_ICON_CALENDAR);
  CHECK(bot_icon_style("id-6", "devOps").icon == BOT_ICON_CODE);
}

static void test_determinism_and_bounds(void) {
  BotStyle a = bot_icon_style("bot-alpha", "Nova");
  BotStyle b = bot_icon_style("bot-alpha", "Nova");
  CHECK(a.icon == b.icon && a.color_idx == b.color_idx);
  CHECK(a.icon >= 0 && a.icon < BOT_ICON_COUNT);
  CHECK(a.color_idx < BOT_COLOR_COUNT);

  // NULL / empty inputs are safe and in-bounds.
  BotStyle n1 = bot_icon_style(NULL, NULL);
  BotStyle n2 = bot_icon_style("", "");
  CHECK(n1.icon >= 0 && n1.icon < BOT_ICON_COUNT && n1.color_idx < BOT_COLOR_COUNT);
  CHECK(n2.icon >= 0 && n2.icon < BOT_ICON_COUNT && n2.color_idx < BOT_COLOR_COUNT);

  // Multiple IDs spread across palette colors.
  int seen_colors = 0;
  for (int i = 0; i < 32; i++) {
    char id[16];
    snprintf(id, sizeof(id), "bot-%d", i);
    BotStyle st = bot_icon_style(id, "Custom");
    CHECK(st.icon >= 0 && st.icon < BOT_ICON_COUNT);
    CHECK(st.color_idx < BOT_COLOR_COUNT);
    seen_colors |= (1 << st.color_idx);
  }
  CHECK(seen_colors == ((1 << BOT_COLOR_COUNT) - 1));
}

int main(void) {
  test_keywords();
  test_determinism_and_bounds();
  printf("bot_icon: %d checks, %d failures\n", s_checks, s_fails);
  return s_fails ? 1 : 0;
}
