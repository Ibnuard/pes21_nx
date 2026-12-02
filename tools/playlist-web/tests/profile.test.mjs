import test from 'node:test';
import assert from 'node:assert/strict';
import { outputName, validateProfile, inputProblem, MAX_INPUT_BYTES } from '../src/profile.mjs';

test('names are unique, Windows-safe and within the Switch UTF-8 buffer', () => {
  assert.equal(outputName('song.mp4'), 'song - FNX.mp3');
  assert.equal(outputName('song.mp3', new Set(['song - fnx.mp3'])), 'song - FNX (2).mp3');
  const name = outputName('音'.repeat(150) + '<>&.wav');
  assert.ok(new TextEncoder().encode(name).length < 256);
  assert.ok(!/[<>:"/\\|?*]/.test(name));
  assert.ok(!name.includes('\ufffd'));
});
test('MPEG frame validation rejects mislabeled AAC, mono and truncated frames', () => {
  const frames = new Uint8Array(1152);
  frames.set([0xff, 0xfb, 0xb4, 0x00], 0);
  frames.set([0xff, 0xfb, 0xb4, 0x00], 576);
  assert.doesNotThrow(() => validateProfile(frames));
  assert.throws(() => validateProfile(new TextEncoder().encode('not MP3 audio')));
  assert.throws(() => validateProfile(frames.subarray(0, 600)));
  frames[3] = 0xc0;
  assert.throws(() => validateProfile(frames));
});
test('ID3 offsets and bounded input sizes', () => {
  const invalidID3 = new Uint8Array([73, 68, 51, 3, 0, 0, 128, 0, 0, 0]);
  assert.throws(() => validateProfile(invalidID3));
  assert.equal(inputProblem({ size: 1 }), '');
  assert.ok(inputProblem({ size: 0 }));
  assert.ok(inputProblem({ size: MAX_INPUT_BYTES + 1 }));
});
