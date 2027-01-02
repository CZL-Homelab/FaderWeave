// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic speech-proxy metrics only: no devices, files, sessions or listening claims.
import test from 'node:test';
import assert from 'node:assert/strict';
import {
  SPEECH_PROXY_LIMITS,
  alignSpeechProxy,
  compareSpeechProxy
} from '../apps/studio/audition-metrics.mjs';

const SAMPLE_RATE = 48000;
const signal = (frames, amplitude, phase = 0) => Array.from({ length: frames }, (_, i) => {
  const t = i / SAMPLE_RATE;
  return amplitude * (0.7 * Math.sin(2 * Math.PI * 220 * t + phase) +
    0.3 * Math.sin(2 * Math.PI * 330 * t + 2 * phase));
});
const zeros = count => new Float64Array(count);
const energy = samples => samples.reduce((sum, value) => sum + value * value, 0);

function expectRejected(result, code) {
  assert.equal(result.ok, false);
  assert.equal(result.rejected.length, 1);
  assert.equal(result.rejected[0].code, code);
  assert.equal(typeof result.rejected[0].detail, 'string');
  assert.ok(result.rejected[0].detail.length > 0);
  assert.ok(Object.isFrozen(result) && Object.isFrozen(result.rejected));
  assert.equal('windows' in result, false);
}

function close(actual, expected, label) {
  const tolerance = 1e-11 * Math.max(1, Math.abs(expected));
  assert.ok(Math.abs(actual - expected) <= tolerance,
    `${label}: expected ${expected}, got ${actual}`);
}

test('aligns declared latency prefixes and trims both sides to an equal length', () => {
  const base = signal(2400, 0.4);
  const candidateBase = signal(2400, 0.3, 0.5);
  const reference = [...zeros(37), ...base];
  const candidate = [...zeros(480), ...candidateBase, ...zeros(123)];
  const referenceBefore = [...reference], candidateBefore = [...candidate];
  const aligned = alignSpeechProxy(reference, candidate, {
    sampleRate: SAMPLE_RATE,
    referenceLatency: 37,
    candidateLatency: 480
  });
  assert.equal(aligned.ok, true);
  assert.equal(aligned.frames, 2400);
  assert.equal(aligned.referenceLatency, 37);
  assert.equal(aligned.candidateLatency, 480);
  assert.equal(aligned.trimmedReference, 0);
  assert.equal(aligned.trimmedCandidate, 123);
  assert.equal(aligned.reference.length, aligned.candidate.length);
  assert.deepEqual(Array.from(aligned.reference), base);
  assert.deepEqual(Array.from(aligned.candidate), candidateBase);
  assert.deepEqual(reference, referenceBefore);
  assert.deepEqual(candidate, candidateBefore);

  const shorter = alignSpeechProxy(base, [0, ...base, 0], {
    sampleRate: SAMPLE_RATE,
    referenceLatency: 0,
    candidateLatency: 1
  });
  assert.equal(shorter.ok, true);
  assert.equal(shorter.frames, 2400);
  assert.equal(shorter.trimmedReference, 0);
  assert.equal(shorter.trimmedCandidate, 1);
  assert.deepEqual(Array.from(shorter.candidate), base);
});

test('reports onset, tail and noise window energy retention and change', () => {
  const windows = {
    onset: { start: 0, end: 480 },
    noise: { start: 600, end: 1080 },
    tail: { start: 1920, end: 2400 }
  };
  const referenceCore = [
    ...signal(480, 0.5),
    ...signal(120, 0.2),
    ...signal(480, 0.02, 1),
    ...signal(840, 0.35),
    ...signal(480, 0.45, 2)
  ];
  const candidateCore = referenceCore.map((value, i) =>
    value * (i < 480 ? 0.5 : i < 1920 ? 0.1 : 1.25));
  const reference = [...zeros(37), ...referenceCore];
  const candidate = [...zeros(480), ...candidateCore];
  const result = compareSpeechProxy({
    reference,
    candidate,
    sampleRate: SAMPLE_RATE,
    referenceLatency: 37,
    candidateLatency: 480,
    windows
  });
  assert.equal(result.ok, true);
  assert.equal(result.frames, 2400);
  assert.equal(result.trimmedReference, 0);
  assert.equal(result.trimmedCandidate, 0);
  assert.deepEqual(Object.keys(result.windows), ['onset', 'tail', 'noise']);
  assert.ok(Object.isFrozen(result) && Object.isFrozen(result.windows));
  for (const name of ['onset', 'tail', 'noise']) {
    const reading = result.windows[name];
    const { start, end } = windows[name];
    const refEnergy = energy(referenceCore.slice(start, end));
    const candEnergy = energy(candidateCore.slice(start, end));
    const frames = end - start;
    const retention = candEnergy / refEnergy;
    close(reading.referenceEnergy, refEnergy, `${name} referenceEnergy`);
    close(reading.candidateEnergy, candEnergy, `${name} candidateEnergy`);
    close(reading.referenceRmsDb, 10 * Math.log10(refEnergy / frames), `${name} referenceRmsDb`);
    close(reading.candidateRmsDb, 10 * Math.log10(candEnergy / frames), `${name} candidateRmsDb`);
    close(reading.retention, retention, `${name} retention`);
    close(reading.changeDb, 10 * Math.log10(retention), `${name} changeDb`);
    assert.equal(reading.frames, frames);
    assert.equal(reading.silent, false);
    for (const [key, value] of Object.entries(reading))
      if (key !== 'silent')
        assert.equal(Number.isFinite(value), true, `${name} finite metric`);
  }
  assert.ok(result.windows.onset.changeDb < 0, 'onset attenuated');
  assert.ok(result.windows.tail.changeDb > 0, 'tail boosted');
  assert.ok(result.windows.noise.changeDb < -10, 'noise window changed');
  assert.equal(Object.isFrozen(result.windows.onset), true);
});

test('matches alignSpeechProxy metrics on trimmed arrays and typed inputs', () => {
  const coreReference = [0.2, -0.3, 0.4, -0.1, 0.5, 0.25, 0.15, -0.45, 0.35];
  const coreCandidate = coreReference.map((value, i) =>
    value * (i < 3 ? 0.5 : i < 6 ? 0.1 : 1.25));
  const windows = {
    onset: { start: 0, end: 2 },
    noise: { start: 2, end: 6 },
    tail: { start: 6, end: 9 }
  };
  const cases = [
    {
      reference: [...zeros(5), ...coreReference],
      candidate: new Float32Array([...zeros(40), ...coreCandidate, ...zeros(4)]),
      referenceLatency: 5,
      candidateLatency: 40,
      trimmedReference: 0,
      trimmedCandidate: 4
    },
    {
      reference: new Float64Array([...zeros(4), ...coreReference, ...zeros(3)]),
      candidate: [...zeros(6), ...coreCandidate],
      referenceLatency: 4,
      candidateLatency: 6,
      trimmedReference: 3,
      trimmedCandidate: 0
    }
  ];
  for (const entry of cases) {
    const referenceBefore = Array.from(entry.reference);
    const candidateBefore = Array.from(entry.candidate);
    const options = {
      sampleRate: SAMPLE_RATE,
      referenceLatency: entry.referenceLatency,
      candidateLatency: entry.candidateLatency
    };
    const aligned = alignSpeechProxy(entry.reference, entry.candidate, options);
    assert.equal(aligned.ok, true);
    const result = compareSpeechProxy({
      ...options,
      reference: entry.reference,
      candidate: entry.candidate,
      windows
    });
    assert.equal(result.ok, true);
    assert.equal(result.sampleRate, aligned.sampleRate);
    assert.equal(result.frames, aligned.frames);
    assert.equal(result.referenceLatency, aligned.referenceLatency);
    assert.equal(result.candidateLatency, aligned.candidateLatency);
    assert.equal(result.trimmedReference, entry.trimmedReference);
    assert.equal(result.trimmedCandidate, entry.trimmedCandidate);
    assert.equal(result.trimmedReference, aligned.trimmedReference);
    assert.equal(result.trimmedCandidate, aligned.trimmedCandidate);
    assert.equal('reference' in result, false);
    assert.equal('candidate' in result, false);
    for (const name of ['onset', 'noise', 'tail']) {
      const { start, end } = windows[name];
      const frames = end - start;
      const referenceEnergy = energy(aligned.reference.slice(start, end));
      const candidateEnergy = energy(aligned.candidate.slice(start, end));
      const silent = candidateEnergy === 0;
      const expected = {
        frames,
        silent,
        referenceEnergy,
        candidateEnergy,
        referenceRmsDb: 10 * Math.log10(referenceEnergy / frames),
        candidateRmsDb: silent ? null : 10 * Math.log10(candidateEnergy / frames),
        retention: silent ? 0 : candidateEnergy / referenceEnergy,
        changeDb: silent ? null : 10 * Math.log10(candidateEnergy / referenceEnergy)
      };
      assert.deepEqual(result.windows[name], { start, end, ...expected });
    }
    assert.deepEqual(Array.from(entry.reference), referenceBefore);
    assert.deepEqual(Array.from(entry.candidate), candidateBefore);
  }
});

test('rejects invalid compare samples outside measured windows and trimmed spans', () => {
  const core = [0.2, 0.3, 0.4, 0.5, 0.6, 0.7];
  const windows = {
    onset: { start: 0, end: 2 },
    noise: { start: 2, end: 4 },
    tail: { start: 4, end: 6 }
  };
  const partialWindows = {
    onset: { start: 0, end: 1 },
    noise: { start: 1, end: 2 },
    tail: { start: 2, end: 3 }
  };

  const unmeasured = [...core];
  unmeasured[5] = Number.NaN;
  expectRejected(compareSpeechProxy({
    reference: unmeasured,
    candidate: core,
    sampleRate: SAMPLE_RATE,
    windows: partialWindows
  }), 'nonFiniteSample');

  const outOfRange = [...core];
  outOfRange[5] = 1.1;
  expectRejected(compareSpeechProxy({
    reference: outOfRange,
    candidate: core,
    sampleRate: SAMPLE_RATE,
    windows: partialWindows
  }), 'sampleOutOfRange');

  expectRejected(compareSpeechProxy({
    reference: [Number.NaN, ...core],
    candidate: core,
    sampleRate: SAMPLE_RATE,
    referenceLatency: 1,
    windows
  }), 'nonFiniteSample');
  expectRejected(compareSpeechProxy({
    reference: [...core, Infinity],
    candidate: core,
    sampleRate: SAMPLE_RATE,
    windows
  }), 'nonFiniteSample');
  expectRejected(compareSpeechProxy({
    reference: core,
    candidate: [...core, Number.NaN],
    sampleRate: SAMPLE_RATE,
    windows
  }), 'nonFiniteSample');

  // Windows are bounded by the aligned common span, not the longer raw input.
  expectRejected(compareSpeechProxy({
    reference: [...core, 0.1, 0.2],
    candidate: core,
    sampleRate: SAMPLE_RATE,
    windows: { ...windows, tail: { start: 4, end: 7 } }
  }), 'windowOutOfRange');
  expectRejected(compareSpeechProxy({
    reference: core,
    candidate: core,
    sampleRate: SAMPLE_RATE,
    referenceLatency: core.length,
    windows
  }), 'insufficientFrames');
});

test('accepts maximum latency and exact duration boundaries in compareSpeechProxy', () => {
  const maxLatency = 192000;
  const maxRateReference = new Float64Array(maxLatency + 1);
  const maxRateCandidate = new Float64Array(maxLatency + 1);
  maxRateReference[maxLatency] = -1;
  maxRateCandidate[maxLatency] = -1;
  const singleFrameWindows = {
    onset: { start: 0, end: 1 },
    noise: { start: 0, end: 1 },
    tail: { start: 0, end: 1 }
  };
  const maxLatencyResult = compareSpeechProxy({
    reference: maxRateReference,
    candidate: maxRateCandidate,
    sampleRate: 192000,
    referenceLatency: maxLatency,
    candidateLatency: maxLatency,
    windows: singleFrameWindows
  });
  assert.equal(maxLatencyResult.ok, true);
  assert.equal(maxLatencyResult.frames, 1);
  assert.equal(maxLatencyResult.windows.onset.referenceEnergy, 1);
  assert.equal(maxLatencyResult.windows.onset.retention, 1);
  assert.equal(maxLatencyResult.windows.onset.changeDb, 0);
  expectRejected(compareSpeechProxy({
    reference: maxRateReference,
    candidate: maxRateCandidate,
    sampleRate: 192000,
    referenceLatency: maxLatency + 1,
    windows: singleFrameWindows
  }), 'invalidLatency');

  const maxFrames = SPEECH_PROXY_LIMITS.maxDurationSeconds * 8000;
  const maxReference = new Float64Array(maxFrames);
  const maxCandidate = new Float64Array(maxFrames);
  const tailValues = [0.2, 0.3, 0.4];
  for (let i = 0; i < tailValues.length; ++i) {
    maxReference[maxFrames - tailValues.length + i] = tailValues[i];
    maxCandidate[maxFrames - tailValues.length + i] = tailValues[i];
  }
  const maxDurationResult = compareSpeechProxy({
    reference: maxReference,
    candidate: maxCandidate,
    sampleRate: 8000,
    windows: {
      onset: { start: maxFrames - 3, end: maxFrames - 2 },
      noise: { start: maxFrames - 2, end: maxFrames - 1 },
      tail: { start: maxFrames - 1, end: maxFrames }
    }
  });
  assert.equal(maxDurationResult.ok, true);
  assert.equal(maxDurationResult.frames, maxFrames);
  assert.equal(maxDurationResult.windows.tail.frames, 1);
  assert.equal(maxDurationResult.windows.tail.retention, 1);
  expectRejected(compareSpeechProxy({
    reference: new Float64Array(maxFrames + 1),
    candidate: maxCandidate,
    sampleRate: 8000,
    windows: singleFrameWindows
  }), 'waveformTooLong');
});

test('accepts amplitude boundaries and exact equality', () => {
  const reference = [-1, 0.5, 1];
  const candidate = [-1, 0.5, 1];
  const result = compareSpeechProxy({
    reference,
    candidate,
    sampleRate: SAMPLE_RATE,
    windows: {
      onset: { start: 0, end: 1 },
      noise: { start: 1, end: 2 },
      tail: { start: 2, end: 3 }
    }
  });
  assert.equal(result.ok, true);
  for (const name of ['onset', 'noise', 'tail']) {
    assert.equal(result.windows[name].retention, 1);
    assert.equal(result.windows[name].changeDb, 0);
  }
});

test('rejects non-finite samples and samples outside the normalized range', () => {
  const waveform = [0.1, 0.2, 0.3];
  const windows = {
    onset: { start: 0, end: 1 },
    noise: { start: 1, end: 2 },
    tail: { start: 2, end: 3 }
  };
  for (const bad of [Number.NaN, Infinity, -Infinity, '0.1', null]) {
    const reference = [...waveform];
    reference[1] = bad;
    for (const result of [
      alignSpeechProxy(reference, waveform),
      compareSpeechProxy({ reference, candidate: waveform, windows })
    ]) expectRejected(result, 'nonFiniteSample');
    const candidate = [...waveform];
    candidate[2] = bad;
    expectRejected(compareSpeechProxy({ reference: waveform, candidate, windows }), 'nonFiniteSample');
  }
  for (const bad of [1.000001, -1.000001]) {
    const candidate = [...waveform];
    candidate[0] = bad;
    expectRejected(compareSpeechProxy({ reference: waveform, candidate, windows }), 'sampleOutOfRange');
  }
  // Even trimmed-off prefixes and tails must contain only valid normalized samples.
  expectRejected(alignSpeechProxy([0, Number.NaN, 0.1], [0.1], {
    referenceLatency: 2
  }), 'nonFiniteSample');
});

test('rejects invalid sample rates, latencies and options at their bounds', () => {
  const waveform = [0.1, 0.2, 0.3];
  for (const sampleRate of [7999, 192001, 48000.5, '48000', NaN])
    expectRejected(alignSpeechProxy(waveform, waveform, { sampleRate }), 'invalidSampleRate');
  assert.equal(alignSpeechProxy(waveform, waveform, { sampleRate: 8000 }).ok, true);
  assert.equal(alignSpeechProxy(waveform, waveform, { sampleRate: 192000 }).ok, true);

  for (const latency of [-1, 1.5, 48001, Infinity, '0'])
    expectRejected(alignSpeechProxy(waveform, waveform, {
      sampleRate: 48000,
      referenceLatency: latency
    }), 'invalidLatency');
  for (const latency of [-1, 1.5, 48001])
    expectRejected(compareSpeechProxy({
      reference: waveform,
      candidate: waveform,
      sampleRate: 48000,
      candidateLatency: latency,
      windows: {
        onset: { start: 0, end: 1 },
        noise: { start: 1, end: 2 },
        tail: { start: 2, end: 3 }
      }
    }), 'invalidLatency');

  const boundary = alignSpeechProxy(
    new Float64Array(8001).fill(0.1),
    new Float64Array(8001).fill(0.1),
    { sampleRate: 8000, referenceLatency: 8000 }
  );
  assert.equal(boundary.ok, true);
  assert.equal(boundary.frames, 1);

  expectRejected(alignSpeechProxy(waveform, waveform, { extra: true }), 'invalidOptions');
  expectRejected(compareSpeechProxy({
    reference: waveform,
    candidate: waveform,
    sampleRate: SAMPLE_RATE,
    windows: {
      onset: { start: 0, end: 1 },
      noise: { start: 1, end: 2 },
      tail: { start: 2, end: 3 }
    },
    extra: true
  }), 'invalidOptions');
  expectRejected(compareSpeechProxy(), 'invalidOptions');
  expectRejected(compareSpeechProxy(null), 'invalidOptions');
  expectRejected(alignSpeechProxy(waveform, waveform, null), 'invalidOptions');
});

test('rejects insufficient data, bad window boundaries and overly long waveforms', () => {
  const windows = {
    onset: { start: 0, end: 1 },
    noise: { start: 1, end: 2 },
    tail: { start: 2, end: 3 }
  };
  expectRejected(alignSpeechProxy([], [0.1]), 'insufficientFrames');
  expectRejected(alignSpeechProxy([0.1], null), 'invalidWaveform');
  expectRejected(alignSpeechProxy([0.1], { 0: 0.1, length: 1 }), 'invalidWaveform');
  expectRejected(alignSpeechProxy([0.1], DataView ? new DataView(new ArrayBuffer(8)) : []), 'invalidWaveform');
  expectRejected(alignSpeechProxy([0.1, 0.2], [0.1], {
    referenceLatency: 2
  }), 'insufficientFrames');
  expectRejected(alignSpeechProxy([0.1], [0.1], {
    candidateLatency: 1
  }), 'insufficientFrames');

  const waveform = [0.1, 0.2, 0.3];
  for (const badWindows of [
    undefined,
    null,
    [],
    { onset: { start: 0, end: 1 }, noise: { start: 1, end: 2 } },
    { onset: { start: 0, end: 1 }, noise: { start: 1, end: 2 }, tail: { start: 2, end: 3 }, other: { start: 0, end: 1 } },
    { onset: { start: 0, end: 1 }, noise: { start: 1, end: 2 }, tail: { start: 0, end: 3, label: 'x' } }
  ]) expectRejected(compareSpeechProxy({
    reference: waveform,
    candidate: waveform,
    sampleRate: SAMPLE_RATE,
    windows: badWindows
  }), 'invalidWindows');

  for (const badWindow of [
    { start: -1, end: 1 },
    { start: 0, end: 0 },
    { start: 2, end: 1 },
    { start: 0, end: 4 },
    { start: 0.5, end: 1 },
    { start: 0, end: 1.5 },
    { start: 0 }
  ]) expectRejected(compareSpeechProxy({
    reference: waveform,
    candidate: waveform,
    sampleRate: SAMPLE_RATE,
    windows: { ...windows, tail: badWindow }
  }), badWindow.start < 0 || badWindow.end > waveform.length ||
      badWindow.end <= badWindow.start
    ? 'windowOutOfRange' : 'invalidWindows');

  const maxFrames = SPEECH_PROXY_LIMITS.maxDurationSeconds * 8000;
  expectRejected(alignSpeechProxy(
    new Float64Array(maxFrames + 1),
    new Float64Array(1),
    { sampleRate: 8000 }
  ), 'waveformTooLong');
});

test('marks candidate-silent windows with retention zero and null dB', () => {
  const windows = {
    onset: { start: 0, end: 2 },
    noise: { start: 2, end: 4 },
    tail: { start: 4, end: 6 }
  };
  const reference = [0.4, 0.5, 0.2, 0.1, 0.3, 0.6];
  const swallowed = [0, 0, 0.2, 0.1, 0, 0];
  const result = compareSpeechProxy({
    reference,
    candidate: swallowed,
    sampleRate: SAMPLE_RATE,
    windows
  });
  assert.equal(result.ok, true);
  assert.equal(result.windows.onset.silent, true);
  assert.equal(result.windows.onset.retention, 0);
  assert.equal(result.windows.onset.candidateEnergy, 0);
  assert.equal(result.windows.onset.candidateRmsDb, null);
  assert.equal(result.windows.onset.changeDb, null);
  close(result.windows.onset.referenceEnergy, energy([0.4, 0.5]), 'onset referenceEnergy');
  close(result.windows.onset.referenceRmsDb, 10 * Math.log10(energy([0.4, 0.5]) / 2), 'onset referenceRmsDb');
  assert.equal(Object.isFrozen(result.windows.onset), true);

  // Swallowed tail is reported without rejecting the other windows.
  assert.equal(result.windows.tail.silent, true);
  assert.equal(result.windows.tail.retention, 0);
  assert.equal(result.windows.tail.candidateRmsDb, null);
  assert.equal(result.windows.tail.changeDb, null);
  close(result.windows.tail.referenceEnergy, energy([0.3, 0.6]), 'tail referenceEnergy');

  // A non-silent window keeps its finite metrics beside silent windows.
  assert.equal(result.windows.noise.silent, false);
  assert.equal(result.windows.noise.retention, 1);
  assert.equal(result.windows.noise.changeDb, 0);
  assert.equal(result.windows.noise.candidateRmsDb, result.windows.noise.referenceRmsDb);
  assert.equal(result.windows.noise.referenceRmsDb, 10 * Math.log10(energy([0.2, 0.1]) / 2));
});

test('reports zeroed noise without Infinity or fake dB values', () => {
  const windows = {
    onset: { start: 0, end: 1 },
    noise: { start: 1, end: 2 },
    tail: { start: 2, end: 3 }
  };
  const reference = [0.2, 0.1, 0.4];
  const candidate = [0.4, 0, 0.8];
  const result = compareSpeechProxy({
    reference,
    candidate,
    sampleRate: SAMPLE_RATE,
    windows
  });
  assert.equal(result.ok, true);
  const noise = result.windows.noise;
  assert.equal(noise.silent, true);
  close(noise.referenceEnergy, 0.01, 'noise referenceEnergy');
  assert.equal(noise.candidateEnergy, 0);
  assert.equal(noise.retention, 0);
  assert.equal(noise.candidateRmsDb, null);
  assert.equal(noise.changeDb, null);
  close(noise.referenceRmsDb, 10 * Math.log10(0.01), 'noise referenceRmsDb');
  assert.equal(Number.isFinite(noise.referenceRmsDb), true);
  assert.notEqual(noise.changeDb, -Infinity);
  assert.equal(result.windows.onset.retention, 4);
  assert.equal(result.windows.tail.retention, 4);
});

test('rejects silent reference windows and non-finite derived ratios', () => {
  const windows = {
    onset: { start: 0, end: 1 },
    noise: { start: 1, end: 2 },
    tail: { start: 2, end: 3 }
  };
  const base = [0.1, 0.2, 0.3];
  for (const candidate of [base, [0, 0.2, 0.3], [0, 0, 0]]) {
    const result = compareSpeechProxy({
      reference: [0, 0.2, 0.3],
      candidate,
      sampleRate: SAMPLE_RATE,
      windows
    });
    expectRejected(result, 'silentWindow');
    assert.match(result.rejected[0].detail, /reference/i);
    assert.match(result.rejected[0].detail, /undefined|zero/i);
  }

  // A tiny positive reference energy can make candidate/reference overflow.
  // Reject the non-finite ratio instead of returning Infinity.
  expectRejected(compareSpeechProxy({
    reference: [1e-160, 0.2, 0.3],
    candidate: [1, 0.2, 0.3],
    sampleRate: SAMPLE_RATE,
    windows
  }), 'nonFiniteMetric');
});
