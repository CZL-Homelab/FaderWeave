// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import {
  CAPACITY_FRAMES,
  MAX_BYTES_PER_FRAME,
  MAX_TRACKS,
  createStemTimeline,
} from './research/stem-timeline-model.mjs';

// In-memory sinks only (synthetic bytes). append() records a copy of the
// bytes and firstFrame and returns false on the configured 1-based call;
// seal() records the requested committed prefix and returns !failSeal.
function makeSink({ failOnCall = 0, failSeal = false, onSeal = null } = {}) {
  const sink = {
    appends: [],
    seals: [],
    calls: 0,
    append(bytes, firstFrame) {
      sink.calls += 1;
      sink.appends.push({ bytes: Uint8Array.from(bytes), firstFrame });
      return failOnCall === 0 || sink.calls !== failOnCall;
    },
    seal(committed) {
      sink.seals.push(committed);
      if (onSeal) onSeal(committed);
      return !failSeal;
    },
  };
  return sink;
}

const payload = (count, bytesPerFrame, fill) =>
  new Uint8Array(count * bytesPerFrame).fill(fill);
const batch = (count, bytesPerFrame, fills) =>
  fills.map((fill) => payload(count, bytesPerFrame, fill));
const allZero = (bytes) => bytes.every((byte) => byte === 0);

function started(bytesPerFrame, sinks, ids) {
  const timeline = createStemTimeline(bytesPerFrame);
  ids.forEach((id, i) => assert.equal(timeline.addTrack(id, sinks[i]), true, `add ${id}`));
  assert.equal(timeline.begin(), true);
  return timeline;
}

test('registration rejects duplicates, a fourth track, null sinks and bad bytesPerFrame', () => {
  assert.equal(MAX_TRACKS, 3);
  assert.equal(CAPACITY_FRAMES, 65536);
  assert.equal(MAX_BYTES_PER_FRAME, 8);

  const a = makeSink(), b = makeSink(), c = makeSink(), d = makeSink();
  const timeline = createStemTimeline(2);
  assert.equal(timeline.addTrack('a', a), true);
  assert.equal(timeline.addTrack('a', b), false);
  assert.equal(timeline.status().reason, 'duplicate_track');
  assert.equal(timeline.addTrack('b', a), false);
  assert.equal(timeline.status().reason, 'duplicate_sink');
  assert.equal(timeline.addTrack('', c), false);
  assert.equal(timeline.addTrack('x', null), false);
  assert.equal(timeline.addTrack('b', b), true);
  assert.equal(timeline.addTrack('c', c), true);
  assert.equal(timeline.addTrack('d', d), false);
  assert.equal(timeline.status().tracks, 3);
  assert.equal(timeline.begin(), true);
  assert.equal(timeline.status().reason, 'none');
  assert.equal(timeline.addTrack('late', d), false);
  assert.equal(timeline.begin(), false);

  assert.equal(createStemTimeline(2).begin(), false);
  for (const bad of [0, 9, 1.5]) {
    const sink = makeSink();
    const rejected = createStemTimeline(bad);
    assert.equal(rejected.addTrack('x', sink), true);
    assert.equal(rejected.begin(), false);
    assert.equal(rejected.status().reason, 'bad_frame_range');
    assert.equal(rejected.status().phase, 'idle');
  }
  for (const ok of [1, 8]) {
    const sink = makeSink();
    const accepted = createStemTimeline(ok);
    assert.equal(accepted.addTrack('x', sink), true);
    assert.equal(accepted.begin(), true);
  }
});

test('3-track happy path keeps distinct payloads on one frame range and seals once', () => {
  const sinks = [makeSink(), makeSink(), makeSink()];
  const timeline = started(2, sinks, ['programme', 'host', 'guest']);
  assert.equal(timeline.push(batch(4, 2, [0x10, 0x20, 0x30]), 4, 0), true);
  assert.equal(timeline.push(batch(4, 2, [0x11, 0x21, 0x31]), 4, 4), true);

  for (const [i, fill] of [[0, 0x10], [1, 0x20], [2, 0x30]]) {
    assert.equal(sinks[i].appends.length, 2);
    assert.deepEqual(sinks[i].appends[0].bytes, payload(4, 2, fill));
    assert.deepEqual(sinks[i].appends[1].bytes, payload(4, 2, fill + 1));
    assert.equal(sinks[i].appends[0].firstFrame, 0);
    assert.equal(sinks[i].appends[1].firstFrame, 4);
    assert.deepEqual(sinks[i].seals, []);
  }
  assert.deepEqual(timeline.status(), {
    phase: 'running', reason: 'none', accepted: 8, committed: 0,
    recovered: false, written: [8, 8, 8], tracks: 3,
  });

  timeline.finish();
  assert.deepEqual(timeline.status(), {
    phase: 'complete', reason: 'none', accepted: 8, committed: 8,
    recovered: true, written: [8, 8, 8], tracks: 3,
  });
  for (const sink of sinks) assert.deepEqual(sink.seals, [8]);
  timeline.finish();
  for (const sink of sinks) assert.deepEqual(sink.seals, [8]);
  assert.equal(timeline.push(batch(1, 2, [1, 2, 3]), 1, 8), false);
});

test('a muted track writes zero bytes of identical length and resumes on unmute', () => {
  const sinks = [makeSink(), makeSink(), makeSink()];
  const timeline = started(2, sinks, ['first', 'second', 'third']);
  timeline.setMuted(99, true);
  timeline.setMuted(1, true);
  assert.equal(timeline.push(batch(4, 2, [0xab, 0xcd, 0xef]), 4, 0), true);
  assert.deepEqual(sinks[0].appends[0].bytes, payload(4, 2, 0xab));
  assert.deepEqual(sinks[2].appends[0].bytes, payload(4, 2, 0xef));
  assert.equal(sinks[1].appends.length, 1);
  assert.equal(sinks[1].appends[0].firstFrame, 0);
  assert.equal(sinks[1].appends[0].bytes.length, payload(4, 2, 0xcd).length);
  assert.equal(allZero(sinks[1].appends[0].bytes), true);

  timeline.setMuted(1, false);
  assert.equal(timeline.push(batch(2, 2, [1, 2, 3]), 2, 4), true);
  assert.deepEqual(sinks[1].appends[1].bytes, payload(2, 2, 2));
  timeline.finish();
  assert.equal(timeline.status().phase, 'complete');

  // setMuted before begin is a no-op, so the first batch stays real.
  const early = [makeSink()];
  const late = createStemTimeline(2);
  late.addTrack('only', early[0]);
  late.setMuted(0, true);
  assert.equal(late.begin(), true);
  assert.equal(late.push([payload(2, 2, 0x42)], 2, 0), true);
  assert.deepEqual(early[0].appends[0].bytes, payload(2, 2, 0x42));
});

test('out-of-order, duplicate, wrong-count and length-mismatch pushes leave the run running', () => {
  const sinks = [makeSink(), makeSink()];
  const timeline = createStemTimeline(2);
  timeline.addTrack('a', sinks[0]);
  timeline.addTrack('b', sinks[1]);
  assert.equal(timeline.push(batch(4, 2, [0x10, 0x20]), 4, 0), false);
  assert.equal(timeline.begin(), true);
  assert.equal(timeline.push(batch(4, 2, [0x10, 0x20]), 4, 4), false);
  assert.equal(timeline.push(batch(4, 2, [0x10, 0x20]), 4, 0), true);
  assert.equal(timeline.push(batch(4, 2, [0x11, 0x21]), 4, 4), true);
  assert.equal(timeline.status().accepted, 8);

  assert.equal(timeline.push([payload(2, 2, 0x10)], 2, 8), false);
  assert.equal(timeline.push(batch(4, 2, [0x12, 0x22]), 0, 8), false);
  assert.equal(timeline.push([payload(2, 2, 0x10), payload(4, 2, 0x20)], 4, 8), false);
  assert.equal(timeline.push([payload(4, 2, 0x10), payload(2, 2, 0x20)], 4, 8), false);
  assert.equal(timeline.push(batch(4, 2, [0x12, 0x22]), 4, 4), false);
  assert.equal(timeline.push(batch(4, 2, [0x12, 0x22]), 4, 9), false);
  assert.equal(timeline.push(batch(4, 2, [0x12, 0x22]), -1, 8), false);
  assert.equal(timeline.push(batch(4, 2, [0x12, 0x22]), 1.5, 8), false);
  assert.equal(timeline.push(['not-bytes', payload(4, 2, 0x20)], 4, 8), false);

  assert.deepEqual(timeline.status(), {
    phase: 'running', reason: 'none', accepted: 8, committed: 0,
    recovered: false, written: [8, 8], tracks: 2,
  });
  assert.equal(sinks[0].appends.length, 2);
  assert.equal(sinks[1].appends.length, 2);

  timeline.cancel();
  assert.equal(timeline.status().phase, 'cancelled');
  for (const sink of sinks) assert.deepEqual(sink.seals, [8]);
});

test('capacity overflow fails the run and seals every track to the common prefix', () => {
  const sinks = [makeSink(), makeSink()];
  const timeline = started(1, sinks, ['a', 'b']);
  assert.equal(timeline.push(batch(65536, 1, [0x55, 0x55]), 65536, 0), true);
  assert.equal(timeline.push(batch(1, 1, [0x56, 0x56]), 1, 65536), false);
  assert.deepEqual(timeline.status(), {
    phase: 'failed', reason: 'capacity', accepted: 65536, committed: 65536,
    recovered: true, written: [65536, 65536], tracks: 2,
  });
  for (const sink of sinks) assert.deepEqual(sink.seals, [65536]);
  assert.equal(timeline.push(batch(1, 1, [0x56, 0x56]), 1, 65536), false);
  timeline.finish();
  assert.equal(timeline.status().phase, 'failed');
  for (const sink of sinks) assert.deepEqual(sink.seals, [65536]);

  const sinks2 = [makeSink(), makeSink()];
  const partial = started(1, sinks2, ['a', 'b']);
  assert.equal(partial.push(batch(65535, 1, [0x55, 0x55]), 65535, 0), true);
  assert.equal(partial.push(batch(2, 1, [0x56, 0x56]), 2, 65535), false);
  assert.equal(partial.status().phase, 'failed');
  assert.equal(partial.status().reason, 'capacity');
  assert.equal(partial.status().accepted, 65535);
  for (const sink of sinks2) assert.deepEqual(sink.seals, [65535]);

  // Capacity is checked before payload lengths: a short payload at the cap
  // still fails the run as capacity instead of being a harmless mismatch.
  const sinks3 = [makeSink(), makeSink()];
  const capped = started(1, sinks3, ['a', 'b']);
  assert.equal(capped.push(batch(65536, 1, [0x55, 0x55]), 65536, 0), true);
  assert.equal(capped.push([new Uint8Array(0), new Uint8Array(0)], 1, 65536), false);
  assert.equal(capped.status().reason, 'capacity');
});

test('a failing middle sink leaves accepted at the last common batch', () => {
  const sinks = [makeSink(), makeSink({ failOnCall: 2 }), makeSink()];
  const timeline = started(2, sinks, ['programme', 'host', 'guest']);
  assert.equal(timeline.push(batch(4, 2, [0x10, 0x20, 0x30]), 4, 0), true);
  assert.equal(timeline.push(batch(4, 2, [0x11, 0x21, 0x31]), 4, 4), false);

  assert.deepEqual(timeline.status(), {
    phase: 'failed', reason: 'sink', accepted: 4, committed: 4,
    recovered: true, written: [8, 4, 8], tracks: 3,
  });
  assert.equal(sinks[1].appends.length, 2);
  for (const sink of sinks) assert.deepEqual(sink.seals, [4]);
});

test('finish after a sink failure stays failed and does not reseal', () => {
  const sinks = [makeSink({ failOnCall: 1 }), makeSink(), makeSink()];
  const timeline = started(2, sinks, ['a', 'b', 'c']);
  assert.equal(timeline.push(batch(4, 2, [0x10, 0x20, 0x30]), 4, 0), false);
  assert.equal(timeline.status().phase, 'failed');
  assert.equal(timeline.status().accepted, 0);
  assert.deepEqual(timeline.status().written, [0, 4, 4]);
  timeline.finish();
  assert.equal(timeline.status().phase, 'failed');
  assert.equal(timeline.status().reason, 'sink');
  for (const sink of sinks) assert.deepEqual(sink.seals, [0]);
});

test('a failed seal forbids complete and forbids cancelled', () => {
  const sinks = [makeSink(), makeSink({ failSeal: true })];
  const timeline = started(2, sinks, ['a', 'b']);
  assert.equal(timeline.push(batch(4, 2, [0x10, 0x20]), 4, 0), true);
  timeline.finish();
  assert.deepEqual(timeline.status(), {
    phase: 'failed', reason: 'sink', accepted: 4, committed: 4,
    recovered: false, written: [4, 4], tracks: 2,
  });
  for (const sink of sinks) assert.deepEqual(sink.seals, [4]);
  timeline.cancel();
  for (const sink of sinks) assert.deepEqual(sink.seals, [4]);

  const cancelSinks = [makeSink(), makeSink({ failSeal: true })];
  const cancelling = started(2, cancelSinks, ['a', 'b']);
  assert.equal(cancelling.push(batch(2, 2, [0x10, 0x20]), 2, 0), true);
  cancelling.cancel();
  assert.equal(cancelling.status().phase, 'failed');
  assert.equal(cancelling.status().reason, 'sink');
  assert.equal(cancelling.status().recovered, false);
  for (const sink of cancelSinks) assert.deepEqual(sink.seals, [2]);
});

test('cancel seals every track exactly once, including no-op cancels', () => {
  const sinks = [makeSink(), makeSink()];
  const timeline = createStemTimeline(2);
  timeline.addTrack('a', sinks[0]);
  timeline.addTrack('b', sinks[1]);
  timeline.cancel();
  assert.equal(timeline.status().phase, 'idle');
  for (const sink of sinks) assert.deepEqual(sink.seals, []);

  assert.equal(timeline.begin(), true);
  assert.equal(timeline.push(batch(2, 2, [0x10, 0x20]), 2, 0), true);
  timeline.cancel();
  assert.deepEqual(timeline.status(), {
    phase: 'cancelled', reason: 'interrupted', accepted: 2, committed: 2,
    recovered: true, written: [2, 2], tracks: 2,
  });
  for (const sink of sinks) assert.deepEqual(sink.seals, [2]);
  assert.equal(timeline.push(batch(2, 2, [0x10, 0x20]), 2, 2), false);
  timeline.cancel();
  timeline.finish();
  for (const sink of sinks) assert.deepEqual(sink.seals, [2]);
});

test('cross-check (stem-clock): over-budget blocks reject the whole run; gaps do not', () => {
  // Stem-clock: offer(481) after 480, a repeat offer(0), and an oversize
  // offer all fail the take. In this native model only the over-budget
  // cases are terminal; gaps/duplicates are harmless rejections (see the
  // disagreement note at the top of stem-timeline-model.mjs).
  const sinks = [makeSink(), makeSink(), makeSink()];
  const timeline = started(1, sinks, ['programme', 'host', 'guest']);
  assert.equal(timeline.push(batch(480, 1, [1, 2, 3]), 480, 0), true);
  assert.equal(timeline.push(batch(480, 1, [1, 2, 3]), 480, 481), false);
  assert.equal(timeline.status().phase, 'running');
  assert.equal(timeline.push(batch(480, 1, [1, 2, 3]), 480, 0), false);
  assert.equal(timeline.status().phase, 'running');
  assert.equal(timeline.status().accepted, 480);
  assert.equal(timeline.push(batch(480, 1, [1, 2, 3]), 480, 480), true);

  // Stem-clock's stalled-track case: 64 blocks of 1024 fill the window,
  // then one more frame is over-budget and rejects the whole take. Here
  // the same over-budget push is terminal "capacity" at the absolute cap.
  // (Written differs: stem-clock lags at [65536, 65536, 0] because track 2
  // was never acknowledged; synchronous appends leave all written at 65536.)
  assert.equal(timeline.push(batch(64576, 1, [1, 2, 3]), 64576, 960), true);
  assert.equal(timeline.status().accepted, 65536);
  assert.equal(timeline.push(batch(1, 1, [1, 2, 3]), 1, 65536), false);
  assert.equal(timeline.status().phase, 'failed');
  assert.equal(timeline.status().reason, 'capacity');
  assert.equal(timeline.status().accepted, 65536);
  assert.deepEqual(timeline.status().written, [65536, 65536, 65536]);
  for (const sink of sinks) assert.deepEqual(sink.seals, [65536]);

  // Stem-clock's separate "limit" for a huge count (715827875) collapses
  // here to "capacity": the capacity check fires before length checks.
  const hugeSinks = [makeSink(), makeSink()];
  const huge = started(2, hugeSinks, ['a', 'b']);
  assert.equal(huge.push(batch(480, 2, [0x10, 0x20]), 480, 0), true);
  assert.equal(huge.push([payload(1, 2, 0x10), payload(1, 2, 0x20)], 715827875, 480), false);
  assert.equal(huge.status().phase, 'failed');
  assert.equal(huge.status().reason, 'capacity');
  assert.equal(huge.status().accepted, 480);
  for (const sink of hugeSinks) assert.deepEqual(sink.seals, [480]);
});

test('seals observe draining during finish and failed during capacity failure', () => {
  const seen = [];
  let timeline;
  const sinks = [makeSink(), makeSink({ onSeal: () => seen.push(timeline.status().phase) })];
  timeline = createStemTimeline(2);
  timeline.addTrack('a', sinks[0]);
  timeline.addTrack('b', sinks[1]);
  assert.equal(timeline.begin(), true);
  assert.equal(timeline.push(batch(2, 2, [0x10, 0x20]), 2, 0), true);
  timeline.finish();
  assert.deepEqual(seen, ['draining']);
  assert.equal(timeline.status().phase, 'complete');

  const failedSeen = [];
  let capped;
  const capSinks = [makeSink({ onSeal: () => failedSeen.push(capped.status().phase) })];
  capped = createStemTimeline(1);
  capped.addTrack('only', capSinks[0]);
  assert.equal(capped.begin(), true);
  assert.equal(capped.push([payload(65536, 1, 0x55)], 65536, 0), true);
  assert.equal(capped.push([payload(1, 1, 0x56)], 1, 65536), false);
  assert.deepEqual(failedSeen, ['failed']);
});
