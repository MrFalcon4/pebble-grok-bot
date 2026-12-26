// Parsing and diffing of the Grok Bot plugin's read_grok_bot result.
//
// read_grok_bot returns { text } which is either
//   "<bot name>: <reply1>\n\n<reply2>..."   (oldest first)
// or
//   "<bot name> has no replies yet."
// The bot name is the plugin's own name for the bot, which can differ from the
// nickname shown in agent/chats, so the prefix is detected, not assumed.
'use strict';

var NO_REPLIES_SUFFIX = ' has no replies yet.';

function stripControls(s) {
  // Drop C0 controls except \n and \t, and DEL (includes our record separator).
  return s.replace(/[\x00-\x08\x0b-\x1f\x7f]/g, function (ch) {
    return ch === '\t' ? ' ' : '';
  });
}

/**
 * @returns {{ ok: boolean, name: string|null, replies: string[] }}
 */
function parseRead(text, knownNames) {
  if (typeof text !== 'string') return { ok: false, name: null, replies: [] };
  var t = text.replace(/\r\n?/g, '\n').trim();
  if (!t) return { ok: false, name: null, replies: [] };

  if (t.length > NO_REPLIES_SUFFIX.length &&
      t.slice(-NO_REPLIES_SUFFIX.length) === NO_REPLIES_SUFFIX && t.indexOf('\n') === -1) {
    return { ok: true, name: t.slice(0, -NO_REPLIES_SUFFIX.length), replies: [] };
  }

  var names = (knownNames || []).filter(function (n) { return typeof n === 'string' && n.length > 0; });
  // Longest known name first so "Work" does not shadow "Work Bot".
  names.sort(function (a, b) { return b.length - a.length; });
  var name = null;
  var body = null;
  for (var i = 0; i < names.length; i++) {
    if (t.indexOf(names[i] + ': ') === 0) {
      name = names[i];
      body = t.slice(names[i].length + 2);
      break;
    }
  }
  if (body === null) {
    // Unknown prefix: the plugin writes "<name>: " before the first reply.
    // Take the first ": " on the first line, only if short enough to be a name.
    var firstLine = t.split('\n')[0];
    var sep = firstLine.indexOf(': ');
    if (sep > 0 && sep <= 64) {
      name = t.slice(0, sep);
      body = t.slice(sep + 2);
    } else {
      // No recognizable prefix: keep everything as one reply rather than lose text.
      body = t;
    }
  }

  var replies = body.split(/\n\n+/).map(function (r) { return stripControls(r).trim(); })
    .filter(function (r) { return r.length > 0; });
  return { ok: true, name: name, replies: replies };
}

function sameList(a, b) {
  if (a.length !== b.length) return false;
  for (var i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
  return true;
}

/**
 * Replies in `after` that were not in the `before` snapshot.
 * read_grok_bot returns the last `limit` replies, so when a new reply arrives
 * the window can slide: before = [r1..rn], after = [r2..rn, new].
 * Find the largest k where the last k of `before` equal the first k of `after`;
 * the rest of `after` is new.
 */
function newReplies(before, after) {
  before = before || [];
  after = after || [];
  if (sameList(before, after)) return [];
  var maxK = Math.min(before.length, after.length);
  for (var k = maxK; k > 0; k--) {
    var match = true;
    for (var j = 0; j < k; j++) {
      if (before[before.length - k + j] !== after[j]) { match = false; break; }
    }
    if (match) return after.slice(k);
  }
  // No overlap: the window moved past everything we knew, or history changed.
  return after.slice();
}

module.exports = { parseRead: parseRead, newReplies: newReplies, stripControls: stripControls };
