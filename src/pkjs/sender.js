// Outbound AppMessage queue: one message in flight, retried on nack or timeout.
// A failed message is retried up to MAX_TRIES, then dropped so the queue
// never stalls. Callers that need delivery confirmation pass onDone.
'use strict';

var MAX_TRIES = 4;
var RETRY_MS = [250, 600, 1200];
var SEND_TIMEOUT_MS = 5000;

function createSender(sendFn, schedule, log, cancel) {
  var q = [];
  var busy = false;
  var cancelFn = cancel || (schedule === setTimeout ? clearTimeout : null);

  function pump() {
    if (busy || q.length === 0) return;
    var item = q[0];
    busy = true;
    item.tries++;
    var settled = false;
    var timer = null;
    function finish(ok) {
      if (settled) return;
      settled = true;
      if (timer !== null && cancelFn) { cancelFn(timer); timer = null; }
      busy = false;
      if (ok) {
        q.shift();
        if (item.onDone) item.onDone(true);
        pump();
      } else if (item.tries < MAX_TRIES) {
        schedule(pump, RETRY_MS[Math.min(item.tries - 1, RETRY_MS.length - 1)]);
      } else {
        q.shift();
        log('dropped message after ' + item.tries + ' tries');
        if (item.onDone) item.onDone(false);
        pump();
      }
    }
    if (cancelFn) {
      timer = schedule(function () {
        timer = null;
        finish(false);
      }, SEND_TIMEOUT_MS);
    }
    try {
      sendFn(item.msg, function () { finish(true); }, function () { finish(false); });
    } catch (e) {
      finish(false);
    }
  }

  return {
    send: function (msg, onDone) { q.push({ msg: msg, tries: 0, onDone: onDone }); pump(); },
    /** Drop queued (not in-flight) messages matching pred. */
    drop: function (pred) {
      q = q.filter(function (item, i) { return (busy && i === 0) || !pred(item.msg); });
    },
    length: function () { return q.length; }
  };
}

module.exports = { createSender: createSender, SEND_TIMEOUT_MS: SEND_TIMEOUT_MS, MAX_TRIES: MAX_TRIES };
