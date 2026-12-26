// Per-bot conversation kept on the phone while the app runs, and its encoding
// for the watch.
'use strict';

var P = require('./protocol');
var U = require('./utf8');
var R = require('./replies');

var MAX_ENTRIES = 24;

function createThread() {
  // snapshot: latest known reply list. baselineKnown: false when no reply list
  // is known at all (e.g. the pre-send read failed), so the next successful
  // read must establish the baseline instead of being diffed against [].
  return { entries: [], snapshot: null, snapshotOk: false, baselineKnown: false,
           pending: null, state: P.CHAT_ONLINE, note: '' };
}

function push(thread, role, text) {
  thread.entries.push({ role: role, text: text });
  while (thread.entries.length > MAX_ENTRIES) thread.entries.shift();
}

/** Merge the latest read into the thread, keeping user messages and notes in place. */
function syncAgentReplies(thread, replies) {
  var shown = thread.entries.filter(function (e) { return e.role === 'A'; })
    .map(function (e) { return e.text; });
  if (shown.length === 0) {
    for (var r = replies.length - 1; r >= 0; r--) thread.entries.unshift({ role: 'A', text: replies[r] });
  } else {
    R.newReplies(shown, replies).forEach(function (t) { thread.entries.push({ role: 'A', text: t }); });
  }
  while (thread.entries.length > MAX_ENTRIES) thread.entries.shift();
}

/** Replace agent bubbles when the phone thread has no user/note rows yet.
 * Used while a cold open peels history from newest to oldest. */
function setAgentReplies(thread, replies) {
  var hasOther = thread.entries.some(function (e) { return e.role !== 'A'; });
  if (hasOther) {
    syncAgentReplies(thread, replies);
    return;
  }
  thread.entries = (replies || []).map(function (t) { return { role: 'A', text: t }; });
  while (thread.entries.length > MAX_ENTRIES) thread.entries.shift();
}

function clean(text) {
  return String(text).replace(/[\x1e\x00]/g, ' ');
}

/** Encode entries, keeping the newest that fit within maxBytes UTF-8 bytes.
 * If even the single newest entry exceeds maxBytes, truncate it UTF-8-safely
 * instead of dropping it and leaving the screen blank. */
function encode(entries, maxBytes) {
  if (!entries || entries.length === 0 || maxBytes < 1) return '';
  var chosen = [];
  var used = 0;
  for (var i = entries.length - 1; i >= 0; i--) {
    var rec = entries[i].role + clean(entries[i].text);
    var bytes = U.byteLength(rec);
    var sep = chosen.length > 0 ? 1 : 0;
    if (used + sep + bytes <= maxBytes) {
      chosen.push(rec);
      used += sep + bytes;
    } else {
      if (chosen.length === 0) {
        var text = clean(entries[i].text);
        var trimmed = maxBytes >= 5
          ? U.truncateBytes(text, maxBytes - 4) + '\u2026'
          : U.truncateBytes(text, maxBytes - 1);
        chosen.push(entries[i].role + trimmed);
      }
      break;
    }
  }
  chosen.reverse();
  return chosen.join(P.RS);
}

function decode(s) {
  if (!s) return [];
  return s.split(P.RS).filter(function (r) { return r.length > 0; }).map(function (r) {
    var role = r.charAt(0);
    if (role !== 'U' && role !== 'A' && role !== 'N') return { role: 'A', text: r };
    return { role: role, text: r.slice(1) };
  });
}

module.exports = {
  createThread: createThread, push: push, syncAgentReplies: syncAgentReplies,
  setAgentReplies: setAgentReplies, encode: encode, decode: decode, MAX_ENTRIES: MAX_ENTRIES
};
