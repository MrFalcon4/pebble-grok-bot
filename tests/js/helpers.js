'use strict';
// Manual clock + timer queue, and a fake Pebble with the plugin API.

function createClock() {
  var t = 1000000;
  var timers = [];
  var nextId = 1;
  function schedule(fn, ms) {
    var id = nextId++;
    timers.push({ id: id, at: t + (ms || 0), fn: fn });
    return id;
  }
  function cancel(id) { timers = timers.filter(function (x) { return x.id !== id; }); }
  function advance(ms) {
    var end = t + ms;
    for (;;) {
      timers.sort(function (a, b) { return a.at - b.at || a.id - b.id; });
      var next = timers[0];
      if (!next || next.at > end) break;
      timers.shift();
      t = next.at;
      next.fn();
    }
    t = end;
  }
  return {
    now: function () { return t; }, schedule: schedule, cancel: cancel, advance: advance,
    pending: function () { return timers.length; },
    delays: function () { return timers.map(function (x) { return x.at - t; }); }
  };
}

function createPebble(opts) {
  opts = opts || {};
  var subs = {};
  var sent = [];          // messages delivered to the "watch"
  var invocations = [];   // { req, resolve, reject }
  var P = {
    subscribeToSource: function (req) {
      subs[req.item] = req;
      return { unsubscribe: function () {} };
    },
    invokeAction: function (req) {
      return new Promise(function (resolve, reject) {
        invocations.push({ req: req, resolve: resolve, reject: reject });
      });
    },
    enumeratePlugins: function () { return opts.plugins || [{ uuid: '80ee6780-856f-411f-954b-4553ba7f2af8' }]; },
    sendAppMessage: function (msg, ack) { sent.push(msg); ack(); }
  };
  return { P: P, subs: subs, sent: sent, invocations: invocations };
}

function flush() {
  return new Promise(function (r) { setImmediate(r); });
}

module.exports = { createClock: createClock, createPebble: createPebble, flush: flush };
