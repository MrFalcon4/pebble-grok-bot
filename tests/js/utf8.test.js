'use strict';
var test = require('node:test');
var assert = require('node:assert');
var U = require('../../src/pkjs/utf8');

test('byteLength counts UTF-8 bytes, including surrogate pairs', function () {
  assert.strictEqual(U.byteLength('abc'), 3);
  assert.strictEqual(U.byteLength('é'), 2);
  assert.strictEqual(U.byteLength('€'), 3);
  assert.strictEqual(U.byteLength('😀'), 4);
  assert.strictEqual(U.byteLength('\ud83d'), 3);  // lone surrogate -> U+FFFD
});

test('truncateBytes never splits a character', function () {
  assert.strictEqual(U.truncateBytes('aé', 2), 'a');
  assert.strictEqual(U.truncateBytes('aé', 3), 'aé');
  assert.strictEqual(U.truncateBytes('a😀b', 4), 'a');
  assert.strictEqual(U.truncateBytes('a😀b', 5), 'a😀');
});

test('chunkBytes: <= 700 bytes per chunk, no split characters, lossless', function () {
  var s = '';
  for (var i = 0; i < 400; i++) s += 'Areply ' + i + ' € 😀 é\x1e';
  var chunks = U.chunkBytes(s, 700);
  assert.ok(chunks.length > 1);
  chunks.forEach(function (c) {
    assert.ok(U.byteLength(c) <= 700, 'chunk too big: ' + U.byteLength(c));
    assert.ok(!(/[\ud800-\udbff]$/.test(c)), 'chunk ends with high surrogate');
    assert.ok(!(/^[\udc00-\udfff]/.test(c)), 'chunk starts with low surrogate');
  });
  assert.strictEqual(chunks.join(''), s);
});

test('chunkBytes: exact boundary and empty string', function () {
  var s = 'x'.repeat(700);
  assert.deepStrictEqual(U.chunkBytes(s, 700), [s]);
  assert.deepStrictEqual(U.chunkBytes(s + 'y', 700), [s, 'y']);
  assert.deepStrictEqual(U.chunkBytes('', 700), ['']);
  // 699 ASCII + 2-byte char: the char moves to the next chunk.
  var t = 'x'.repeat(699) + 'é' + 'z';
  assert.deepStrictEqual(U.chunkBytes(t, 700), ['x'.repeat(699), 'éz']);
});
