// AppMessage protocol shared with src/c/protocol.h. Keep both in sync.
'use strict';

var PLUGIN_UUID = '80ee6780-856f-411f-954b-4553ba7f2af8';

// watch -> phone (cmd)
var WCMD_OPEN = 1;    // idx, id: show this bot's thread
var WCMD_SEND = 2;    // idx, id, text: send text to this bot
var WCMD_CHECK = 3;   // idx, id: read replies now (manual)
var WCMD_LEAVE = 4;   // left the thread: stop polling

// phone -> watch (cmd)
var PCMD_BOTS = 10;   // status (link), total
var PCMD_BOT = 11;    // idx, total, id, name
var PCMD_THREAD = 12; // seq, idx, id, parts, status (chat state)
var PCMD_CHUNK = 13;  // seq, part, text
var PCMD_STATE = 14;  // idx, id, status (chat state), text (optional note)

var LINK_LOADING = 0;
var LINK_OK = 1;
var LINK_SIGNED_OUT = 2;
var LINK_NO_PLUGIN = 3;
var LINK_NO_API = 4;
var LINK_EMPTY = 5;
var LINK_CHOOSE_BOT = 6;

var CHAT_ONLINE = 0;
var CHAT_SENDING = 1;
var CHAT_THINKING = 2;
var CHAT_UNCERTAIN = 3;
var CHAT_ERROR = 4;
var CHAT_NO_REPLY = 5;

var MAX_BOTS = 8;
var ID_BYTES = 48;       // including NUL
var NAME_BYTES = 28;     // including NUL
var SEND_BYTES = 480;    // including NUL; dictation buffer is 512
var CHUNK_BYTES = 700;   // max UTF-8 bytes per chunk payload
var THREAD_BYTES = 4096; // watch thread buffer including NUL

// Thread encoding: records separated by RS (0x1e); each record is a role
// character ('U' user, 'A' agent, 'N' note) followed by the text.
var RS = '\x1e';

module.exports = {
  PLUGIN_UUID: PLUGIN_UUID,
  WCMD_OPEN: WCMD_OPEN, WCMD_SEND: WCMD_SEND, WCMD_CHECK: WCMD_CHECK, WCMD_LEAVE: WCMD_LEAVE,
  PCMD_BOTS: PCMD_BOTS, PCMD_BOT: PCMD_BOT, PCMD_THREAD: PCMD_THREAD, PCMD_CHUNK: PCMD_CHUNK,
  PCMD_STATE: PCMD_STATE,
  LINK_LOADING: LINK_LOADING, LINK_OK: LINK_OK, LINK_SIGNED_OUT: LINK_SIGNED_OUT,
  LINK_NO_PLUGIN: LINK_NO_PLUGIN, LINK_NO_API: LINK_NO_API, LINK_EMPTY: LINK_EMPTY,
  LINK_CHOOSE_BOT: LINK_CHOOSE_BOT,
  CHAT_ONLINE: CHAT_ONLINE, CHAT_SENDING: CHAT_SENDING, CHAT_THINKING: CHAT_THINKING,
  CHAT_UNCERTAIN: CHAT_UNCERTAIN, CHAT_ERROR: CHAT_ERROR, CHAT_NO_REPLY: CHAT_NO_REPLY,
  MAX_BOTS: MAX_BOTS, ID_BYTES: ID_BYTES, NAME_BYTES: NAME_BYTES, SEND_BYTES: SEND_BYTES,
  CHUNK_BYTES: CHUNK_BYTES, THREAD_BYTES: THREAD_BYTES, RS: RS
};
