'use strict';
var test = require('node:test');
var assert = require('node:assert');
var R = require('../../src/pkjs/replies');

test('parses "<bot>: <reply>" with several replies', function () {
  var p = R.parseRead('Atlas: Morning.\n\nDone, moved it.', ['Atlas']);
  assert.strictEqual(p.ok, true);
  assert.strictEqual(p.name, 'Atlas');
  assert.deepStrictEqual(p.replies, ['Morning.', 'Done, moved it.']);
});

test('parses "<bot> has no replies yet."', function () {
  var p = R.parseRead('Atlas has no replies yet.');
  assert.strictEqual(p.ok, true);
  assert.strictEqual(p.name, 'Atlas');
  assert.deepStrictEqual(p.replies, []);
});

test('keeps multi-paragraph replies together only when separated by a single newline', function () {
  var p = R.parseRead('Atlas: Line one\nstill same reply\n\nSecond reply\n\n\nThird', ['Atlas']);
  assert.deepStrictEqual(p.replies, ['Line one\nstill same reply', 'Second reply', 'Third']);
});

test('normalizes CRLF and strips control characters including the record separator', function () {
  var p = R.parseRead('Atlas: a\r\n\r\nb\x1ec\x00d', ['Atlas']);
  assert.deepStrictEqual(p.replies, ['a', 'bcd']);
});

test('prefers the longest known name and handles unknown prefixes', function () {
  var p = R.parseRead('Work Bot: hi', ['Work', 'Work Bot']);
  assert.strictEqual(p.name, 'Work Bot');
  assert.deepStrictEqual(p.replies, ['hi']);
  var q = R.parseRead('Nickname: hello', []);
  assert.strictEqual(q.name, 'Nickname');
  assert.deepStrictEqual(q.replies, ['hello']);
  var r = R.parseRead('no prefix here');
  assert.deepStrictEqual(r.replies, ['no prefix here']);
});

test('rejects non-string and empty results', function () {
  assert.strictEqual(R.parseRead(undefined).ok, false);
  assert.strictEqual(R.parseRead('   ').ok, false);
  assert.strictEqual(R.parseRead(42).ok, false);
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
});
