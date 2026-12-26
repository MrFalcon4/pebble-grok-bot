'use strict';
var test = require('node:test');
var assert = require('node:assert');
var R = require('../../src/pkjs/replies');

test('parses "<bot>: <reply>" and keeps a joined body', function () {
  var p = R.parseRead('Atlas: Morning.\n\nDone, moved it.', ['Atlas']);
  assert.strictEqual(p.ok, true);
  assert.strictEqual(p.name, 'Atlas');
  assert.strictEqual(p.body, 'Morning.\n\nDone, moved it.');
  assert.strictEqual(p.replies, null);
});

test('parses "<bot> has no replies yet."', function () {
  var p = R.parseRead('Atlas has no replies yet.');
  assert.strictEqual(p.ok, true);
  assert.strictEqual(p.name, 'Atlas');
  assert.strictEqual(p.body, '');
  assert.deepStrictEqual(p.replies, []);
});

test('treats a body with no blank line as one unambiguous reply', function () {
  var p = R.parseRead('Atlas: Line one\nstill same reply', ['Atlas']);
  assert.deepStrictEqual(p.replies, ['Line one\nstill same reply']);
});

test('does not split a multi-paragraph body on blank lines', function () {
  var p = R.parseRead('Atlas: Line one\nstill same reply\n\nSecond paragraph\n\n\nThird', ['Atlas']);
  assert.strictEqual(p.body, 'Line one\nstill same reply\n\nSecond paragraph\n\n\nThird');
  assert.strictEqual(p.replies, null);
});

test('keeps bullet lists, numbered lists, and headings inside the body', function () {
  var bullets = 'Shopping list:\n\n- milk\n- eggs\n\nThat is all.';
  var numbered = 'Steps:\n\n1. Open the app\n2. Dictate\n\nDone.';
  var heading = '## Summary\n\nThe meeting moved to Thursday.';
  assert.strictEqual(R.parseRead('Atlas: ' + bullets, ['Atlas']).body, bullets);
  assert.strictEqual(R.parseRead('Atlas: ' + numbered, ['Atlas']).body, numbered);
  assert.strictEqual(R.parseRead('Atlas: ' + heading, ['Atlas']).body, heading);
});

test('normalizes CRLF and strips control characters including the record separator', function () {
  var p = R.parseRead('Atlas: a\r\nb\x1ec\x00d', ['Atlas']);
  assert.strictEqual(p.body, 'a\nbcd');
  assert.deepStrictEqual(p.replies, ['a\nbcd']);
});

test('prefers the longest known name and handles unknown prefixes', function () {
  var p = R.parseRead('Work Bot: hi', ['Work', 'Work Bot']);
  assert.strictEqual(p.name, 'Work Bot');
  assert.strictEqual(p.body, 'hi');
  var q = R.parseRead('Nickname: hello', []);
  assert.strictEqual(q.name, 'Nickname');
  assert.strictEqual(q.body, 'hello');
  var r = R.parseRead('no prefix here');
  assert.strictEqual(r.body, 'no prefix here');
});

test('rejects non-string and empty results', function () {
  assert.strictEqual(R.parseRead(undefined).ok, false);
  assert.strictEqual(R.parseRead('   ').ok, false);
  assert.strictEqual(R.parseRead(42).ok, false);
});

test('peelSuffix recovers an older prefix when the last reply is known', function () {
  assert.strictEqual(R.peelSuffix('Hello.\n\nHow are you?', 'How are you?'), 'Hello.');
  assert.strictEqual(R.peelSuffix('Only one', 'Only one'), '');
  assert.strictEqual(R.peelSuffix('Para1\n\nPara2', 'Para1\n\nPara2'), '');
  assert.strictEqual(R.peelSuffix('A\n\nB\n\nC', 'B\n\nC'), 'A');
  assert.strictEqual(R.peelSuffix('A\n\nB', 'C'), null);
});

test('alignSnapshot appends, slides, and keeps multi-paragraph replies intact', function () {
  var prev = ['Hello.\n\nHow are you?', 'Fine.'];
  var same = R.alignSnapshot(prev, 'Hello.\n\nHow are you?\n\nFine.');
  assert.strictEqual(same.aligned, true);
  assert.strictEqual(same.addedBody, '');
  assert.deepStrictEqual(same.kept, prev);

  var added = R.alignSnapshot(prev, 'Hello.\n\nHow are you?\n\nFine.\n\nNew reply\n\nwith paragraphs');
  assert.strictEqual(added.aligned, true);
  assert.deepStrictEqual(added.kept, prev);
  assert.strictEqual(added.addedBody, 'New reply\n\nwith paragraphs');

  var slid = R.alignSnapshot(prev, 'Fine.\n\nNewest');
  assert.strictEqual(slid.aligned, true);
  assert.deepStrictEqual(slid.kept, ['Fine.']);
  assert.strictEqual(slid.addedBody, 'Newest');

  var miss = R.alignSnapshot(prev, 'Completely different');
  assert.strictEqual(miss.aligned, false);
});

test('newReplies: unchanged, appended, sliding window, no overlap', function () {
  assert.deepStrictEqual(R.newReplies(['a', 'b'], ['a', 'b']), []);
  assert.deepStrictEqual(R.newReplies(['a'], ['a', 'b']), ['b']);
  assert.deepStrictEqual(R.newReplies(['a', 'b', 'c'], ['b', 'c', 'd', 'e']), ['d', 'e']);
  assert.deepStrictEqual(R.newReplies(['a', 'b'], ['x', 'y']), ['x', 'y']);
  assert.deepStrictEqual(R.newReplies([], ['a']), ['a']);
  assert.deepStrictEqual(R.newReplies(null, ['a']), ['a']);
  assert.deepStrictEqual(R.newReplies(['a', 'b'], ['b']), []);
  assert.deepStrictEqual(R.newReplies(['ok'], ['ok', 'ok']), ['ok']);
  assert.deepStrictEqual(R.newReplies(['Para1\n\nPara2'], ['Para1\n\nPara2', 'Next']), ['Next']);
});
