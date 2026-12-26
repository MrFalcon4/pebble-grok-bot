// EMULATOR DEMO ONLY. Bundled only by `GROKBOT_DEMO=1 pebble build`.
// Stands in for the Pebble plugin host, which the emulator does not have.
// Fake bots and replies, no network, no account. Shapes follow the Grok Bot
// plugin's documented sources and action results.
'use strict';

var UUID = '80ee6780-856f-411f-954b-4553ba7f2af8';

var BOTS = [
  { id: 'demo-atlas', name: 'Atlas', replies: [
    'Morning. Your calendar has three meetings today, the first at 10:00.',
    'Done. I moved the design review to Thursday at 15:00 and told the team.'
  ] },
  { id: 'demo-research', name: 'Research', replies: [
    'The Pebble Time 2 has a 200 x 228 color e-paper display and a microphone.\n\nIt also has four buttons, a touchscreen, and about two weeks of battery life in typical use.'
  ] },
  { id: 'demo-slow', name: 'Planner', replies: [] },
  { id: 'demo-relay', name: 'Relay', replies: [
    'Relay is standing by.'
  ] },
  { id: 'demo-writing', name: 'Writing', replies: [] }
];

function install(P, scene) {
  var signedOut = scene === 'signedout';
  var origSub = P.subscribeToSource;
  var origInvoke = P.invokeAction;
  var pending = {};   // bot id -> { at, text }
  var sends = {};

  function later(fn, ms) { setTimeout(fn, ms); }

  P.subscribeToSource = function (req) {
    if (!req || req.category !== 'agent') {
      if (origSub) return origSub.call(P, req);
      return { unsubscribe: function () {} };
    }
    later(function () {
      if (req.item === 'configured') {
        req.onData({ pluginUuid: UUID, instances: [{ instanceId: 'grok-bot', properties: {
          name: { shortText: { text: signedOut ? '' : 'Atlas' } },
          configured: { boolean: { value: !signedOut },
                        shortText: { text: signedOut ? 'Sign in in settings' : 'Connected' } }
        } }] });
      } else if (req.item === 'chats') {
        if (signedOut) { req.onError({ code: 'AUTH_REQUIRED', message: 'Sign in to Grok Bot in plugin settings.' }); return; }
        req.onData({ pluginUuid: UUID, instances: BOTS.map(function (b) {
          return { instanceId: b.id, properties: { name: { shortText: { text: b.name } } } };
        }) });
      }
    }, 300);
    return { unsubscribe: function () {} };
  };

  function findBot(id) {
    for (var i = 0; i < BOTS.length; i++) if (BOTS[i].id === id) return BOTS[i];
    return null;
  }

  function deliverPending(bot) {
    var p = pending[bot.id];
    if (p && Date.now() >= p.at) {
      bot.replies.push(p.text);
      delete pending[bot.id];
    }
  }

  P.invokeAction = function (req) {
    if (!req || req.plugin !== UUID) {
      if (origInvoke) return origInvoke.call(P, req);
      return Promise.reject({ code: 'NOT_FOUND' });
    }
    return new Promise(function (resolve, reject) {
      later(function () {
        if (signedOut) { reject({ ok: false, code: 'AUTH_REQUIRED', message: 'Sign in to Grok Bot in plugin settings.' }); return; }
        var args = req.args || {};
        var bot = findBot(args.chat_id);
        if (!bot) { reject({ ok: false, code: 'INVALID_ARGS', message: 'Name a Grok Bot.' }); return; }
        if (req.action === 'send_to_agent') {
          if (typeof args.message !== 'string' || !args.message.trim()) {
            reject({ ok: false, code: 'INVALID_ARGS', message: 'Provide a message.' }); return;
          }
          sends[bot.id] = (sends[bot.id] || 0) + 1;
          if (bot.id === 'demo-relay') {
            reject({ ok: false, code: 'PLUGIN_UNAVAILABLE',
                     message: 'Grok Bot delivery is uncertain. Check Grok Bot before sending again.' });
            return;
          }
          var delay = bot.id === 'demo-slow' ? 600000 : 9000;
          pending[bot.id] = { at: Date.now() + delay,
            text: bot.id === 'demo-slow' ? 'Planned.' :
              'Got it: "' + args.message + '". I will take care of it and report back here.' };
          resolve({ ok: true, text: 'Message sent to ' + bot.name + '. Read Grok Bot\'s replies later for its answer.' });
          return;
        }
        if (req.action === 'read_grok_bot') {
          deliverPending(bot);
          var limit = Math.max(1, Math.min(20, args.limit || 3));
          var list = bot.replies.slice(-limit);
          resolve({ ok: true, text: list.length ? bot.name + ': ' + list.join('\n\n') : bot.name + ' has no replies yet.' });
          return;
        }
        reject({ ok: false, code: 'INVALID_ARGS', message: 'Unknown action.' });
      }, 400);
    });
  };

  P.enumeratePlugins = function () { return [{ uuid: UUID, name: 'Grok Bot (demo)' }]; };
}

module.exports = { install: install };
