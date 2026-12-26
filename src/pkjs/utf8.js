// UTF-8 byte lengths and UTF-8-safe splitting/truncation.
'use strict';

function cpBytes(cp) {
  if (cp < 0x80) return 1;
  if (cp < 0x800) return 2;
  if (cp < 0x10000) return 3;
  return 4;
}

/** UTF-8 byte length of a JS string. Lone surrogates count as 3 (U+FFFD). */
function byteLength(str) {
  var n = 0;
  for (var i = 0; i < str.length; i++) {
    var c = str.charCodeAt(i);
    if (c >= 0xd800 && c <= 0xdbff && i + 1 < str.length) {
      var d = str.charCodeAt(i + 1);
      if (d >= 0xdc00 && d <= 0xdfff) { n += 4; i++; continue; }
    }
    n += cpBytes(c);
  }
  return n;
}

/** Longest prefix of str whose UTF-8 form is at most maxBytes, never splitting a character. */
function truncateBytes(str, maxBytes) {
  var n = 0;
  var i = 0;
  while (i < str.length) {
    var c = str.charCodeAt(i);
    var units = 1;
    var bytes = cpBytes(c);
    if (c >= 0xd800 && c <= 0xdbff && i + 1 < str.length) {
      var d = str.charCodeAt(i + 1);
      if (d >= 0xdc00 && d <= 0xdfff) { units = 2; bytes = 4; }
    }
    if (n + bytes > maxBytes) break;
    n += bytes;
    i += units;
  }
  return str.slice(0, i);
}

/** Split str into pieces of at most maxBytes UTF-8 bytes, on character boundaries. */
function chunkBytes(str, maxBytes) {
  if (!(maxBytes >= 4)) throw new Error('maxBytes must be >= 4');
  if (str.length === 0) return [''];
  var out = [];
  var start = 0;
  var n = 0;
  var i = 0;
  while (i < str.length) {
    var c = str.charCodeAt(i);
    var units = 1;
    var bytes = cpBytes(c);
    if (c >= 0xd800 && c <= 0xdbff && i + 1 < str.length) {
      var d = str.charCodeAt(i + 1);
      if (d >= 0xdc00 && d <= 0xdfff) { units = 2; bytes = 4; }
    }
    if (n + bytes > maxBytes) {
      out.push(str.slice(start, i));
      start = i;
      n = 0;
    }
    n += bytes;
    i += units;
  }
  out.push(str.slice(start));
  return out;
}

module.exports = { byteLength: byteLength, truncateBytes: truncateBytes, chunkBytes: chunkBytes };
