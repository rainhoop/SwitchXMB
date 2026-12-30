// The sounds of launcher/flight.hpp, made from nothing: soft ticks as the parts
// of the menu set off and one quiet chord, in the manner and at the level of
// the other sounds in romfs/sounds.
//
//   node switch/tools/way_sounds.js DIR      writes DIR/NAME_go.wav, NAME_home.wav
//   ffmpeg -i NAME.wav -c:a libvorbis -q:a 4 romfs/sounds/NAME.ogg
const fs = require('fs');
const R = 48000, TAU = Math.PI * 2;
const D = 293.66, A = 440;
const blank = (sec) => [new Float32Array(R * sec), new Float32Array(R * sec)];

function put(b, i, v, pan) {
  if (i >= b[0].length) return;
  b[0][i] += v * Math.min(1, 1 - pan);
  b[1][i] += v * Math.min(1, 1 + pan);
}
// The cursor of the menu: a tiny knock, gone in 30 ms.
function tick(b, at, pan = 0, pitch = 1, vol = 0.055) {
  const from = Math.round(at * R);
  for (let i = 0; i < R * 0.05; i++) {
    const t = i / R, start = Math.min(1, t / 0.0008);
    const v = Math.sin(TAU * 2900 * pitch * t) * Math.exp(-t * 210) + 0.7 * Math.sin(TAU * 1450 * pitch * t) * Math.exp(-t * 130);
    put(b, from + i, v * start * vol, pan);
  }
}
// A clean tone that swells for `rise` seconds and fades with `fall`.
function tone(b, at, f, vol, rise, fall, pan = 0) {
  const from = Math.round(at * R), n = b[0].length - from;
  for (let i = 0; i < n; i++) {
    const t = i / R, x = Math.min(1, t / rise);
    const v = Math.sin(TAU * f * t) + 0.16 * Math.sin(TAU * 2 * f * t) * Math.exp(-t * 2) + 0.04 * Math.sin(TAU * 3 * f * t) * Math.exp(-t * 4);
    put(b, from + i, v * vol * x * x * (3 - 2 * x) * (t > rise ? Math.exp(-(t - rise) * fall) : 1), pan);
  }
}
const chord = (b, at, rise, fall, vol = 1) =>
  [[A / 4, 0.007, 0], [D, 0.013, -0.35], [A, 0.012, 0.35], [2 * D, 0.006, -0.5], [2 * A, 0.003, 0.5]].forEach(([f, v, pan]) =>
    tone(b, at, f, v * vol, rise, fall, pan));
const bell = (b, at, f, vol = 0.02, pan = 0) => tone(b, at, f, vol, 0.006, 5.5, pan);
function finish(b) {
  // A small room, then silence at the very end.
  for (const [q, d] of b.entries()) {
    for (const [len, k] of [[1433 + q * 31, 0.22], [2207 + q * 37, 0.16], [3331 + q * 41, 0.11]]) {
      for (let i = len; i < d.length; i++) d[i] += d[i - len] * k * 0.5;
    }
    const n = Math.round(R * 0.25);
    for (let i = 0; i < n; i++) d[d.length - 1 - i] *= i / n;
  }
  return b;
}
const range = (n) => [...Array(n).keys()];

const SOUNDS = {
  trophy() { const b = blank(1.7); chord(b, 0, 0.1, 3, 0.6); [2 * D, 2 * A, 4 * D].forEach((f, i) => bell(b, 0.02 + i * 0.11, f, 0.026 - i * 0.004, (i - 1) * 0.3)); return b; },
  past_go() { const b = blank(1.9); chord(b, 0, 0.8, 3); range(6).forEach((i) => tick(b, 0.12 + i * 0.075, [-0.7, 0.7, -0.4, 0.5, -0.2, 0][i], 1 - i * 0.03, 0.035 + i * 0.005)); return b; },
  past_home() { const b = blank(1.5); chord(b, 0, 0.25, 2.6); range(6).forEach((i) => tick(b, 0.3 + i * 0.075, [0, -0.2, 0.5, -0.4, 0.7, -0.7][i], 0.88 + i * 0.03, 0.055 - i * 0.004)); return b; },
  line_go() { const b = blank(2.1); range(11).forEach((i) => tick(b, 0.36 + i * 0.03, (i - 5) / 6, 1 + (i % 2) * 0.06, 0.03)); chord(b, 0.35, 0.5, 2.4); bell(b, 0.82, 2 * D, 0.018); return b; },
  line_home() { const b = blank(1.6); chord(b, 0, 0.12, 2.6, 0.9); range(11).forEach((i) => tick(b, 0.3 + i * 0.042, (5 - i) / 6, 1.06 - (i % 2) * 0.06, 0.03)); return b; },
  tunnel_go() { const b = blank(2); range(4).forEach((k) => tone(b, 0.12 * k, [D, A, 2 * D, 2 * A][k], [0.013, 0.012, 0.007, 0.004][k], 0.75, 3, Math.sin(k * 1.57) * 0.7)); tone(b, 0, A / 4, 0.008, 0.8, 3); range(8).forEach((i) => tick(b, 0.1 + i * 0.065, Math.sin(i * 0.9) * 0.9, 1, 0.034)); return b; },
  tunnel_home() { const b = blank(1.6); range(4).forEach((k) => tone(b, 0.08 * (3 - k), [D, A, 2 * D, 2 * A][k], [0.013, 0.012, 0.007, 0.004][k], 0.2, 2.8, Math.sin(k * 1.57) * 0.7)); range(8).forEach((i) => tick(b, 0.2 + i * 0.07, Math.sin(5.4 - i * 0.9) * 0.9, 1, 0.034)); return b; },
  cascade_go() { const b = blank(1.8); range(9).forEach((i) => { tick(b, 0.06 + i * 0.045, -0.7 + i * 0.17, 1.15 - i * 0.05, 0.03); bell(b, 0.06 + i * 0.045, [1760, 1479.98, 1174.66, 987.77, 880, 739.99, 587.33, 493.88, 440][i], 0.009, -0.7 + i * 0.17); }); chord(b, 0.2, 0.45, 3.2, 0.8); return b; },
  cascade_home() { const b = blank(1.5); range(9).forEach((i) => { tick(b, 0.12 + i * 0.045, -0.7 + i * 0.17, 0.75 + i * 0.05, 0.03); bell(b, 0.12 + i * 0.045, [440, 493.88, 587.33, 739.99, 880, 987.77, 1174.66, 1479.98, 1760][i], 0.009, -0.7 + i * 0.17); }); chord(b, 0, 0.3, 3, 0.8); return b; },
  trains_go() { const b = blank(2); range(5).forEach((i) => tick(b, 0.06 + i * 0.05, -0.8, 1.05, 0.034)); range(4).forEach((i) => tick(b, 0.2 + i * 0.058, 0.8, 0.92, 0.034)); chord(b, 0.3, 0.55, 2.8); bell(b, 0.86, 2 * A, 0.014); return b; },
  trains_home() { const b = blank(1.6); bell(b, 0.02, 2 * A, 0.012); chord(b, 0, 0.2, 2.8, 0.9); range(5).forEach((i) => tick(b, 0.42 + i * 0.05, -0.8, 1.05, 0.034)); range(4).forEach((i) => tick(b, 0.55 + i * 0.058, 0.8, 0.92, 0.034)); return b; },
};

for (const [name, make] of Object.entries(SOUNDS)) {
  const b = finish(make()), n = b[0].length, out = Buffer.alloc(44 + n * 4);
  out.write('RIFF', 0); out.writeUInt32LE(36 + n * 4, 4); out.write('WAVEfmt ', 8); out.writeUInt32LE(16, 16);
  out.writeUInt16LE(1, 20); out.writeUInt16LE(2, 22); out.writeUInt32LE(R, 24); out.writeUInt32LE(R * 4, 28);
  out.writeUInt16LE(4, 32); out.writeUInt16LE(16, 34); out.write('data', 36); out.writeUInt32LE(n * 4, 40);
  let peak = 0, sum = 0;
  for (let i = 0; i < n; i++) for (const q of [0, 1]) {
    const v = b[q][i];
    peak = Math.max(peak, Math.abs(v)); sum += v * v;
    out.writeInt16LE(Math.round(Math.max(-1, Math.min(1, v)) * 32767), 44 + i * 4 + q * 2);
  }
  fs.writeFileSync(`${process.argv[2]}/${name}.wav`, out);
  console.log(name.padEnd(13), 'peak', peak.toFixed(3), 'rms', Math.sqrt(sum / n / 2).toFixed(4));
}
