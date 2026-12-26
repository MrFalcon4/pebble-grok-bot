# Grok Bot for Pebble Time 2

A watchapp for talking to your Grok Bots from the wrist. It uses the official
Pebble **Grok Bot plugin** (`80ee6780-856f-411f-954b-4553ba7f2af8`) on the phone.
The watch never talks to the network itself, and the app holds no tokens.

Target: Pebble Time 2 (`emery`), 200x228, 64 colors, touch, microphone. Emery only.

## Install and set up

1. Install the Grok Bot plugin in the Pebble phone app and sign in from the plugin's settings.
2. Open `pebble-grok-bot.pbw` with the Pebble app (or use the developer connection) and accept the permission prompt (microphone, and invoking the Grok Bot plugin).
3. Open **Grok Bot** on the watch.

Not published to the app store.

## Latest build

Download the newest merged `main` build from this permanent link:

https://github.com/MrFalcon4/pebble-grok-bot/releases/download/latest/pebble-grok-bot.pbw

On your phone, open that URL and open the downloaded `pebble-grok-bot.pbw` with the Pebble app to install it on a Pebble Time 2. Merging a pull request into `main` tests, builds, and replaces this file automatically. Pull request builds are also uploaded as workflow artifacts on the matching Actions run.

## Controls

| Where | Input | Action |
|---|---|---|
| Bot list | UP / DOWN, or swipe up/down | Move the selection |
| Bot list | SELECT, or tap a row | Open that bot's chat |
| Chat | SELECT, or tap the mic bar | Dictate a message and send it |
| Chat | UP / DOWN, or swipe | Scroll the thread |
| Chat | Long SELECT | Options: **Check replies**, **Switch bot** |
| Chat | BACK, or swipe right from the left edge | Back to the bot list |

Status pill in the chat header: ONLINE, SENDING, THINKING, UNCERTAIN, ERROR, NO REPLY, NO PHONE.

**UNCERTAIN** means the phone could not confirm delivery (timeout, network error, server error).
The app never resends automatically, so a message is not delivered twice. Use long SELECT,
**Check replies** to see whether the bot answered before you send again.

Setup screens: **Sign in**, **Choose a bot**, **Plugin missing**, **Update needed**, **No bots**,
and **No phone** (shown when the phone is disconnected and no bots are cached).

## Architecture

- **Watch (C, `src/c/`)**: `home_window` (bot list, color badges, and setup screens), `chat_window` (cached bubble layout,
  scroll indicator, haptic reply pulse, status pill, mic bar, options menu, dictation), `bot_icon` (deterministic vector icons and 64-color palette),
  `model` (bot list, thread, persistent cache), `thread` (thread encoding and chunk reassembly),
  `comm` (AppMessage, 1024 B inbox / 768 B outbox), `utf8` (bounds-checked, UTF-8-safe copies).
- **Phone (PKJS, `src/pkjs/`)**: subscribes to the plugin sources `agent/configured` and
  `agent/chats`, forwards the bot list to the watch, and maps watch requests to the plugin actions
  `send_to_agent` and `read_grok_bot`. Every action is routed by the bot's `instanceId`.
  After a send receipt it polls `read_grok_bot` with backoff (4, 6, 10, 15 s, then every 15 s,
  90 s budget) and stops when the reply settles or the chat is left. The plugin joins assistant
  messages with blank lines, so reply boundaries are recovered from a known snapshot or by
  peeling `limit: 1` tails; a multi-paragraph reply stays one watch bubble. Long replies are
  split into UTF-8-safe chunks.
- **Emulator demo**: the emulator has no plugin host, so `GROKBOT_DEMO=1 pebble build` bundles
  `tools/demo/grokbot_demo.js`, a fake plugin with fake bots. The release build replaces it with an
  inert stub.

## Build and test

```sh
pebble clean && pebble build          # release build -> build/pebble-grok-bot.pbw
GROKBOT_DEMO=1 pebble build           # emulator demo build
GROKBOT_DEMO=1 GROKBOT_DEMO_SCENE=signedout pebble build   # demo build, signed out
npm test                              # 44 Node tests + host C tests
sh tests/c/run.sh                     # host C tests, ASan/UBSan, -Werror
```

Always run `pebble clean` before a release build that follows a demo build.
Compiler warnings are errors (`-Wall -Wextra -Werror` plus extra checks, see `wscript`).

## Verified

- Release build for emery: 0 compiler warnings. Static RAM 33,584 B (text 20,844 + data 668 + bss 12,072).
- Host C tests: 376 checks, 0 failures. Node tests: 44/44.
- Emery emulator (demo builds): all seven screens captured in `../screens/`.
  Runtime heap: 24 B at `main()`, 2,968 B after AppMessage opens, peak 3,240 B after opening a chat
  and sending; exit reports `Still allocated <0B>`.
- Measurements: `docs/logs/measurements.txt`.

## Physical-watch checklist

Not yet tested on a phone or a real Pebble Time 2:

- [ ] Install the Grok Bot plugin, sign in, install this app, accept the permission prompt.
- [ ] Bot list shows your real bots with the right names; cached list appears instantly on relaunch.
- [ ] SELECT opens dictation; the transcribed text is sent to the bot you opened (check in the phone app).
- [ ] Reply arrives and is shown; long replies and non-ASCII text (accents, emoji) are not cut mid-character.
- [ ] Long SELECT menu: Check replies, Switch bot.
- [ ] Touch: tap a row, swipe the list, scroll the thread, swipe right to go back.
- [ ] Signed out in plugin settings shows **Sign in**; phone Bluetooth off shows **No phone** or the NO PHONE pill.
- [ ] Airplane mode / poor network during a send shows UNCERTAIN and does not resend.
- [ ] Leave the app and relaunch: no crash, thread and bot list restored.
- [ ] Battery: no unusual drain while a chat is open (polling stops when the chat closes).
