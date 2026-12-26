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
// - Only one plugin action runs at a time, with a JS-side watchdog so a hung
//   host promise cannot deadlock the queue.
//
// Everything Pebble-specific is injected so the flow runs under Node.
'use strict';

var P = require('./protocol');
var U = require('./utf8');
var R = require('./replies');
var T = require('./thread');
var createSender = require('./sender').createSender;

var ACTION_TIMEOUT_MS = 25000;
var ACTION_WATCHDOG_MS = ACTION_TIMEOUT_MS + 5000;
var READ_LIMIT = 8;
var POLL_DELAYS_MS = [4000, 6000, 10000, 15000];
var POLL_STEADY_MS = 15000;
var POLL_BUDGET_MS = 90000;
var QUIET_MS = 6000;            // after a new reply, wait this long for more
var FIRST_DATA_TIMEOUT_MS = 20000;
var MAX_ID_CHARS = 64;

/**
 * Classify a failed send.
 * 'not_sent': the plugin says nothing was delivered (INVALID_ARGS, refusal,
 *             "responding slowly, so the message was not sent").
 * 'auth':     signed out / expired.
 * 'uncertain': anything else: timeout, network error, 5xx, host timeout.
 */
function classifySendFailure(res) {
  var code = (res && res.code) || 'UNKNOWN';
  var msg = (res && res.message) || '';
  if (code === 'AUTH_REQUIRED') return 'auth';
  if (code === 'INVALID_ARGS') return 'not_sent';
  if (code === 'PLUGIN_UNAVAILABLE' && /not sent|did not accept/i.test(msg)) return 'not_sent';
  return 'uncertain';
}

function createApp(env) {
  var Pb = env.Pebble;
  var schedule = env.schedule || setTimeout;
  var cancel = env.cancel || clearTimeout;
  var now = env.now || Date.now;
  var log = env.log || function () {};

  var sender = createSender(function (m, ack, nack) { Pb.sendAppMessage(m, ack, nack); }, schedule, log, cancel);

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

  // Last BLE payloads sent, to skip redundant Bluetooth transfers.
  var lastBotsSig = null;
  var lastThreadSig = null;

  // Serialized plugin actions (one in flight; urgent sends jump ahead of polls).
  var actionBusy = false;
  var activeJob = null;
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

  function clearFirstDataTimer() {
    if (firstDataTimer !== null) {
      cancel(firstDataTimer);
      firstDataTimer = null;
    }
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

  function botsSignature(nextLink, list) {
    var parts = [String(nextLink)];
    for (var i = 0; i < list.length; i++) parts.push(list[i].id + '\x1f' + list[i].name);
    return parts.join('\x1e');
  }

  function sendBots(force) {
    link = computeLink();
    var list = link === P.LINK_OK ? bots : [];
    var sig = botsSignature(link, list);
    if (!force && sig === lastBotsSig) return;
    // Avoid sending a transient LINK_LOADING frame right before agent/chats arrives.
    if (!force && link === P.LINK_LOADING && lastBotsSig === null) return;
    lastBotsSig = sig;
    var onFail = function (ok) { if (!ok && lastBotsSig === sig) lastBotsSig = null; };
    sender.drop(function (m) { return m.cmd === P.PCMD_BOTS || m.cmd === P.PCMD_BOT; });
    sender.send({ cmd: P.PCMD_BOTS, status: link, total: list.length }, onFail);
    list.forEach(function (b, i) {
      sender.send({ cmd: P.PCMD_BOT, idx: i, total: list.length,
                    id: U.truncateBytes(b.id, P.ID_BYTES - 1),
                    name: U.truncateBytes(b.name, P.NAME_BYTES - 1) }, onFail);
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
    clearFirstDataTimer();
    sendBots(false);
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
    clearFirstDataTimer();
    sendBots(false);
  }

  function onSourceError(which, err) {
    var code = err && typeof err.code === 'string' ? err.code : 'UNKNOWN';
    log(which + ' error: ' + code);
    if (which === 'chats') chatsError = code;
    else if (code === 'AUTH_REQUIRED') configured = { ready: false, text: 'Sign in in settings' };
    sendBots(false);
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
      sendBots(true);
      return;
    }
    if (pluginInstalled() === false) {
      sendBots(true);
    }
    subscribe();
    firstDataTimer = schedule(function () {
      firstDataTimer = null;
      if (!haveChats && !configured && link === P.LINK_LOADING) sendBots(true);
    }, FIRST_DATA_TIMEOUT_MS);
  }

  // ---------- plugin actions (serialized, prioritized, read-coalesced) ----------

  function jobPriority(kind) {
    if (kind === 'send' || kind === 'presend') return 0;
    if (kind === 'check' || kind === 'open') return 1;
    return 2; // 'poll'
  }

  function enqueueJob(job) {
    var prio = jobPriority(job.kind);
    var idx = actionQueue.length;
    while (idx > 0 && jobPriority(actionQueue[idx - 1].kind) > prio) idx--;
    actionQueue.splice(idx, 0, job);
    pumpActions();
  }

  function cancelQueuedReads(pred) {
    actionQueue = actionQueue.filter(function (job) {
      return job.action !== 'read_grok_bot' || !pred(job);
    });
  }

  function runSendAction(id, text, cb) {
    enqueueJob({ action: 'send_to_agent', args: { message: text, chat_id: id },
                 kind: 'send', id: id, cbs: [cb] });
  }

  function pumpActions() {
    if (actionBusy || actionQueue.length === 0) return;
    var job = actionQueue.shift();
    actionBusy = true;
    activeJob = job;
    var done = false;
    var watchdog = schedule(function () {
      watchdog = null;
      finish({ ok: false, code: 'TIMEOUT', message: 'Plugin request timed out' });
    }, ACTION_WATCHDOG_MS);

    function finish(result) {
      if (done) return;
      done = true;
      if (watchdog !== null) { cancel(watchdog); watchdog = null; }
      actionBusy = false;
      activeJob = null;
      var parsed = null;
      var outRes = result;
      if (job.action === 'read_grok_bot' && result.ok) {
        var bot = botById(job.id);
        var pRes = R.parseRead(result.text, bot ? [bot.name] : []);
        if (pRes.ok) parsed = pRes;
        else outRes = { ok: false, code: 'BAD_RESULT' };
      }
      var cbs = job.cbs;
      try {
        for (var i = 0; i < cbs.length; i++) {
          if (job.action === 'read_grok_bot') cbs[i](outRes, parsed);
          else cbs[i](outRes);
        }
      } finally {
        pumpActions();
      }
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

  function agentTexts(th) {
    return th.entries.filter(function (e) { return e.role === 'A'; })
      .map(function (e) { return e.text; });
  }

  function readOnce(id, kind, limit, cb) {
    limit = Math.max(1, Math.min(READ_LIMIT, limit || READ_LIMIT));
    if (activeJob && activeJob.action === 'read_grok_bot' && activeJob.id === id &&
        activeJob.args && activeJob.args.limit === limit) {
      activeJob.cbs.push(cb);
      return;
    }
    for (var i = 0; i < actionQueue.length; i++) {
      var qj = actionQueue[i];
      if (qj.action === 'read_grok_bot' && qj.id === id && qj.args && qj.args.limit === limit) {
        qj.cbs.push(cb);
        if (jobPriority(kind) < jobPriority(qj.kind)) {
          qj.kind = kind;
          actionQueue.splice(i, 1);
          enqueueJob(qj);
        }
        return;
      }
    }
    enqueueJob({ action: 'read_grok_bot', args: { chat_id: id, limit: limit },
                 kind: kind, id: id, cbs: [cb] });
  }

  function resultOf(parsed, replies) {
    return { ok: true, name: parsed.name, body: parsed.body || R.joinReplies(replies), replies: replies };
  }

  // Recover reply boundaries for a joined body by reading growing tails.
  // limit:1 is unambiguous; each larger limit reveals one older reply.
  // Stops immediately when the unpeeled prefix has no blank line (guaranteed
  // single reply) or when the newest replies already fill the watch's 4 KB
  // thread buffer (keeping the unpeeled prefix in snapshot for alignSnapshot).
  function reconstructTail(id, kind, targetBody, name, onProgress, cb, attempt, alive, fullWindow, onRestart) {
    attempt = attempt || 0;
    var replies = [];
    var suffix = '';
    var suffixBytes = 0;
    var limit = 1;

    function fail(res) { cb(res, null); }
    function live() { return !alive || alive(); }

    function addOlder(text) {
      var clean = R.cleanReply(text);
      if (!clean) return;
      replies.unshift(clean);
      // Encoded record size: 1 role byte + UTF-8 text + 1 RS separator if not alone.
      suffixBytes += 1 + U.byteLength(clean) + (replies.length > 1 ? 1 : 0);
    }

    function finishOk() {
      cb({ ok: true }, { ok: true, name: name, body: targetBody, replies: replies });
    }

    function restart() {
      if (attempt >= 2) {
        // Keep the joined text in one bubble rather than splitting paragraphs.
        replies = targetBody ? [R.cleanReply(targetBody)] : [];
        finishOk();
        return;
      }
      if (onRestart) {
        onRestart(attempt + 1);
        return;
      }
      if (fullWindow) {
        readOnce(id, kind, READ_LIMIT, function (res, parsed) {
          if (!live()) return;
          if (!parsed) { fail(res); return; }
          reconstructTail(id, kind, parsed.body || '', parsed.name, onProgress, cb, attempt + 1, alive, true);
        });
        return;
      }
      reconstructTail(id, kind, targetBody, name, onProgress, cb, attempt + 1, alive, false);
    }

    function step() {
      readOnce(id, kind, limit, function (res, parsed) {
        if (!live()) return;
        if (!parsed) { fail(res); return; }
        var body = parsed.body || '';
        if (!body) { replies = []; finishOk(); return; }

        if (limit === 1) {
          if (targetBody === body) {
            addOlder(body);
            if (onProgress) onProgress(replies.slice());
            finishOk();
            return;
          }
          if (R.peelSuffix(targetBody, body) === null) { restart(); return; }
          addOlder(body);
          suffix = body;
          // Push the newest reply immediately for fast first paint; subsequent
          // peeled replies arrive in one final transfer to avoid BLE churn.
          if (onProgress && live()) onProgress(replies.slice());
        } else {
          if (body === suffix) { finishOk(); return; }
          var older = R.peelSuffix(body, suffix);
          if (older === null || !older) { restart(); return; }
          addOlder(older);
          suffix = R.joinReplies(replies);
        }

        if (suffix === targetBody) { finishOk(); return; }

        var rem = R.peelSuffix(targetBody, suffix);
        if (rem === null) { restart(); return; }
        if (!rem) { finishOk(); return; }
        // If the remaining older prefix has no blank lines, it is guaranteed to
        // be a single reply — no further network call needed.
        if (rem.indexOf(R.JOIN) === -1) {
          addOlder(rem);
          finishOk();
          return;
        }
        // If the newest replies already fill the watch's thread buffer, skip
        // extra network calls for older history the watch cannot display, while
        // keeping the prefix in snapshot so future polls still align cleanly.
        if (fullWindow && suffixBytes >= P.THREAD_BYTES - 1) {
          addOlder(rem);
          finishOk();
          return;
        }
        if (limit >= READ_LIMIT - 1) {
          addOlder(rem);
          finishOk();
          return;
        }
        limit++;
        step();
      });
    }

    if (!targetBody) {
      replies = [];
      finishOk();
      return;
    }
    step();
  }

  function finishAdded(id, kind, parsed, kept, addedBody, cb, attempt) {
    attempt = attempt || 0;
    addedBody = R.cleanReply(addedBody);
    if (!addedBody) {
      cb({ ok: true }, resultOf(parsed, kept));
      return;
    }
    // After a watch send, every newly arrived chunk belongs to the new reply.
    // One plugin read, no extra round trip on the poll hot path.
    if (kind === 'poll' || addedBody.indexOf(R.JOIN) === -1) {
      cb({ ok: true }, resultOf(parsed, kept.concat([addedBody])));
      return;
    }
    var isAlive = function () { return kind === 'poll' ? true : activeId === id; };
    var onRestart = function (nextAttempt) {
      readOnce(id, kind, READ_LIMIT, function (res2, parsed2) {
        if (!isAlive()) return;
        if (!parsed2) { cb(res2, null); return; }
        var th = threadFor(id);
        if (th.snapshot && th.baselineKnown) {
          var aligned2 = R.alignSnapshot(th.snapshot, parsed2.body || '');
          if (aligned2.aligned) {
            finishAdded(id, kind, parsed2, aligned2.kept, aligned2.addedBody, cb, nextAttempt);
            return;
          }
        }
        reconstructTail(id, kind, parsed2.body || '', parsed2.name, null, cb, nextAttempt, isAlive, true);
      });
    };
    reconstructTail(id, kind, addedBody, parsed.name, null, function (res, tail) {
      if (!tail) { cb(res, null); return; }
      cb(res, resultOf(parsed, kept.concat(tail.replies)));
    }, attempt, isAlive, false, onRestart);
  }

  function applyOpenReplies(th, replies) {
    var shown = agentTexts(th);
    var hasOther = th.entries.some(function (e) { return e.role !== 'A'; });
    var progressive = !hasOther && (shown.length === 0 || (
      shown.length <= replies.length &&
      shown.every(function (t, i) { return t === replies[replies.length - shown.length + i]; })
    ));
    if (progressive) T.setAgentReplies(th, replies);
    else T.syncAgentReplies(th, replies);
  }

  function fetchReplies(id, kind, cb, onProgress) {
    var th = threadFor(id);
    function live() {
      if (kind === 'poll') return true;
      if (kind === 'presend') return true;
      return activeId === id;
    }
    readOnce(id, kind, READ_LIMIT, function (res, parsed) {
      if (!live()) return;
      if (!parsed) { cb(res, null); return; }
      if (!parsed.body) {
        cb(res, resultOf(parsed, []));
        return;
      }
      if (th.snapshot && th.baselineKnown) {
        var aligned = R.alignSnapshot(th.snapshot, parsed.body);
        if (aligned.aligned) {
          finishAdded(id, kind, parsed, aligned.kept, aligned.addedBody, cb, 0);
          return;
        }
      }
      if (parsed.replies) {
        if (onProgress) onProgress(parsed.replies);
        cb(res, resultOf(parsed, parsed.replies));
        return;
      }
      // Pre-send only needs an exact baseline to diff against after sending;
      // [parsed.body] aligns cleanly with alignSnapshot without up to 7 extra reads.
      if (kind === 'presend') {
        cb(res, resultOf(parsed, [parsed.body]));
        return;
      }
      reconstructTail(id, kind, parsed.body, parsed.name, onProgress, cb, 0, live, true);
    });
  }

  // ---------- watch updates ----------

  function sendThread(id, force) {
    if (id !== activeId) return false;
    var th = threadFor(id);
    var idx = indexOfId(id);
    var body = T.encode(th.entries, P.THREAD_BYTES - 1);
    var sig = id + '\x00' + th.state + '\x00' + body;
    if (!force && sig === lastThreadSig) return false;
    lastThreadSig = sig;
    var chunks = body.length ? U.chunkBytes(body, P.CHUNK_BYTES) : [];
    var mySeq = ++seq;
    var wid = U.truncateBytes(id, P.ID_BYTES - 1);
    var onFail = function (ok) {
      if (!ok) {
        // Drop orphaned chunks of the failed transfer and force resend next time.
        sender.drop(function (m) { return m.cmd === P.PCMD_CHUNK && m.seq === mySeq; });
        if (lastThreadSig === sig) lastThreadSig = null;
      }
    };
    sender.drop(function (m) {
      return (m.cmd === P.PCMD_THREAD || m.cmd === P.PCMD_CHUNK) && m.seq !== mySeq;
    });
    sender.send({ cmd: P.PCMD_THREAD, seq: mySeq, idx: idx, id: wid, parts: chunks.length, status: th.state }, onFail);
    chunks.forEach(function (c, i) {
      sender.send({ cmd: P.PCMD_CHUNK, seq: mySeq, part: i, text: c }, onFail);
    });
    return true;
  }

  function sendState(id, note) {
    if (id !== activeId) return;
    var th = threadFor(id);
    var wid = U.truncateBytes(id, P.ID_BYTES - 1);
    var m = { cmd: P.PCMD_STATE, idx: indexOfId(id), id: wid, status: th.state };
    if (note) m.text = U.truncateBytes(note, 80);
    sender.drop(function (q) { return q.cmd === P.PCMD_STATE && q.id === wid; });
    sender.send(m);
  }

  function setState(id, state, note) {
    var th = threadFor(id);
    th.state = state;
    th.note = note || '';
    if (id === activeId) lastThreadSig = null;
    sendState(id, note);
  }

  // ---------- polling ----------

  function stopPolling() {
    generation++;
    if (poll && poll.timer) cancel(poll.timer);
    poll = null;
  }

  function startPolling(id, startedAt) {
    stopPolling();
    poll = { id: id, gen: generation, startedAt: startedAt || now(), step: 0, timer: null, gotReply: false, lastNewAt: 0 };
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
    fetchReplies(p.id, 'poll', function (res, parsed) {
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
          sendThread(p.id, false);
          fresh = [];
        } else {
          fresh = R.newReplies(th.snapshot || [], parsed.replies);
        }
        if (fresh.length > 0) {
          fresh.forEach(function (r) { T.push(th, 'A', r); });
          th.snapshot = parsed.replies;
          th.snapshotOk = true;
          th.pending = null;
          th.sentAt = 0;
          p.gotReply = true;
          p.lastNewAt = t;
          th.state = P.CHAT_ONLINE;
          sendThread(p.id, false);
        } else if (p.gotReply && t - p.lastNewAt >= QUIET_MS) {
          stopPolling();
          return;
        }
      } else {
        if (res.code === 'AUTH_REQUIRED') {
          stopPolling();
          configured = { ready: false, text: 'Sign in in settings' };
          sendBots(false);
          return;
        }
        if (res.code === 'INVALID_ARGS') {
          stopPolling();
          setState(p.id, P.CHAT_ERROR, res.message || 'Bot unavailable');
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
    if (activeId !== id) {
      stopPolling();
      cancelQueuedReads(function (j) { return (j.kind === 'poll' || j.kind === 'open') && j.id !== id; });
    }
    activeId = id;
    lastThreadSig = null;
    var th = threadFor(id);
    if (th.entries.length > 0 || th.state !== P.CHAT_ONLINE) {
      sendThread(id, true);
    }
    fetchReplies(id, 'open', function (res, parsed) {
      if (activeId !== id) return;
      if (parsed) {
        var fresh = (th.pending && th.snapshot) ? R.newReplies(th.snapshot, parsed.replies) : [];
        applyOpenReplies(th, parsed.replies);
        if (!th.pending || fresh.length > 0) {
          th.snapshot = parsed.replies;
          th.snapshotOk = true;
          th.baselineKnown = true;
          if (fresh.length > 0) {
            th.pending = null;
            th.sentAt = 0;
            if (th.state === P.CHAT_THINKING || th.state === P.CHAT_NO_REPLY ||
                th.state === P.CHAT_UNCERTAIN || th.state === P.CHAT_ERROR) {
              th.state = P.CHAT_ONLINE;
            }
          } else if (th.state === P.CHAT_ERROR) {
            th.state = P.CHAT_ONLINE;
          }
        } else if (!th.baselineKnown && !th.snapshot) {
          th.snapshot = parsed.replies;
          th.baselineKnown = true;
        }
        // If user returned to a chat still waiting for a reply, resume polling
        // or mark NO_REPLY if the budget already elapsed while away.
        if (th.pending && th.state === P.CHAT_THINKING && activeId === id && !poll) {
          if (th.sentAt && now() - th.sentAt >= POLL_BUDGET_MS) {
            th.state = P.CHAT_NO_REPLY;
          } else {
            startPolling(id, th.sentAt || now());
          }
        }
        sendThread(id, false);
      } else if (res.code === 'AUTH_REQUIRED') {
        configured = { ready: false, text: 'Sign in in settings' };
        sendBots(false);
      } else if (th.entries.length === 0 && th.state !== P.CHAT_SENDING && th.state !== P.CHAT_THINKING) {
        setState(id, P.CHAT_ERROR, 'Could not load replies');
      }
    }, function (replies) {
      if (activeId !== id) return;
      if (th.entries.some(function (e) { return e.role !== 'A'; })) return;
      T.setAgentReplies(th, replies);
      sendThread(id, false);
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
    if (activeId !== id) {
      stopPolling();
      cancelQueuedReads(function (j) { return j.kind === 'poll'; });
      activeId = id;
      lastThreadSig = null;
    }
    stopPolling();
    cancelQueuedReads(function (j) { return j.kind === 'poll'; });

    function doSend(snapshot, snapshotOk) {
      th.snapshot = snapshot;
      th.snapshotOk = snapshotOk;
      th.baselineKnown = snapshot !== null;
      th.state = P.CHAT_SENDING;
      runSendAction(id, text, function (res) {
        if (res.ok) {
          T.push(th, 'U', text);
          th.pending = text;
          th.sentAt = now();
          th.state = P.CHAT_THINKING;
          sendThread(id, false);
          if (activeId === id) startPolling(id, th.sentAt);
          return;
        }
        var kind = classifySendFailure(res);
        log('send failed: ' + res.code + ' -> ' + kind);
        if (kind === 'auth') {
          configured = { ready: false, text: 'Sign in in settings' };
          sendBots(false);
          th.state = P.CHAT_ERROR;
          sendThread(id, false);
          return;
        }
        if (kind === 'not_sent') {
          T.push(th, 'N', 'Not sent: ' + text);
          th.state = P.CHAT_ERROR;
          sendThread(id, false);
          sendState(id, res.message || 'Message was not sent');
          return;
        }
        // Uncertain: never resend automatically.
        T.push(th, 'U', text);
        th.pending = text;
        th.sentAt = now();
        th.state = P.CHAT_UNCERTAIN;
        sendThread(id, false);
      });
    }

    if (th.snapshotOk && th.snapshot) {
      doSend(th.snapshot, true);
    } else {
      th.state = P.CHAT_SENDING;
      sendState(id);
      fetchReplies(id, 'presend', function (res, parsed) {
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
    if (activeId !== id) {
      stopPolling();
      activeId = id;
      lastThreadSig = null;
    }
    var th = threadFor(id);
    fetchReplies(id, 'check', function (res, parsed) {
      if (activeId !== id) return;
      if (!parsed) {
        if (res.code === 'AUTH_REQUIRED') {
          configured = { ready: false, text: 'Sign in in settings' };
          sendBots(false);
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
      if (fresh.length > 0) {
        th.pending = null;
        th.sentAt = 0;
        if (poll && poll.id === id) stopPolling();
      }
      var sent = sendThread(id, false);
      if (th.state === P.CHAT_UNCERTAIN) sendState(id, 'No new reply yet');
      else if (!sent) sendState(id);
    });
  }

  function onLeave() {
    var prev = activeId;
    stopPolling();
    activeId = null;
    lastThreadSig = null;
    cancelQueuedReads(function (j) { return j.kind === 'poll' || (j.kind === 'open' && j.id === prev); });
  }

  function onHello() {
    start();
    sendBots(true);
    if (activeId) sendThread(activeId, true);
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
  createApp: createApp, classifySendFailure: classifySendFailure,
  POLL_DELAYS_MS: POLL_DELAYS_MS, POLL_BUDGET_MS: POLL_BUDGET_MS, QUIET_MS: QUIET_MS,
  ACTION_TIMEOUT_MS: ACTION_TIMEOUT_MS, ACTION_WATCHDOG_MS: ACTION_WATCHDOG_MS
};
