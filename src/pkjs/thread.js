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

function clean(text) {
  return String(text).replace(/[\x1e\x00]/g, ' ');
}

/** Encode entries, dropping the oldest until the UTF-8 size fits maxBytes. */
function encode(entries, maxBytes) {
  var list = entries.slice();
  for (;;) {
    var s = list.map(function (e) { return e.role + clean(e.text); }).join(P.RS);
    if (U.byteLength(s) <= maxBytes || list.length === 0) return s;
    list.shift();
  }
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
  encode: encode, decode: decode, MAX_ENTRIES: MAX_ENTRIES
};
