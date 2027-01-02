// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic speech-proxy batch checks only: no devices, files, sessions or listening claims.
import test from 'node:test';
import assert from 'node:assert/strict';
import { compareSpeechProxy } from '../apps/studio/audition-metrics.mjs';
import {
  SPEECH_PROXY_BATCH_LIMITS,
  compareSpeechProxyBatch
} from '../apps/studio/speech-proxy-batch.mjs';

const SAMPLE_RATE = 48000;
const windows = {
  onset: { start: 0, end: 2 },
  noise: { start: 2, end: 4 },
  tail: { start: 4, end: 6 }
};
const reference = [0.1, 0.2, 0.25, 0.25, 0.3, 0.4];

function close(actual, expected, label) {
  const tolerance = 1e-11 * Math.max(1, Math.abs(expected));
  assert.ok(Math.abs(actual - expected) <= tolerance,
    `${label}: expected ${expected}, got ${actual}`);
}

function expectRejected(result, code) {
  assert.equal(result.ok, false);
  assert.equal(result.rejected.length, 1);
  assert.equal(result.rejected[0].code, code);
  assert.equal(typeof result.rejected[0].detail, 'string');
  assert.ok(result.rejected[0].detail.length > 0);
  assert.ok(Object.isFrozen(result) && Object.isFrozen(result.rejected));
  assert.equal('windows' in result, false);
  assert.equal('candidates' in result, false);
}

const WAVEFORM_KEYS = new Set(['reference', 'candidate', 'samples', 'waveform']);

function expectJsonSafe(result) {
  const parsed = JSON.parse(JSON.stringify(result));
  assert.deepEqual(parsed, result);
  const scan = value => {
    if (Array.isArray(value)) {
      for (const item of value) scan(item);
      return;
    }
    if (!value || typeof value !== 'object') {
      if (typeof value === 'number')
        assert.ok(Number.isFinite(value), `non-finite diagnostic number: ${value}`);
      return;
    }
    for (const [key, child] of Object.entries(value)) {
      assert.equal(WAVEFORM_KEYS.has(key), false, `waveform key leaked: ${key}`);
      scan(child);
    }
  };
  scan(parsed);
}

test('summarizes medians, silent counts and invalid reasons without ranking', () => {
  const candidates = [
    { label: 'quiet-onset', candidate: [0.05, 0.1, 0.25, 0.25, 0.45, 0.6] },
    { label: 'loud-onset', candidate: [0.2, 0.4, 0.125, 0.125, 0.15, 0.2] },
    { label: 'silent-onset', candidate: [0, 0, 0.125, 0.125, 0.15, 0.2] },
    { label: 'invalid', candidate: [0.1, Number.NaN, 0.25, 0.25, 0.3, 0.4] }
  ];
  const referenceBefore = [...reference];
  const candidateBefore = candidates.map(entry => [...entry.candidate]);
  const result = compareSpeechProxyBatch({
    reference,
    candidates,
    windows,
    sampleRate: SAMPLE_RATE
  });

  assert.equal(result.ok, true);
  assert.ok(Object.isFrozen(result) && Object.isFrozen(result.windows));
  assert.ok(Object.isFrozen(result.candidates) && Object.isFrozen(result.candidates[0]));
  assert.ok(Object.isFrozen(result.coverage));
  assert.deepEqual(result.coverage, {
    totalCount: 4,
    validCount: 3,
    invalidCount: 1,
    hasComparableCandidates: true,
    allInvalid: false
  });
  assert.deepEqual(Object.keys(result.windows), ['onset', 'tail', 'noise']);
  assert.deepEqual(result.candidates.map(entry => entry.label),
    ['quiet-onset', 'loud-onset', 'silent-onset', 'invalid']);
  assert.deepEqual(result.candidates.map(entry => entry.index), [0, 1, 2, 3]);
  assert.equal('best' in result, false);
  assert.equal('ranking' in result, false);

  const direct = compareSpeechProxy({
    reference,
    candidate: candidates[0].candidate,
    sampleRate: SAMPLE_RATE,
    windows
  });
  assert.equal(result.candidates[0].ok, true);
  assert.deepEqual(result.candidates[0].windows, direct.windows);
  assert.equal(result.candidates[0].frames, direct.frames);
  assert.equal(result.candidates[0].trimmedReference, 0);
  assert.equal(result.candidates[0].trimmedCandidate, 0);
  close(result.candidates[0].windows.onset.retention, 0.25, 'candidate 0 onset retention');
  close(result.candidates[1].windows.onset.retention, 4, 'candidate 1 onset retention');
  assert.equal(result.candidates[2].windows.onset.silent, true);
  assert.equal(result.candidates[2].windows.onset.retention, 0);
  assert.equal(result.candidates[2].windows.onset.changeDb, null);
  assert.equal(result.candidates[3].ok, false);
  assert.equal(result.candidates[3].rejected[0].code, 'nonFiniteSample');
  assert.equal('windows' in result.candidates[3], false);

  // Onset retentions: [0.25, 4, 0] -> median 0.25.
  // Onset dB values exclude the silent null: [-6.0206, +6.0206] -> median 0.
  const onset = result.windows.onset;
  assert.equal(onset.validCount, 3);
  assert.equal(onset.silentCount, 1);
  assert.equal(onset.nonSilentCount, 2);
  assert.equal(onset.invalidCount, 1);
  close(onset.median.retention, 0.25, 'onset median retention');
  close(onset.median.changeDb, 0, 'onset median changeDb');
  assert.deepEqual(onset.invalidReasons, [{
    index: 3,
    label: 'invalid',
    code: 'nonFiniteSample',
    detail: onset.invalidReasons[0].detail
  }]);
  assert.match(onset.invalidReasons[0].detail, /reference|sample/i);
  assert.ok(Object.isFrozen(onset) && Object.isFrozen(onset.median));
  assert.ok(Object.isFrozen(onset.invalidReasons) && Object.isFrozen(onset.invalidReasons[0]));

  // Noise and tail retentions: [1, 0.25, 0.25] and [2.25, 0.25, 0.25].
  const noise = result.windows.noise;
  assert.equal(noise.validCount, 3);
  assert.equal(noise.silentCount, 0);
  assert.equal(noise.nonSilentCount, 3);
  assert.equal(noise.invalidCount, 1);
  close(noise.median.retention, 0.25, 'noise median retention');
  close(noise.median.changeDb, 10 * Math.log10(0.25), 'noise median changeDb');
  const tail = result.windows.tail;
  assert.equal(tail.validCount, 3);
  assert.equal(tail.silentCount, 0);
  assert.equal(tail.nonSilentCount, 3);
  assert.equal(tail.invalidCount, 1);
  close(tail.median.retention, 0.25, 'tail median retention');
  close(tail.median.changeDb, 10 * Math.log10(0.25), 'tail median changeDb');

  expectJsonSafe(result);
  assert.deepEqual(reference, referenceBefore);
  assert.deepEqual(candidates.map(entry => entry.candidate), candidateBefore);
});

test('applies latencies and averages even medians across trimmed segments', () => {
  const core = [0.1, 0.2, 0.25, 0.25, 0.3, 0.4];
  const sharedReference = [0, 0, ...core];
  const halvedCore = core.map(value => value * 0.5);
  const candidates = [
    {
      label: 'shifted',
      candidate: [0, 0, 0, ...core],
      candidateLatency: 3
    },
    {
      label: 'halved-trimmed',
      candidate: [0, 0, 0, 0, ...halvedCore, 0, 0],
      candidateLatency: 4
    },
    {
      label: 'bad-latency',
      candidate: core,
      candidateLatency: SAMPLE_RATE + 1
    }
  ];
  const referenceBefore = [...sharedReference];
  const candidateBefore = candidates.map(entry => [...entry.candidate]);
  const result = compareSpeechProxyBatch({
    reference: sharedReference,
    candidates,
    sampleRate: SAMPLE_RATE,
    referenceLatency: 2,
    candidateLatency: 2,
    windows
  });

  assert.equal(result.ok, true);
  assert.equal(result.candidates[0].ok, true);
  assert.equal(result.candidates[0].referenceLatency, 2);
  assert.equal(result.candidates[0].candidateLatency, 3);
  assert.equal(result.candidates[0].frames, 6);
  assert.equal(result.candidates[0].trimmedReference, 0);
  assert.equal(result.candidates[0].trimmedCandidate, 0);
  assert.equal(result.candidates[1].ok, true);
  assert.equal(result.candidates[1].candidateLatency, 4);
  assert.equal(result.candidates[1].frames, 6);
  assert.equal(result.candidates[1].trimmedReference, 0);
  assert.equal(result.candidates[1].trimmedCandidate, 2);
  assert.equal(result.candidates[2].ok, false);
  assert.equal(result.candidates[2].rejected[0].code, 'invalidLatency');

  // Two valid candidates retain 1 and 0.25 in every window.
  // Retention median is (1 + 0.25) / 2 = 0.625.
  // dB median is (0 + 10log10(0.25)) / 2 = 10log10(0.5).
  for (const name of ['onset', 'tail', 'noise']) {
    const summary = result.windows[name];
    assert.equal(summary.validCount, 2);
    assert.equal(summary.silentCount, 0);
    assert.equal(summary.nonSilentCount, 2);
    assert.equal(summary.invalidCount, 1);
    close(summary.median.retention, 0.625, `${name} median retention`);
    close(summary.median.changeDb, 10 * Math.log10(0.5), `${name} median changeDb`);
    assert.equal(summary.invalidReasons.length, 1);
    assert.deepEqual(summary.invalidReasons[0], {
      index: 2,
      label: 'bad-latency',
      code: 'invalidLatency',
      detail: summary.invalidReasons[0].detail
    });
  }
  expectJsonSafe(result);
  assert.deepEqual(sharedReference, referenceBefore);
  assert.deepEqual(candidates.map(entry => entry.candidate), candidateBefore);
});

test('keeps zero-energy candidates valid and all-invalid groups null', () => {
  const zeros = [0, 0, 0, 0, 0, 0];
  const silent = compareSpeechProxyBatch({
    reference,
    candidates: [
      { label: 'muted', candidate: zeros },
      { candidate: zeros }
    ],
    windows,
    sampleRate: SAMPLE_RATE
  });
  assert.equal(silent.ok, true);
  for (const name of ['onset', 'tail', 'noise']) {
    const summary = silent.windows[name];
    assert.equal(summary.validCount, 2);
    assert.equal(summary.silentCount, 2);
    assert.equal(summary.nonSilentCount, 0);
    assert.equal(summary.invalidCount, 0);
    assert.equal(summary.median.retention, 0);
    assert.equal(summary.median.changeDb, null);
    assert.deepEqual(summary.invalidReasons, []);
  }
  assert.equal(silent.candidates[1].label, null);
  assert.deepEqual(silent.coverage, {
    totalCount: 2,
    validCount: 2,
    invalidCount: 0,
    hasComparableCandidates: true,
    allInvalid: false
  });
  expectJsonSafe(silent);

  // A zero-energy reference window rejects each candidate as silentWindow.
  const silentReference = [0.1, 0.1, 0, 0, 0.2, 0.2];
  const noneValid = compareSpeechProxyBatch({
    reference: silentReference,
    candidates: [
      { label: 'one', candidate: [...silentReference] },
      { candidate: [...silentReference] },
      { label: 'bad-waveform', candidate: null }
    ],
    windows,
    sampleRate: SAMPLE_RATE
  });
  assert.equal(noneValid.ok, true);
  assert.deepEqual(noneValid.coverage, {
    totalCount: 3,
    validCount: 0,
    invalidCount: 3,
    hasComparableCandidates: false,
    allInvalid: true
  });
  for (const name of ['onset', 'tail', 'noise']) {
    const summary = noneValid.windows[name];
    assert.equal(summary.validCount, 0);
    assert.equal(summary.silentCount, 0);
    assert.equal(summary.nonSilentCount, 0);
    assert.equal(summary.invalidCount, 3);
    assert.equal(summary.median.retention, null);
    assert.equal(summary.median.changeDb, null);
    assert.deepEqual(summary.invalidReasons.map(reason => reason.index), [0, 1, 2]);
    assert.deepEqual(summary.invalidReasons.map(reason => reason.code),
      ['silentWindow', 'silentWindow', 'invalidWaveform']);
    assert.equal(summary.invalidReasons[1].label, null);
  }
  expectJsonSafe(noneValid);
});

test('serializes mixed finite, silent and non-finite diagnostics with null convention', () => {
  const result = compareSpeechProxyBatch({
    reference,
    candidates: [
      { label: 'finite', candidate: [0.05, 0.1, 0.25, 0.25, 0.45, 0.6] },
      { label: 'silent', candidate: [0, 0, 0, 0, 0, 0] },
      { label: 'nan', candidate: [0.1, Number.NaN, 0.25, 0.25, 0.3, 0.4] },
      { label: 'infinity', candidate: [0.1, Number.POSITIVE_INFINITY, 0.25, 0.25, 0.3, 0.4] },
      { label: 'negative-infinity',
        candidate: [Number.NEGATIVE_INFINITY, 0.2, 0.25, 0.25, 0.3, 0.4] }
    ],
    windows,
    sampleRate: SAMPLE_RATE
  });
  assert.equal(result.ok, true);
  assert.deepEqual(result.coverage, {
    totalCount: 5,
    validCount: 2,
    invalidCount: 3,
    hasComparableCandidates: true,
    allInvalid: false
  });
  assert.deepEqual(result.candidates.map(entry => entry.ok), [true, true, false, false, false]);
  assert.deepEqual(result.candidates.slice(2).map(entry => entry.rejected[0].code),
    ['nonFiniteSample', 'nonFiniteSample', 'nonFiniteSample']);
  for (const name of ['onset', 'tail', 'noise']) {
    const summary = result.windows[name];
    assert.equal(summary.validCount, 2);
    assert.equal(summary.silentCount, 1);
    assert.equal(summary.nonSilentCount, 1);
    assert.equal(summary.invalidCount, 3);
    assert.ok(Number.isFinite(summary.median.retention));
    assert.ok(Number.isFinite(summary.median.changeDb));
  }
  // Silent windows keep null dB readings rather than coercing NaN or Infinity.
  assert.equal(result.candidates[1].windows.onset.changeDb, null);
  assert.equal(result.candidates[1].windows.onset.retention, 0);
  expectJsonSafe(result);
});

test('rejects malformed batch structure and bounds candidate count', () => {
  for (const bad of [undefined, null, [], 'x']) {
    expectRejected(compareSpeechProxyBatch(bad), 'invalidOptions');
  }
  expectRejected(compareSpeechProxyBatch({ reference, windows }), 'invalidOptions');
  expectRejected(compareSpeechProxyBatch({ reference, candidates: [], windows }), 'invalidCandidates');
  expectRejected(compareSpeechProxyBatch({ reference, candidates: 'x', windows }), 'invalidCandidates');
  expectRejected(compareSpeechProxyBatch({
    reference,
    candidates: [{ candidate: reference }],
    sampleRate: SAMPLE_RATE,
    windows,
    extra: true
  }), 'invalidOptions');
  expectRejected(compareSpeechProxyBatch({
    reference,
    candidates: [null],
    windows
  }), 'invalidCandidates');
  expectRejected(compareSpeechProxyBatch({
    reference,
    candidates: [{}],
    windows
  }), 'invalidCandidates');
  expectRejected(compareSpeechProxyBatch({
    reference,
    candidates: [{ candidate: reference, extra: true }],
    windows
  }), 'invalidCandidates');
  for (const label of ['', null, 7, 'x'.repeat(SPEECH_PROXY_BATCH_LIMITS.maxLabelLength + 1)])
    expectRejected(compareSpeechProxyBatch({
      reference,
      candidates: [{ label, candidate: reference }],
      windows
    }), 'invalidCandidates');
  expectRejected(compareSpeechProxyBatch({
    reference,
    candidates: Array.from({ length: SPEECH_PROXY_BATCH_LIMITS.maxCandidates + 1 },
      () => ({ candidate: reference })),
    windows
  }), 'tooManyCandidates');
});

test('bounds aggregate batch work at the exact sample budget boundary', () => {
  const maxCandidates = SPEECH_PROXY_BATCH_LIMITS.maxCandidates;
  const half = SPEECH_PROXY_BATCH_LIMITS.maxTotalSamples / (maxCandidates * 2);
  assert.ok(Number.isSafeInteger(half) && half > 0);
  // Sparse arrays carry declared lengths without allocating sample storage.
  const sparseReference = new Array(half);
  const sparseCandidate = new Array(half);

  const exact = compareSpeechProxyBatch({
    reference: sparseReference,
    candidates: Array.from({ length: maxCandidates },
      () => ({ candidate: sparseCandidate })),
    sampleRate: SAMPLE_RATE,
    windows
  });
  assert.equal(exact.ok, true);
  assert.equal(exact.candidates.length, maxCandidates);
  // The budget passes, so each candidate still gets compareSpeechProxy validation.
  assert.ok(exact.candidates.every(entry =>
    !entry.ok && entry.rejected[0].code === 'nonFiniteSample'));

  // Guarded sparse arrays expose no sample storage until an index is read.
  let sampleReads = 0;
  const guardedSamples = length => {
    const samples = new Array(length);
    Object.defineProperty(samples, '0', {
      enumerable: true,
      get() {
        sampleReads += 1;
        return 0.1;
      }
    });
    return samples;
  };
  const over = compareSpeechProxyBatch({
    reference: guardedSamples(half),
    candidates: [
      ...Array.from({ length: maxCandidates - 1 },
        () => ({ candidate: sparseCandidate })),
      { label: 'one-sample-over', candidate: guardedSamples(half + 1) }
    ],
    sampleRate: SAMPLE_RATE,
    windows
  });
  expectRejected(over, 'batchWorkLimit');
  assert.equal(sampleReads, 0);
  expectJsonSafe(over);
});
