// Outbound AppMessage queue: one message in flight, retried on nack.
// A failed message is retried up to MAX_TRIES, then dropped so the queue
// never stalls. Callers that need delivery confirmation pass onDone.
'use strict';

var MAX_TRIES = 3;
var RETRY_MS = [300, 700];

function createSender(sendFn, schedule, log) {
  var q = [];
  var busy = false;

  function pump() {
    if (busy || q.length === 0) return;
    var item = q[0];
    busy = true;
    item.tries++;
    var settled = false;
    function finish(ok) {
      if (settled) return;
      settled = true;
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

module.exports = { createSender: createSender };
