// Grok Bot watchapp, phone side. Subscribes to the Grok Bot plugin's
// agent/configured and agent/chats sources, forwards the bot list to the
// watch, and turns watch requests into send_to_agent / read_grok_bot calls.
//
// Rules that matter for reliability:
// - Every action is routed by the bot's instanceId (chat_id), never a name.
// - send_to_agent returns a receipt only. After a receipt we poll
//   read_grok_bot with backoff and diff against the pre-send snapshot.
// - A send whose delivery is uncertain (timeout, network error, 5xx) is never
//   retried automatically; the watch shows UNCERTAIN and the user checks.
// - Only one plugin action runs at a time.
//
// Everything Pebble-specific is injected so the flow runs under Node.
'use strict';

var P = require('./protocol');
var U = require('./utf8');
var R = require('./replies');
var T = require('./thread');
var createSender = require('./sender').createSender;

var ACTION_TIMEOUT_MS = 25000;
var READ_LIMIT = 8;
var POLL_DELAYS_MS = [4000, 6000, 10000, 15000];
var POLL_STEADY_MS = 15000;
var POLL_BUDGET_MS = 90000;
var QUIET_MS = 6000;            // after a new reply, wait this long for more
var FIRST_DATA_TIMEOUT_MS = 20000;
var MAX_ID_CHARS = 64;

function createApp(env) {
  var Pb = env.Pebble;
  var schedule = env.schedule || setTimeout;
  var cancel = env.cancel || clearTimeout;
  var now = env.now || Date.now;
  var log = env.log || function () {};

  var sender = createSender(function (m, ack, nack) { Pb.sendAppMessage(m, ack, nack); }, schedule, log);

  var bots = [];                 // [{ id, name }]
  var haveChats = false;
  var configured = null;         // { ready: bool, text: string } or null
  var link = P.LINK_LOADING;
  var chatsError = null;
  var threads = {};              // instanceId -> thread
  var activeId = null;           // bot whose thread is open on the watch
  var seq = 0;
  var started = false;
  var firstDataTimer = null;

  // Serialized plugin actions.
  var actionBusy = false;
  var actionQueue = [];

  // Polling state for the active bot.
  var poll = null;               // { id, gen, startedAt, timer, gotReply, lastNewAt, step }
  var generation = 0;

  // ---------- helpers ----------

  function threadFor(id) {
    if (!threads[id]) threads[id] = T.createThread();
    return threads[id];
  }

  function botById(id) {
    for (var i = 0; i < bots.length; i++) if (bots[i].id === id) return bots[i];
    return null;
  }

  function indexOfId(id) {
    for (var i = 0; i < bots.length; i++) if (bots[i].id === id) return i;
    return -1;
  }

  function pluginInstalled() {
    if (typeof Pb.enumeratePlugins !== 'function') return null;
    try {
      var list = Pb.enumeratePlugins();
      if (!Array.isArray(list)) return null;
      return list.some(function (p) { return p && p.uuid === P.PLUGIN_UUID; });
    } catch (e) {
      return null;
    }
  }

  function shortText(prop) {
    return prop && prop.shortText && typeof prop.shortText.text === 'string' ? prop.shortText.text : null;
  }

  // ---------- bot list ----------

  function computeLink() {
    if (configured && !configured.ready) {
      return /choose/i.test(configured.text || '') ? P.LINK_CHOOSE_BOT : P.LINK_SIGNED_OUT;
    }
    if (chatsError === 'AUTH_REQUIRED') return P.LINK_SIGNED_OUT;
    if (chatsError === 'NO_API') return P.LINK_NO_API;
    if (chatsError === 'NOT_FOUND' || chatsError === 'PLUGIN_NOT_FOUND') return P.LINK_NO_PLUGIN;
    if (haveChats) return bots.length ? P.LINK_OK : P.LINK_EMPTY;
    if (pluginInstalled() === false) return P.LINK_NO_PLUGIN;
    return P.LINK_LOADING;
  }

  function sendBots() {
    link = computeLink();
    var list = link === P.LINK_OK ? bots : [];
    sender.drop(function (m) { return m.cmd === P.PCMD_BOTS || m.cmd === P.PCMD_BOT; });
    sender.send({ cmd: P.PCMD_BOTS, status: link, total: list.length });
    list.forEach(function (b, i) {
      sender.send({ cmd: P.PCMD_BOT, idx: i, total: list.length,
                    id: U.truncateBytes(b.id, P.ID_BYTES - 1),
                    name: U.truncateBytes(b.name, P.NAME_BYTES - 1) });
    });
  }

  function onConfigured(envelope) {
    var inst = envelope && Array.isArray(envelope.instances) ? envelope.instances[0] : null;
    var props = inst && inst.properties ? inst.properties : null;
    var c = props && props.configured;
    if (!c || !c.boolean || typeof c.boolean.value !== 'boolean') {
      log('configured: malformed envelope ignored');
      return;
    }
    configured = { ready: c.boolean.value, text: shortText(c) || '' };
    sendBots();
  }

  function onChats(envelope) {
    var instances = envelope && Array.isArray(envelope.instances) ? envelope.instances : null;
    if (!instances) { log('chats: malformed envelope ignored'); return; }
    var seen = {};
    var next = [];
    for (var i = 0; i < instances.length && next.length < P.MAX_BOTS; i++) {
      var inst = instances[i];
      if (!inst || typeof inst.instanceId !== 'string') continue;
      var id = inst.instanceId.trim();
      if (!id || id.length > MAX_ID_CHARS || seen[id]) continue;
      var name = shortText(inst.properties && inst.properties.name);
      name = name ? R.stripControls(name).trim() : '';
      if (!name) name = 'Grok Bot';
      seen[id] = true;
      next.push({ id: id, name: name });
    }
    bots = next;
    haveChats = true;
    chatsError = null;
    sendBots();
  }

  function onSourceError(which, err) {
    var code = err && typeof err.code === 'string' ? err.code : 'UNKNOWN';
    log(which + ' error: ' + code);
    if (which === 'chats') chatsError = code;
    else if (code === 'AUTH_REQUIRED') configured = { ready: false, text: 'Sign in in settings' };
    sendBots();
  }

  function subscribe() {
    var specs = [
      { item: 'configured', props: ['name', 'configured'], onData: onConfigured },
      { item: 'chats', props: ['name'], onData: onChats }
    ];
    specs.forEach(function (s) {
      try {
        Pb.subscribeToSource({
          category: 'agent', item: s.item, properties: s.props, plugin: P.PLUGIN_UUID,
          onData: s.onData,
          onError: function (err) { onSourceError(s.item, err); }
        });
      } catch (e) {
        log('subscribe ' + s.item + ' failed');
        onSourceError(s.item, { code: 'UNKNOWN' });
      }
    });
  }

  function start() {
    if (started) return;
    started = true;
    if (typeof Pb.subscribeToSource !== 'function' || typeof Pb.invokeAction !== 'function') {
      log('this Pebble app has no plugin API');
      chatsError = 'NO_API';
      sendBots();
      return;
    }
    subscribe();
    firstDataTimer = schedule(function () {
      firstDataTimer = null;
      if (!haveChats && !configured && link === P.LINK_LOADING) sendBots();
    }, FIRST_DATA_TIMEOUT_MS);
  }

  // ---------- plugin actions (serialized) ----------

  function runAction(action, args, cb) {
    actionQueue.push({ action: action, args: args, cb: cb });
    pumpActions();
  }

  function pumpActions() {
    if (actionBusy || actionQueue.length === 0) return;
    var job = actionQueue.shift();
    actionBusy = true;
    var done = false;
    function finish(result) {
      if (done) return;
      done = true;
      actionBusy = false;
      try { job.cb(result); } finally { pumpActions(); }
    }
    var p;
    try {
      p = Pb.invokeAction({ plugin: P.PLUGIN_UUID, action: job.action, args: job.args,
                            timeoutMs: ACTION_TIMEOUT_MS });
    } catch (e) {
      finish({ ok: false, code: 'EXCEPTION', thrown: true });
      return;
    }
    if (!p || typeof p.then !== 'function') {
      finish({ ok: false, code: 'EXCEPTION', thrown: true });
      return;
    }
    p.then(function (res) {
      if (res && res.ok === false) {
        finish({ ok: false, code: typeof res.code === 'string' ? res.code : 'UNKNOWN',
                 message: typeof res.message === 'string' ? res.message : '' });
      } else {
        finish({ ok: true, text: res && typeof res.text === 'string' ? res.text : '' });
      }
    }, function (err) {
      finish({ ok: false, code: err && typeof err.code === 'string' ? err.code : 'UNKNOWN',
               message: err && typeof err.message === 'string' ? err.message : '', rejected: true });
    });
  }

  /**
   * Classify a failed send.
   * 'not_sent': the plugin says nothing was delivered (INVALID_ARGS, refusal,
   *             "responding slowly, so the message was not sent").
   * 'auth':     signed out / expired.
   * 'uncertain': anything else: timeout, network error, 5xx, host timeout.
   */
  function classifySendFailure(res) {
    var code = res.code || 'UNKNOWN';
    var msg = res.message || '';
    if (code === 'AUTH_REQUIRED') return 'auth';
    if (code === 'INVALID_ARGS') return 'not_sent';
    if (code === 'PLUGIN_UNAVAILABLE' && /not sent|did not accept/i.test(msg)) return 'not_sent';
    return 'uncertain';
  }

  function agentTexts(th) {
    return th.entries.filter(function (e) { return e.role === 'A'; })
      .map(function (e) { return e.text; });
  }

  function readBot(id, cb) {
    runAction('read_grok_bot', { chat_id: id, limit: READ_LIMIT }, function (res) {
      if (!res.ok) { cb(res, null); return; }
      var bot = botById(id);
      var parsed = R.parseRead(res.text, bot ? [bot.name] : []);
      if (!parsed.ok) { cb({ ok: false, code: 'BAD_RESULT' }, null); return; }
      cb(res, parsed);
    });
  }

  // ---------- watch updates ----------

  function sendThread(id) {
    if (id !== activeId) return;
    var th = threadFor(id);
    var idx = indexOfId(id);
    var body = T.encode(th.entries, P.THREAD_BYTES - 1);
    var chunks = body.length ? U.chunkBytes(body, P.CHUNK_BYTES) : [];
    var mySeq = ++seq;
    var wid = U.truncateBytes(id, P.ID_BYTES - 1);
    sender.drop(function (m) {
      return (m.cmd === P.PCMD_THREAD || m.cmd === P.PCMD_CHUNK) && m.seq !== mySeq;
    });
    sender.send({ cmd: P.PCMD_THREAD, seq: mySeq, idx: idx, id: wid, parts: chunks.length, status: th.state });
    chunks.forEach(function (c, i) {
      sender.send({ cmd: P.PCMD_CHUNK, seq: mySeq, part: i, text: c });
    });
  }

  function sendState(id, note) {
    if (id !== activeId) return;
    var th = threadFor(id);
    var m = { cmd: P.PCMD_STATE, idx: indexOfId(id), id: U.truncateBytes(id, P.ID_BYTES - 1), status: th.state };
    if (note) m.text = U.truncateBytes(note, 80);
    sender.send(m);
  }

  function setState(id, state, note) {
    var th = threadFor(id);
    th.state = state;
    th.note = note || '';
    sendState(id, note);
  }

  // ---------- polling ----------

  function stopPolling() {
    generation++;
    if (poll && poll.timer) cancel(poll.timer);
    poll = null;
  }

  function startPolling(id) {
    stopPolling();
    poll = { id: id, gen: generation, startedAt: now(), step: 0, timer: null, gotReply: false, lastNewAt: 0 };
    schedulePoll(POLL_DELAYS_MS[0]);
  }

  function schedulePoll(delay) {
    if (!poll) return;
    var p = poll;
    if (p.timer) cancel(p.timer);
    p.timer = schedule(function () { p.timer = null; doPoll(p); }, delay);
  }

  function pollAlive(p) {
    return poll === p && p.gen === generation && activeId === p.id;
  }

  function doPoll(p) {
    if (!pollAlive(p)) return;
    readBot(p.id, function (res, parsed) {
      if (!pollAlive(p)) return;
      var th = threadFor(p.id);
      var t = now();
      if (parsed) {
        var fresh;
        if (!th.baselineKnown && !th.snapshot) {
          // No baseline at all: this read defines it. Show any replies not
          // already in the thread, but do not count them as the answer.
          T.syncAgentReplies(th, parsed.replies);
          th.snapshot = parsed.replies;
          th.baselineKnown = true;
          sendThread(p.id);
          fresh = [];
        } else {
          fresh = R.newReplies(th.snapshot || [], parsed.replies);
        }
        if (fresh.length > 0) {
          fresh.forEach(function (r) { T.push(th, 'A', r); });
          th.snapshot = parsed.replies;
          th.snapshotOk = true;
          p.gotReply = true;
          p.lastNewAt = t;
          th.state = P.CHAT_ONLINE;
          sendThread(p.id);
        } else if (p.gotReply && t - p.lastNewAt >= QUIET_MS) {
          stopPolling();
          return;
        }
      }
      var elapsed = t - p.startedAt;
      if (elapsed >= POLL_BUDGET_MS) {
        if (!p.gotReply) setState(p.id, P.CHAT_NO_REPLY, 'No reply yet. Hold SELECT to check.');
        stopPolling();
        return;
      }
      p.step++;
      var next = p.gotReply ? QUIET_MS :
        (p.step < POLL_DELAYS_MS.length ? POLL_DELAYS_MS[p.step] : POLL_STEADY_MS);
      if (elapsed + next > POLL_BUDGET_MS + QUIET_MS) next = Math.max(1000, POLL_BUDGET_MS + QUIET_MS - elapsed);
      schedulePoll(next);
    });
  }

  // ---------- watch requests ----------

  function validId(v) {
    return typeof v === 'string' && v.length > 0 && v.length <= MAX_ID_CHARS;
  }

  /** Resolve the bot a watch request names: by id, checked against the list when we have one. */
  function resolveBot(payload) {
    var id = payload.id;
    if (!validId(id)) return null;
    if (haveChats && bots.length && !botById(id)) return null;
    return id;
  }

  function onOpen(payload) {
    var id = resolveBot(payload);
    if (!id) { log('open: unknown bot'); return; }
    if (activeId !== id) stopPolling();
    activeId = id;
    var th = threadFor(id);
    sendThread(id);
    readBot(id, function (res, parsed) {
      if (parsed) {
        T.syncAgentReplies(th, parsed.replies);
        if (!th.pending) {
          th.snapshot = parsed.replies;
          th.snapshotOk = true;
          th.baselineKnown = true;
        } else if (!th.baselineKnown && !th.snapshot) {
          th.snapshot = parsed.replies;
          th.baselineKnown = true;
        }
        if (th.state === P.CHAT_ERROR) th.state = P.CHAT_ONLINE;
        sendThread(id);
      } else if (res.code === 'AUTH_REQUIRED') {
        configured = { ready: false, text: 'Sign in in settings' };
        sendBots();
      } else if (th.entries.length === 0) {
        setState(id, P.CHAT_ERROR, 'Could not load replies');
      }
    });
  }

  function onSend(payload) {
    var id = resolveBot(payload);
    if (!id) { log('send: unknown bot'); return; }
    if (typeof payload.text !== 'string') { log('send: text missing'); return; }
    var text = R.stripControls(payload.text.replace(/[\r\n]+/g, ' ')).trim();
    if (!text || U.byteLength(text) >= P.SEND_BYTES) { log('send: bad text length'); return; }
    var th = threadFor(id);
    if (th.state === P.CHAT_SENDING) { log('send: already sending'); return; }
    if (activeId !== id) { stopPolling(); activeId = id; }
    stopPolling();

    function doSend(snapshot, snapshotOk) {
      th.snapshot = snapshot;
      th.snapshotOk = snapshotOk;
      th.baselineKnown = snapshot !== null;
      th.state = P.CHAT_SENDING;
      runAction('send_to_agent', { message: text, chat_id: id }, function (res) {
        if (res.ok) {
          T.push(th, 'U', text);
          th.pending = text;
          th.state = P.CHAT_THINKING;
          sendThread(id);
          if (activeId === id) startPolling(id);
          return;
        }
        var kind = classifySendFailure(res);
        log('send failed: ' + res.code + ' -> ' + kind);
        if (kind === 'auth') {
          configured = { ready: false, text: 'Sign in in settings' };
          sendBots();
          th.state = P.CHAT_ERROR;
          sendThread(id);
          return;
        }
        if (kind === 'not_sent') {
          T.push(th, 'N', 'Not sent: ' + text);
          th.state = P.CHAT_ERROR;
          sendThread(id);
          sendState(id, 'Message was not sent');
          return;
        }
        // Uncertain: never resend automatically.
        T.push(th, 'U', text);
        th.pending = text;
        th.state = P.CHAT_UNCERTAIN;
        sendThread(id);
      });
    }

    if (th.snapshotOk && th.snapshot) {
      doSend(th.snapshot, true);
    } else {
      th.state = P.CHAT_SENDING;
      sendState(id);
      readBot(id, function (res, parsed) {
        if (parsed) {
          doSend(parsed.replies, true);
          return;
        }
        // Pre-send read failed. Never fall back to an empty baseline: that
        // would flag every existing reply as new. Use the last known snapshot,
        // else the replies already shown in the thread, else no baseline.
        if (th.snapshot) {
          doSend(th.snapshot, false);
        } else {
          var shown = agentTexts(th);
          doSend(shown.length ? shown : null, false);
        }
      });
    }
  }

  function onCheck(payload) {
    var id = resolveBot(payload);
    if (!id) { log('check: unknown bot'); return; }
    if (activeId !== id) { stopPolling(); activeId = id; }
    var th = threadFor(id);
    readBot(id, function (res, parsed) {
      if (!parsed) {
        if (res.code === 'AUTH_REQUIRED') {
          configured = { ready: false, text: 'Sign in in settings' };
          sendBots();
        }
        sendState(id, 'Could not read replies');
        return;
      }
      var before = th.snapshot;
      var fresh = before ? R.newReplies(before, parsed.replies) : [];
      T.syncAgentReplies(th, parsed.replies);
      th.snapshot = parsed.replies;
      th.snapshotOk = true;
      th.baselineKnown = true;
      if (th.state === P.CHAT_UNCERTAIN || th.state === P.CHAT_THINKING || th.state === P.CHAT_NO_REPLY ||
          th.state === P.CHAT_ERROR) {
        if (fresh.length > 0 || th.state !== P.CHAT_UNCERTAIN) th.state = P.CHAT_ONLINE;
      }
      if (fresh.length > 0) th.pending = null;
      sendThread(id);
      if (th.state === P.CHAT_UNCERTAIN) sendState(id, 'No new reply yet');
    });
  }

  function onLeave() {
    stopPolling();
    activeId = null;
  }

  function onHello() {
    start();
    sendBots();
    if (activeId) sendThread(activeId);
  }

  function intField(v) {
    return typeof v === 'number' && isFinite(v) ? v : null;
  }

  function onAppMessage(e) {
    var p = (e && e.payload) || {};
    if (p.hello !== undefined) { onHello(); return; }
    var cmd = intField(p.cmd);
    if (cmd === null) return;
    if (cmd === P.WCMD_OPEN) onOpen(p);
    else if (cmd === P.WCMD_SEND) onSend(p);
    else if (cmd === P.WCMD_CHECK) onCheck(p);
    else if (cmd === P.WCMD_LEAVE) onLeave();
    else log('unknown cmd ' + cmd);
  }

  return {
    start: start,
    onAppMessage: onAppMessage,
    _debug: function () {
      return { bots: bots, link: computeLink(), activeId: activeId, threads: threads,
               polling: !!poll, queued: actionQueue.length, busy: actionBusy };
    }
  };
}

module.exports = {
  createApp: createApp, classifySendFailure: null,
  POLL_DELAYS_MS: POLL_DELAYS_MS, POLL_BUDGET_MS: POLL_BUDGET_MS, QUIET_MS: QUIET_MS,
  ACTION_TIMEOUT_MS: ACTION_TIMEOUT_MS
};
