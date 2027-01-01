// The SysEx messages between the page and the Deluge. Nothing here touches the browser, so Node can test it.
// See src/deluge/hid/remote_control/remote_input.h and panel.h, and src/deluge/hid/hid_sysex.cpp for the Deluge's side.
"use strict";

const DelugeProtocol = (() => {
  const HEADER = [0xf0, 0x00, 0x21, 0x7b, 0x01];
  const OLED_BYTES = 768; // 128 columns by 6 rows of 8 pixels, the top one in bit 0

  const message = (...payload) => Uint8Array.from([...HEADER, ...payload, 0xf7]);
  const input = (...payload) => message(0x02, 0x03, ...payload);

  function unpack7to8(data) {
    const out = [];
    for (let i = 0; i < data.length; i += 8) {
      for (let j = 0; j < 7 && i + 1 + j < data.length; j++) {
        out.push(data[i + 1 + j] | ((data[i] >> j) & 1 ? 0x80 : 0));
      }
    }
    return Uint8Array.from(out);
  }

  // Runs of 2 to 5 different bytes, or of one repeated. See pack_8to7_rle() in src/deluge/util/pack.c
  function unpackRle(data) {
    const out = [];
    let s = 0;
    while (s + 1 < data.length) {
      const first = data[s++];
      if (first < 64) {
        const [size, offset] = first < 4 ? [2, 0] : first < 12 ? [3, 4] : first < 28 ? [4, 12] : [5, 28];
        if (first >= 60 || s + size > data.length) throw new Error("bad RLE data");
        for (let j = 0; j < size; j++) out.push(data[s + j] | (((first - offset) >> j) & 1 ? 0x80 : 0));
        s += size;
      } else {
        let length = (first - 64) >> 1;
        if (length === 31) length += data[s++];
        if (s >= data.length) throw new Error("bad RLE data");
        const byte = data[s++] | (first & 1 ? 0x80 : 0);
        for (let j = 0; j < length; j++) out.push(byte);
      }
    }
    return Uint8Array.from(out);
  }

  // Returns {type, ...}, or null if it isn't for us
  function parse(data) {
    if (data.length < 7 || HEADER.some((b, i) => data[i] !== b) || data[data.length - 1] !== 0xf7) return null;
    const body = data.subarray(5, data.length - 1);
    if (body[0] === 0x7f) return { type: "pong" };
    if (body[0] !== 0x02) return null;
    switch (body[1]) {
      case 0x40:
        if (body[2] === 0) return { type: "oled", start: 0, bytes: unpack7to8(body.subarray(4)) };
        if (body[2] === 1) return { type: "oled", start: 0, bytes: unpackRle(body.subarray(4)) };
        if (body[2] === 2) return { type: "oled", start: body[3] * 8, bytes: unpackRle(body.subarray(5)) };
        return null;
      case 0x41:
        return { type: "sevenSegment", digits: unpack7to8(body.subarray(4)).subarray(0, 4) };
      case 0x43:
        return { type: "hello", enabled: body[2] === 1 };
      case 0x44: // Red, green and blue, out of 127, for each pad: up one column, then the next
        return body.length < 51 ? null : { type: "colours", column: body[2] * 2, colours: body.subarray(3, 51) };
      case 0x45: {
        if (body.length < 16) return null;
        const lit = Array.from({ length: 36 }, (_, i) => ((body[2 + Math.floor(i / 7)] >> (i % 7)) & 1) === 1);
        return { type: "leds", lit, knobs: [body.subarray(8, 12), body.subarray(12, 16)] }; // Lower gold, upper gold
      }
      case 0x46: {
        const flashes = [];
        for (let i = 2; i + 1 < body.length; i += 2) {
          const colour = body[i + 1] || 7; // Red, green and blue in a bit each
          flashes.push({ x: body[i] >> 3, y: body[i] & 7, rgb: [0, 1, 2].map((bit) => ((colour >> bit) & 1) * 127) });
        }
        return { type: "flashes", flashes };
      }
      default:
        return null;
    }
  }

  return {
    OLED_BYTES,
    parse,
    unpack7to8,
    unpackRle,
    ping: () => message(0x00, 0x00),
    mirrorDisplay: (everything) => message(0x02, 0x00, everything ? 3 : 2), // Lasts two seconds
    hello: () => input(0),
    pad: (x, y, on) => input(1, x, y, on ? 1 : 0),
    button: (number, on) => input(2, number, on ? 1 : 0),
    turn: (encoder, amount) => input(3, encoder, 64 + Math.max(-64, Math.min(63, amount))),
    releaseAll: () => input(4),
    mirrorPanel: (everything) => input(5, everything ? 1 : 0), // The pads and LEDs. Lasts two seconds
  };
})();

if (typeof module !== "undefined") module.exports = DelugeProtocol;
