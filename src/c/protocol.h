// AppMessage protocol shared with src/pkjs/protocol.js. Keep both in sync.
#pragma once

// watch -> phone (cmd)
#define WCMD_OPEN 1
#define WCMD_SEND 2
#define WCMD_CHECK 3
#define WCMD_LEAVE 4

// phone -> watch (cmd)
#define PCMD_BOTS 10
#define PCMD_BOT 11
#define PCMD_THREAD 12
#define PCMD_CHUNK 13
#define PCMD_STATE 14

enum {
  LINK_LOADING = 0,
  LINK_OK = 1,
  LINK_SIGNED_OUT = 2,
  LINK_NO_PLUGIN = 3,
  LINK_NO_API = 4,
  LINK_EMPTY = 5,
  LINK_CHOOSE_BOT = 6,
  LINK_MAX = 6
};

enum {
  CHAT_ONLINE = 0,
  CHAT_SENDING = 1,
  CHAT_THINKING = 2,
  CHAT_UNCERTAIN = 3,
  CHAT_ERROR = 4,
  CHAT_NO_REPLY = 5,
  CHAT_MAX = 5
};

#define MAX_BOTS 8
#define ID_BYTES 48        // including NUL
#define NAME_BYTES 28      // including NUL
#define SEND_BYTES 480     // including NUL; dictation buffer is 512
#define CHUNK_BYTES 700    // max UTF-8 bytes per chunk payload
#define THREAD_BYTES 4096  // watch thread buffer including NUL
#define NOTE_BYTES 84      // including NUL
#define MAX_MSGS 32

#define THREAD_RS '\x1e'
