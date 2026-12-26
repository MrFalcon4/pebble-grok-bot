'use strict';
var test = require('node:test');
var assert = require('node:assert');
var createApp = require('../../src/pkjs/app').createApp;
var P = require('../../src/pkjs/protocol');
var T = require('../../src/pkjs/thread');
var h = require('./helpers');

var UUID = P.PLUGIN_UUID;

function boot() {
  var clock = h.createClock();
  var fake = h.createPebble();
  var app = createApp({ Pebble: fake.P, schedule: clock.schedule, cancel: clock.cancel, now: clock.now });
  app.start();
  fake.subs.configured.onData({ instances: [{ instanceId: 'grok-bot', properties: {
    configured: { boolean: { value: true }, shortText: { text: 'Connected' } } } }] });
  fake.subs.chats.onData({ instances: [
    { instanceId: 'id-atlas', properties: { name: { shortText: { text: 'Atlas' } } } },
    { instanceId: 'id-twin-1', properties: { name: { shortText: { text: 'Twin' } } } },
    { instanceId: 'id-twin-2', properties: { name: { shortText: { text: 'Twin' } } } }
  ] });
  clock.advance(20000);   // let the one-shot first-data timer fire
  return { clock: clock, fake: fake, app: app };
}

function nextCall(b, action) {
  var c = b.fake.invocations.shift();
  assert.ok(c, 'expected a ' + action + ' call');
  assert.strictEqual(c.req.action, action);
  assert.strictEqual(c.req.plugin, UUID);
  return c;
}

function repliesFromFixture(text) {
  if (typeof text !== 'string') return { name: 'Grok Bot', replies: [] };
  var no = ' has no replies yet.';
  if (text.length > no.length && text.slice(-no.length) === no && text.indexOf('\n') === -1) {
    return { name: text.slice(0, -no.length), replies: [] };
  }
  var sep = text.indexOf(': ');
  var name = sep > 0 ? text.slice(0, sep) : 'Grok Bot';
  var body = sep > 0 ? text.slice(sep + 2) : text;
  // Legacy fixtures use "\n\n" only between distinct single-paragraph replies.
  var replies = body ? body.split(/\n\n+/).map(function (r) { return r.trim(); }).filter(Boolean) : [];
  return { name: name, replies: replies };
}

function pluginReadText(name, replies, limit) {
  limit = Math.max(1, Math.min(20, limit || 3));
  var list = (replies || []).slice(-limit);
  return list.length ? name + ': ' + list.join('\n\n') : name + ' has no replies yet.';
}

async function answerRead(b, text, replyList) {
  var fixture = Array.isArray(replyList)
    ? { name: (typeof text === 'string' && text) ? text : 'Atlas', replies: replyList }
    : repliesFromFixture(text);
  var first = null;
  var chatId = null;
  for (var n = 0; n < 24; n++) {
    await h.flush();
    var pending = b.fake.invocations.filter(function (c) { return c.req.action === 'read_grok_bot'; });
    if (!pending.length) break;
    if (chatId && pending[0].req.args.chat_id !== chatId) break;
    var c = nextCall(b, 'read_grok_bot');
    if (!first) first = c;
    chatId = c.req.args.chat_id;
    c.resolve({ ok: true, text: pluginReadText(fixture.name, fixture.replies, c.req.args.limit) });
    await h.flush();
    await h.flush();
  }
  assert.ok(first, 'expected a read_grok_bot call');
  return first;
}

async function failRead(b, err) {
  await h.flush();
  var c = nextCall(b, 'read_grok_bot');
  c.reject(err || { ok: false, code: 'PLUGIN_UNAVAILABLE', message: 'timeout' });
  await h.flush();
  await h.flush();
  return c;
}

function threads(b) {
  // Reassemble thread transfers sent to the watch.
  var out = [];
  var cur = null;
  b.fake.sent.forEach(function (m) {
    if (m.cmd === P.PCMD_THREAD) {
      cur = { id: m.id, status: m.status, parts: m.parts, text: '' };
      out.push(cur);
      if (m.parts === 0) cur = null;
    } else if (m.cmd === P.PCMD_CHUNK && cur) {
      cur.text += m.text;
    }
  });
  return out.map(function (t) { t.entries = T.decode(t.text); return t; });
}

function lastThread(b) {
  var t = threads(b);
  return t[t.length - 1];
}

function states(b) {
  return b.fake.sent.filter(function (m) { return m.cmd === P.PCMD_STATE || m.cmd === P.PCMD_THREAD; })
    .map(function (m) { return m.status; });
}

// Timer delays except the one-shot 20 s first-data timer started at boot.
function pollDelays(b) {
  return b.clock.delays().filter(function (d) { return d !== 20000; }).sort(function (a, c) { return a - c; });
}

function reads(b) {
  return b.fake.invocations.filter(function (c) { return c.req.action === 'read_grok_bot'; }).length;
}

test('bot list is forwarded with instanceIds', function () {
  var b = boot();
  var bots = b.fake.sent.filter(function (m) { return m.cmd === P.PCMD_BOT; });
  assert.deepStrictEqual(bots.map(function (m) { return m.id; }), ['id-atlas', 'id-twin-1', 'id-twin-2']);
});

test('routing uses instanceId, never a name; unknown ids are ignored', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-twin-2' } });
  var c = await answerRead(b, 'Twin has no replies yet.');
  assert.strictEqual(c.req.args.chat_id, 'id-twin-2');

  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-twin-1', text: 'hello' } });
  var pre = await answerRead(b, 'Twin has no replies yet.');   // no baseline for this bot yet
  assert.strictEqual(pre.req.args.chat_id, 'id-twin-1');
  var s = nextCall(b, 'send_to_agent');
  assert.strictEqual(s.req.args.chat_id, 'id-twin-1');
  assert.strictEqual(s.req.args.message, 'hello');

  var before = b.fake.invocations.length;
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'Twin', text: 'ambiguous' } });
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'Atlas' } });
  b.app.onAppMessage({ payload: { cmd: P.WCMD_CHECK, id: 42 } });
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN } });
  await h.flush();
  assert.strictEqual(b.fake.invocations.length, before);
});

test('send: receipt then polling finds the new reply and settles after the quiet period', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: old reply');

  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'do it' } });
  await h.flush();
  var s = nextCall(b, 'send_to_agent');   // baseline already known: no pre-send read
  s.resolve({ ok: true, text: 'Message sent to Atlas.' });
  await h.flush();
  assert.strictEqual(lastThread(b).status, P.CHAT_THINKING);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + e.text; }),
    ['Aold reply', 'Udo it']);

  // Backoff schedule: first poll after 4000 ms.
  assert.deepStrictEqual(pollDelays(b), [4000]);
  b.clock.advance(4000);
  await answerRead(b, 'Atlas: old reply');
  assert.deepStrictEqual(pollDelays(b), [6000]);
  b.clock.advance(6000);
  await answerRead(b, 'Atlas: old reply');
  assert.deepStrictEqual(pollDelays(b), [10000]);
  b.clock.advance(10000);
  await answerRead(b, 'Atlas: old reply');
  assert.deepStrictEqual(pollDelays(b), [15000]);
  b.clock.advance(15000);
  await answerRead(b, 'Atlas: old reply\n\nfirst part');
  assert.strictEqual(lastThread(b).status, P.CHAT_ONLINE);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + e.text; }),
    ['Aold reply', 'Udo it', 'Afirst part']);
  // After a reply, poll again after the quiet period for multi-message answers.
  assert.deepStrictEqual(pollDelays(b), [6000]);
  b.clock.advance(6000);
  await answerRead(b, 'Atlas: old reply\n\nfirst part\n\nsecond part');
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + e.text; }),
    ['Aold reply', 'Udo it', 'Afirst part', 'Asecond part']);
  assert.deepStrictEqual(pollDelays(b), [6000]);
  b.clock.advance(6000);
  await answerRead(b, 'Atlas: old reply\n\nfirst part\n\nsecond part');
  // Quiet for QUIET_MS: polling stops.
  assert.strictEqual(b.app._debug().polling, false);
  assert.strictEqual(b.clock.pending(), 0);
});

test('polling stops at the budget with NO REPLY when nothing arrives', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas has no replies yet.');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'hi' } });
  await h.flush();
  nextCall(b, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  var polls = 0;
  for (var i = 0; i < 40 && b.app._debug().polling; i++) {
    var d = pollDelays(b)[0];
    assert.ok(d <= 15000, 'poll delay too long: ' + d);
    b.clock.advance(d);
    await answerRead(b, 'Atlas has no replies yet.');
    polls++;
  }
  assert.strictEqual(b.app._debug().polling, false);
  assert.ok(polls >= 5 && polls <= 12, 'polls=' + polls);
  assert.strictEqual(states(b)[states(b).length - 1], P.CHAT_NO_REPLY);
});

test('polling is cancelled on leave and on switching bots', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas has no replies yet.');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'hi' } });
  await h.flush();
  nextCall(b, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  assert.strictEqual(b.app._debug().polling, true);
  b.app.onAppMessage({ payload: { cmd: P.WCMD_LEAVE } });
  assert.strictEqual(b.app._debug().polling, false);
  b.clock.advance(60000);
  await h.flush();
  assert.strictEqual(reads(b), 0);

  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas has no replies yet.');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'again' } });
  await h.flush();
  nextCall(b, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  assert.strictEqual(b.app._debug().polling, true);
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-twin-1' } });
  assert.strictEqual(b.app._debug().polling, false);
  await answerRead(b, 'Twin has no replies yet.');
  b.clock.advance(60000);
  await h.flush();
  assert.strictEqual(reads(b), 0);
});

test('a poll in flight when the user leaves does not update the watch', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas has no replies yet.');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'hi' } });
  await h.flush();
  nextCall(b, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  b.clock.advance(4000);
  await h.flush();
  var c = nextCall(b, 'read_grok_bot');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_LEAVE } });
  var n = b.fake.sent.length;
  c.resolve({ ok: true, text: 'Atlas: late reply' });
  await h.flush();
  await h.flush();
  assert.strictEqual(b.fake.sent.length, n);
  assert.strictEqual(b.app._debug().polling, false);
  assert.deepStrictEqual(pollDelays(b), []);
});

test('uncertain delivery is shown as UNCERTAIN and never resent', async function () {
  var failures = [
    { ok: false, code: 'PLUGIN_UNAVAILABLE', message: 'Grok Bot delivery is uncertain. Check Grok Bot before sending again.' },
    { ok: false, code: 'TIMEOUT', message: 'timed out' },
    { ok: false, code: 'UNKNOWN', message: '' }
  ];
  for (var i = 0; i < failures.length; i++) {
    var b = boot();
    b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
    await answerRead(b, 'Atlas: old');
    b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'maybe' } });
    await h.flush();
    nextCall(b, 'send_to_agent').reject(failures[i]);
    await h.flush();
    await h.flush();
    assert.strictEqual(lastThread(b).status, P.CHAT_UNCERTAIN, JSON.stringify(failures[i]));
    b.clock.advance(120000);
    await h.flush();
    var sends = b.fake.invocations.filter(function (c) { return c.req.action === 'send_to_agent'; });
    assert.strictEqual(sends.length, 0, 'must not resend');
    assert.strictEqual(b.fake.invocations.length, 0);
  }
});

test('definite "not sent" failures are reported as errors, auth failures as signed out', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: old');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'x' } });
  await h.flush();
  nextCall(b, 'send_to_agent').reject({ ok: false, code: 'PLUGIN_UNAVAILABLE',
    message: 'Grok Bot is responding slowly, so the message was not sent.' });
  await h.flush();
  await h.flush();
  assert.strictEqual(lastThread(b).status, P.CHAT_ERROR);
  assert.ok(lastThread(b).entries.some(function (e) { return e.role === 'N' && /Not sent/.test(e.text); }));

  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'y' } });
  await h.flush();
  nextCall(b, 'send_to_agent').reject({ ok: false, code: 'INVALID_ARGS', message: 'bad' });
  await h.flush();
  await h.flush();
  assert.strictEqual(lastThread(b).status, P.CHAT_ERROR);

  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'z' } });
  await h.flush();
  nextCall(b, 'send_to_agent').reject({ ok: false, code: 'AUTH_REQUIRED', message: 'sign in' });
  await h.flush();
  await h.flush();
  var bots = b.fake.sent.filter(function (m) { return m.cmd === P.PCMD_BOTS; });
  assert.strictEqual(bots[bots.length - 1].status, P.LINK_SIGNED_OUT);
});

test('pre-send read failure falls back to the last known snapshot', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: one\n\ntwo');
  // Make the snapshot stale: a manual check fails, snapshotOk stays... still true.
  // Simulate unknown freshness by failing the open read of a fresh app instead.
  var b2 = boot();
  b2.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await failRead(b2);                                  // open read fails: no baseline
  b2.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'go' } });
  await failRead(b2);                                  // pre-send read fails too
  var s = nextCall(b2, 'send_to_agent');
  s.resolve({ ok: true, text: 'sent' });
  await h.flush();
  b2.clock.advance(4000);
  await answerRead(b2, 'Atlas: one\n\ntwo');            // only old replies
  var lt = lastThread(b2);
  assert.deepStrictEqual(lt.entries.filter(function (e) { return e.role === 'A'; })
    .map(function (e) { return e.text; }), ['one', 'two']);
  assert.strictEqual(lt.status, P.CHAT_THINKING, 'old replies must not count as the answer');
  b2.clock.advance(6000);
  await answerRead(b2, 'Atlas: one\n\ntwo\n\nthree');   // the real answer
  lt = lastThread(b2);
  assert.deepStrictEqual(lt.entries.filter(function (e) { return e.role === 'A'; })
    .map(function (e) { return e.text; }), ['one', 'two', 'three']);
  assert.strictEqual(lt.status, P.CHAT_ONLINE);
});

test('pre-send read failure uses replies already shown when the open read worked earlier', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: one');
  // Force the pre-send path to re-read by making the snapshot not ok: send,
  // uncertain result keeps snapshot; instead check direct behavior below.
  var th = b.app._debug().threads['id-atlas'];
  th.snapshotOk = false;
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'go' } });
  await failRead(b);
  nextCall(b, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  assert.deepStrictEqual(th.snapshot, ['one']);
  b.clock.advance(4000);
  await answerRead(b, 'Atlas: one');
  assert.strictEqual(lastThread(b).status, P.CHAT_THINKING);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + e.text; }), ['Aone', 'Ugo']);
});

test('opening a bot twice does not duplicate replies on the phone side', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: one\n\ntwo');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_LEAVE } });
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: one\n\ntwo');
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + e.text; }), ['Aone', 'Atwo']);
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: two\n\nthree');
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + e.text; }),
    ['Aone', 'Atwo', 'Athree']);
});

test('manual check after uncertain delivery picks up a new reply', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: old');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'maybe' } });
  await h.flush();
  nextCall(b, 'send_to_agent').reject({ ok: false, code: 'PLUGIN_UNAVAILABLE', message: 'delivery is uncertain' });
  await h.flush();
  await h.flush();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_CHECK, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: old');
  assert.strictEqual(lastThread(b).status, P.CHAT_UNCERTAIN);
  b.app.onAppMessage({ payload: { cmd: P.WCMD_CHECK, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: old\n\nanswer');
  assert.strictEqual(lastThread(b).status, P.CHAT_ONLINE);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + e.text; }),
    ['Aold', 'Umaybe', 'Aanswer']);
});

test('long threads are sent as UTF-8-safe chunks of at most 700 bytes', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  var reps = [];
  for (var i = 0; i < 8; i++) reps.push(('Réponse 😀 ' + i + ' ').repeat(12));
  await answerRead(b, 'Atlas: ' + reps.join('\n\n'));
  var chunks = b.fake.sent.filter(function (m) { return m.cmd === P.PCMD_CHUNK; });
  assert.ok(chunks.length >= 2);
  var U = require('../../src/pkjs/utf8');
  chunks.forEach(function (c) { assert.ok(U.byteLength(c.text) <= 700); });
  assert.strictEqual(lastThread(b).entries.length, 8);
});

test('thread encoding round-trips and drops oldest entries to fit', function () {
  var th = T.createThread();
  T.push(th, 'U', 'hi');
  T.push(th, 'A', 'yo');
  assert.deepStrictEqual(T.decode(T.encode(th.entries, 4095)), [{ role: 'U', text: 'hi' }, { role: 'A', text: 'yo' }]);
  var multi = 'Para one\n\nPara two\n- item';
  assert.deepStrictEqual(T.decode(T.encode([{ role: 'A', text: multi }], 4095)), [{ role: 'A', text: multi }]);
  var enc = T.encode([{ role: 'A', text: 'aaaa' }, { role: 'A', text: 'bbbb' }], 6);
  assert.strictEqual(enc, 'Abbbb');
  for (var i = 0; i < 40; i++) T.push(th, 'A', 'r' + i);
  assert.strictEqual(th.entries.length, T.MAX_ENTRIES);
});

test('single oversized reply is truncated UTF-8-safely instead of encoding empty', function () {
  var U = require('../../src/pkjs/utf8');
  var huge = 'é'.repeat(2500);  // 5000 UTF-8 bytes
  var enc = T.encode([{ role: 'A', text: huge }], 4095);
  assert.ok(enc.length > 0);
  assert.strictEqual(enc[0], 'A');
  assert.ok(U.byteLength(enc) <= 4095);
  assert.ok(enc.endsWith('\u2026'));
});

test('repeated unchanged configured/chats updates do not spam BLE; hello forces resend', function () {
  var b = boot();
  var sentAfterBoot = b.fake.sent.length;
  // Plugin refreshes configured every 60s with identical state.
  b.fake.subs.configured.onData({ instances: [{ instanceId: 'grok-bot', properties: {
    configured: { boolean: { value: true }, shortText: { text: 'Connected' } } } }] });
  b.fake.subs.chats.onData({ instances: [
    { instanceId: 'id-atlas', properties: { name: { shortText: { text: 'Atlas' } } } },
    { instanceId: 'id-twin-1', properties: { name: { shortText: { text: 'Twin' } } } },
    { instanceId: 'id-twin-2', properties: { name: { shortText: { text: 'Twin' } } } }
  ] });
  assert.strictEqual(b.fake.sent.length, sentAfterBoot);
  // Explicit watch hello always forces a fresh push.
  b.app.onAppMessage({ payload: { hello: 1 } });
  assert.ok(b.fake.sent.length > sentAfterBoot);
});

test('send coalesces with an in-flight open read instead of issuing a second read', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  // User sends while the open read is still in flight.
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'fast' } });
  await answerRead(b, 'Atlas: prior');
  // Next plugin call must be send_to_agent directly, NOT a second read_grok_bot.
  var s = nextCall(b, 'send_to_agent');
  assert.strictEqual(s.req.args.message, 'fast');
  s.resolve({ ok: true, text: 'sent' });
  await h.flush();
  assert.strictEqual(lastThread(b).status, P.CHAT_THINKING);
});

test('switching bots cancels queued reads for the previous bot', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  // Open twin-1 while atlas read is in flight, then immediately switch to twin-2.
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-twin-1' } });
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-twin-2' } });
  await answerRead(b, 'Atlas has no replies yet.');
  // twin-1's queued open read should have been dropped; next read is twin-2.
  var c = await answerRead(b, 'Twin: hi');
  assert.strictEqual(c.req.args.chat_id, 'id-twin-2');
  assert.strictEqual(reads(b), 0);
});

test('hung plugin promise triggers JS watchdog timeout without deadlocking queue', async function () {
  var b = boot();
  var appMod = require('../../src/pkjs/app');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await h.flush();
  nextCall(b, 'read_grok_bot'); // intentionally never resolve or reject
  b.clock.advance(appMod.ACTION_WATCHDOG_MS);
  await h.flush();
  assert.strictEqual(b.app._debug().busy, false);
  // Queue still works for subsequent actions.
  b.app.onAppMessage({ payload: { cmd: P.WCMD_CHECK, id: 'id-atlas' } });
  var c = await answerRead(b, 'Atlas: recovered');
  assert.strictEqual(c.req.args.chat_id, 'id-atlas');
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.text; }), ['recovered']);
});

test('polling stops immediately on AUTH_REQUIRED and INVALID_ARGS', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas has no replies yet.');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'hi' } });
  await h.flush();
  nextCall(b, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  b.clock.advance(4000);
  await failRead(b, { ok: false, code: 'AUTH_REQUIRED', message: 'expired' });
  assert.strictEqual(b.app._debug().polling, false);
  var botsMsgs = b.fake.sent.filter(function (m) { return m.cmd === P.PCMD_BOTS; });
  assert.strictEqual(botsMsgs[botsMsgs.length - 1].status, P.LINK_SIGNED_OUT);

  var b2 = boot();
  b2.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b2, 'Atlas has no replies yet.');
  b2.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'hi' } });
  await h.flush();
  nextCall(b2, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  b2.clock.advance(4000);
  await failRead(b2, { ok: false, code: 'INVALID_ARGS', message: 'Atlas is unavailable.' });
  assert.strictEqual(b2.app._debug().polling, false);
  assert.strictEqual(states(b2)[states(b2).length - 1], P.CHAT_ERROR);
});

test('reopening a thinking chat picks up an arrived reply and clears pending', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: old');
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'question' } });
  await h.flush();
  nextCall(b, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_LEAVE } });
  b.clock.advance(10000);
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas: old\n\nanswer while away');
  assert.strictEqual(lastThread(b).status, P.CHAT_ONLINE);
  assert.strictEqual(b.app._debug().threads['id-atlas'].pending, null);
  assert.strictEqual(b.app._debug().polling, false);
});

test('opening a chat keeps a multi-paragraph reply in one bubble', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  var reply = 'Here is the plan:\n\n- Move the review\n- Tell the team\n\nDone.';
  await answerRead(b, 'Atlas', [reply]);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + ':' + e.text; }),
    ['A:' + reply]);
});

test('opening a chat reconstructs mixed single and multi-paragraph replies', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  var replies = [
    'Morning.',
    'Notes:\n\n1. First\n2. Second\n\nThanks.',
    '## Done\n\nAll set.'
  ];
  await answerRead(b, 'Atlas', replies);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.text; }), replies);
});

test('polling after send keeps a multi-paragraph answer in one bubble', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas', ['old reply']);
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'do it' } });
  await h.flush();
  nextCall(b, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  b.clock.advance(4000);
  var answer = 'Moved it.\n\nThursday at 15:00 works.\n\nI told the team.';
  await answerRead(b, 'Atlas', ['old reply', answer]);
  assert.strictEqual(lastThread(b).status, P.CHAT_ONLINE);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + e.text; }),
    ['Aold reply', 'Udo it', 'A' + answer]);
});

test('manual check reconstructs a newly arrived multi-paragraph reply', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas', ['old']);
  b.app.onAppMessage({ payload: { cmd: P.WCMD_CHECK, id: 'id-atlas' } });
  var answer = 'Two paragraphs.\n\nStill one reply.';
  await answerRead(b, 'Atlas', ['old', answer]);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.text; }), ['old', answer]);
});

test('no-replies state stays empty', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas has no replies yet.');
  assert.deepStrictEqual(lastThread(b).entries, []);
});

test('a long multi-paragraph reply near the thread budget stays one record', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  var reply = ('Paragraph with accents é and emoji 😀.\n\n').repeat(40).trim();
  await answerRead(b, 'Atlas', [reply]);
  var entries = lastThread(b).entries;
  assert.strictEqual(entries.length, 1);
  assert.strictEqual(entries[0].role, 'A');
  assert.ok(entries[0].text.indexOf('\n\n') !== -1);
  var U = require('../../src/pkjs/utf8');
  assert.ok(U.byteLength(T.encode(entries, 4095)) <= 4095);
});

test('sliding window after several multi-paragraph replies keeps later bubbles intact', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  var first = [];
  for (var i = 0; i < 8; i++) first.push('Reply ' + i + '\n\nBody ' + i);
  await answerRead(b, 'Atlas', first);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.text; }), first);
  b.app.onAppMessage({ payload: { cmd: P.WCMD_CHECK, id: 'id-atlas' } });
  var next = first.slice(1).concat(['Reply 8\n\nBody 8']);
  await answerRead(b, 'Atlas', next);
  var texts = lastThread(b).entries.map(function (e) { return e.text; });
  assert.ok(texts.indexOf('Reply 8\n\nBody 8') !== -1);
  assert.ok(texts.indexOf('Reply 7\n\nBody 7') !== -1);
});

test('sender watchdog recovers when sendAppMessage hangs without ack/nack', function () {
  var createSender = require('../../src/pkjs/sender').createSender;
  var SEND_TIMEOUT_MS = require('../../src/pkjs/sender').SEND_TIMEOUT_MS;
  var clock = h.createClock();
  var attempts = 0;
  var delivered = [];
  var sender = createSender(function (m, ack) {
    attempts++;
    if (attempts >= 2) { delivered.push(m); ack(); }
    // First attempt deliberately never invokes ack or nack.
  }, clock.schedule, function () {}, clock.cancel);

  var doneOk = null;
  sender.send({ cmd: 1 }, function (ok) { doneOk = ok; });
  assert.strictEqual(attempts, 1);
  clock.advance(SEND_TIMEOUT_MS + 300);
  assert.strictEqual(attempts, 2);
  assert.strictEqual(doneOk, true);
  assert.strictEqual(delivered.length, 1);
  assert.strictEqual(clock.pending(), 0);
});

test('reconstructTail skips final network call when oldest prefix has no blank line', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  var replies = ['Short old reply', 'Newer reply\n\nwith two paragraphs'];
  var calls = 0;
  for (var i = 0; i < 10; i++) {
    await h.flush();
    if (!b.fake.invocations.length) break;
    var c = nextCall(b, 'read_grok_bot');
    calls++;
    c.resolve({ ok: true, text: pluginReadText('Atlas', replies, c.req.args.limit) });
    await h.flush();
    await h.flush();
  }
  assert.strictEqual(calls, 2, 'should finish in limit:8 + limit:1 without extra limit:2 read');
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.text; }), replies);
});

test('reconstructTail stops early once newest replies already fill watch thread budget', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  var big1 = ('Older A ' + 'a'.repeat(120) + '\n\n') + 'b'.repeat(120);
  var big2 = ('Older B ' + 'c'.repeat(120) + '\n\n') + 'd'.repeat(120);
  var big3 = ('Older C ' + 'e'.repeat(120) + '\n\n') + 'f'.repeat(120);
  var newest1 = 'Recent 1\n\n' + 'x'.repeat(2200);
  var newest2 = 'Recent 2\n\n' + 'y'.repeat(2200);
  var replies = [big1, big2, big3, newest1, newest2];
  var calls = 0;
  for (var i = 0; i < 10; i++) {
    await h.flush();
    if (!b.fake.invocations.length) break;
    var c = nextCall(b, 'read_grok_bot');
    calls++;
    c.resolve({ ok: true, text: pluginReadText('Atlas', replies, c.req.args.limit) });
    await h.flush();
    await h.flush();
  }
  // limit:8 + limit:1 + limit:2 = 3 calls (already > 4095 B), skips limit:3 and limit:4.
  assert.strictEqual(calls, 3);
  // Future poll after send still aligns cleanly with the preserved prefix snapshot.
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'next' } });
  await h.flush();
  nextCall(b, 'send_to_agent').resolve({ ok: true, text: 'sent' });
  await h.flush();
  b.clock.advance(4000);
  await answerRead(b, 'Atlas', replies.concat(['Fresh answer\n\npart two']));
  var texts = lastThread(b).entries.map(function (e) { return e.text; });
  assert.strictEqual(texts[texts.length - 1], 'Fresh answer\n\npart two');
});

test('cold presend uses single read baseline without running reconstructTail', async function () {
  var b = boot();
  var existing = ['Old 1\n\nBody 1', 'Old 2\n\nBody 2', 'Old 3\n\nBody 3'];
  b.app.onAppMessage({ payload: { cmd: P.WCMD_SEND, id: 'id-atlas', text: 'quick send' } });
  await h.flush();
  var pre = nextCall(b, 'read_grok_bot');
  pre.resolve({ ok: true, text: pluginReadText('Atlas', existing, pre.req.args.limit) });
  await h.flush();
  await h.flush();
  // Next call must be send_to_agent immediately (no limit:1..7 peel before sending!).
  var s = nextCall(b, 'send_to_agent');
  assert.strictEqual(s.req.args.message, 'quick send');
  s.resolve({ ok: true, text: 'sent' });
  await h.flush();
  b.clock.advance(4000);
  await answerRead(b, 'Atlas', existing.concat(['Answer\n\nSecond paragraph']));
  assert.strictEqual(lastThread(b).status, P.CHAT_ONLINE);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.role + ':' + e.text; }),
    ['U:quick send', 'A:Answer\n\nSecond paragraph']);
});

test('manual check recovers cleanly if another reply arrives mid-reconstruction', async function () {
  var b = boot();
  b.app.onAppMessage({ payload: { cmd: P.WCMD_OPEN, id: 'id-atlas' } });
  await answerRead(b, 'Atlas', ['old']);
  b.app.onAppMessage({ payload: { cmd: P.WCMD_CHECK, id: 'id-atlas' } });

  // First limit:8 sees ['old', 'R1\n\nP2'].
  await h.flush();
  var c1 = nextCall(b, 'read_grok_bot');
  c1.resolve({ ok: true, text: pluginReadText('Atlas', ['old', 'R1\n\nP2'], c1.req.args.limit) });
  await h.flush();
  await h.flush();

  // Before limit:1 runs, a brand new reply 'R2' arrives on the server!
  var updated = ['old', 'R1\n\nP2', 'R2'];
  await answerRead(b, 'Atlas', updated);
  assert.deepStrictEqual(lastThread(b).entries.map(function (e) { return e.text; }), updated);
});
