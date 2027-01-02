// SPDX-License-Identifier: AGPL-3.0-only
// Offline synthetic speech-proxy metrics only. These are window energy ratios
// over provided waveforms: they do not read devices or sessions, and they make
// no claim about perceived listening quality or real noise reduction.

export const SPEECH_PROXY_LIMITS = Object.freeze({
  minSampleRate: 8000,
  maxSampleRate: 192000,
  maxAlignmentSeconds: 1,
  maxDurationSeconds: 60,
  minAmplitude: -1,
  maxAmplitude: 1
});
export const SPEECH_PROXY_WINDOW_NAMES = Object.freeze(['onset', 'tail', 'noise']);
const ALIGN_OPTION_KEYS = new Set(['sampleRate', 'referenceLatency', 'candidateLatency']);
const COMPARE_OPTION_KEYS = new Set(['reference', 'candidate', 'sampleRate', 'referenceLatency', 'candidateLatency', 'windows']);
const WINDOW_KEYS = new Set(['start', 'end']);

function reject(code, detail) {
  return Object.freeze({
    ok: false,
    rejected: Object.freeze([Object.freeze({ code, detail })])
  });
}

function isPlainObject(value) {
  if (!value || typeof value !== 'object') return false;
  const proto = Object.getPrototypeOf(value);
  return proto === Object.prototype || proto === null;
}

function isIntegerInRange(value, min, max) {
  return Number.isInteger(value) && value >= min && value <= max;
}

function checkOptions(options, allowed) {
  if (!isPlainObject(options)) return 'Options must be a plain object';
  for (const key of Object.keys(options))
    if (!allowed.has(key)) return `Unknown option: ${key}`;
  return null;
}

function validateSampleRate(sampleRate) {
  if (!isIntegerInRange(sampleRate,
    SPEECH_PROXY_LIMITS.minSampleRate, SPEECH_PROXY_LIMITS.maxSampleRate))
    return reject('invalidSampleRate',
      `Sample rate must be an integer from ${SPEECH_PROXY_LIMITS.minSampleRate} to ${SPEECH_PROXY_LIMITS.maxSampleRate}`);
  return null;
}

function validateWaveform(samples, label, maxFrames) {
  if (!Array.isArray(samples) && !(ArrayBuffer.isView(samples) && !(samples instanceof DataView)))
    return reject('invalidWaveform', `${label} must be an array or numeric typed array`);
  if (samples.length < 1)
    return reject('insufficientFrames', `${label} must contain at least one frame`);
  if (samples.length > maxFrames)
    return reject('waveformTooLong',
      `${label} exceeds the ${SPEECH_PROXY_LIMITS.maxDurationSeconds} s synthetic limit`);
  for (let i = 0; i < samples.length; ++i) {
    const sample = readSample(samples, i, label);
    if (sample.error) return sample.error;
  }
  return null;
}

function readSample(samples, index, label) {
  const value = samples[index];
  if (typeof value !== 'number' || !Number.isFinite(value))
    return { error: reject('nonFiniteSample', `${label} sample ${index} is not a finite number`) };
  if (value < SPEECH_PROXY_LIMITS.minAmplitude || value > SPEECH_PROXY_LIMITS.maxAmplitude)
    return { error: reject('sampleOutOfRange',
      `${label} sample ${index} is outside ${SPEECH_PROXY_LIMITS.minAmplitude}..${SPEECH_PROXY_LIMITS.maxAmplitude}`) };
  return { value };
}

function validateLatency(value, sampleRate, label) {
  const max = sampleRate * SPEECH_PROXY_LIMITS.maxAlignmentSeconds;
  if (!isIntegerInRange(value, 0, max))
    return reject('invalidLatency', `${label} latency must be an integer from 0 to ${max} frames`);
  return null;
}

// Resolve common bounds over validated source arrays; copy only when owned arrays are required.
function resolveAlignedSpan(reference, candidate, sampleRate, referenceLatency, candidateLatency) {
  if (referenceLatency >= reference.length || candidateLatency >= candidate.length)
    return reject('insufficientFrames', 'Declared latency leaves no comparable frames');
  const refRemaining = reference.length - referenceLatency;
  const candRemaining = candidate.length - candidateLatency;
  const frames = Math.min(refRemaining, candRemaining);
  if (frames < 1)
    return reject('insufficientFrames', 'No equal-length aligned frames remain');
  return Object.freeze({
    ok: true,
    sampleRate,
    frames,
    referenceLatency,
    candidateLatency,
    trimmedReference: refRemaining - frames,
    trimmedCandidate: candRemaining - frames,
    reference,
    candidate
  });
}

function validateAlignment(reference, candidate, options) {
  const optionError = checkOptions(options, ALIGN_OPTION_KEYS);
  if (optionError) return reject('invalidOptions', optionError);
  const sampleRate = options.sampleRate ?? 48000;
  const badRate = validateSampleRate(sampleRate);
  if (badRate) return badRate;
  const referenceLatency = options.referenceLatency ?? 0;
  const candidateLatency = options.candidateLatency ?? 0;
  const badReferenceLatency = validateLatency(referenceLatency, sampleRate, 'Reference');
  if (badReferenceLatency) return badReferenceLatency;
  const badCandidateLatency = validateLatency(candidateLatency, sampleRate, 'Candidate');
  if (badCandidateLatency) return badCandidateLatency;
  const maxFrames = sampleRate * SPEECH_PROXY_LIMITS.maxDurationSeconds;
  const badReference = validateWaveform(reference, 'reference', maxFrames);
  if (badReference) return badReference;
  const badCandidate = validateWaveform(candidate, 'candidate', maxFrames);
  if (badCandidate) return badCandidate;
  return resolveAlignedSpan(reference, candidate, sampleRate, referenceLatency, candidateLatency);
}

// Validate, drop declared processing prefixes, and trim the two waveforms to the
// same common interval. No correlation search or hidden resampling is applied.
export function alignSpeechProxy(reference, candidate, options = {}) {
  const span = validateAlignment(reference, candidate, options);
  if (!span.ok) return span;
  const alignedReference = new Float64Array(span.frames);
  const alignedCandidate = new Float64Array(span.frames);
  for (let i = 0; i < span.frames; ++i) {
    alignedReference[i] = span.reference[span.referenceLatency + i];
    alignedCandidate[i] = span.candidate[span.candidateLatency + i];
  }
  return Object.freeze({
    ok: true,
    sampleRate: span.sampleRate,
    frames: span.frames,
    referenceLatency: span.referenceLatency,
    candidateLatency: span.candidateLatency,
    trimmedReference: span.trimmedReference,
    trimmedCandidate: span.trimmedCandidate,
    reference: alignedReference,
    candidate: alignedCandidate
  });
}

function validateWindow(window, name, frames) {
  if (!isPlainObject(window)) return reject('invalidWindows', `${name} window must be a plain object`);
  for (const key of Object.keys(window))
    if (!WINDOW_KEYS.has(key)) return reject('invalidWindows', `${name} window has unknown field: ${key}`);
  if (!Number.isInteger(window.start) || !Number.isInteger(window.end))
    return reject('invalidWindows', `${name} window start and end must be integers`);
  if (window.start < 0 || window.end <= window.start || window.end > frames)
    return reject('windowOutOfRange',
      `${name} window must satisfy 0 <= start < end <= ${frames}`);
  return null;
}

function logDbOrNull(ratio) {
  if (!(ratio > 0)) return null;
  const db = 10 * Math.log10(ratio);
  return Number.isFinite(db) ? db : null;
}

function measureWindow(reference, candidate, referenceLatency, candidateLatency, start, end) {
  const frames = end - start;
  let referenceEnergy = 0, candidateEnergy = 0;
  for (let i = start; i < end; ++i) {
    const referenceSample = reference[referenceLatency + i];
    const candidateSample = candidate[candidateLatency + i];
    referenceEnergy += referenceSample * referenceSample;
    candidateEnergy += candidateSample * candidateSample;
  }
  if (referenceEnergy <= 0)
    return reject('silentWindow', 'Reference window has zero energy; retention is undefined');
  const silent = candidateEnergy === 0;
  const referenceRmsDb = logDbOrNull(referenceEnergy / frames);
  const candidateRmsDb = logDbOrNull(candidateEnergy / frames);
  const retention = silent ? 0 : candidateEnergy / referenceEnergy;
  const changeDb = logDbOrNull(retention);
  const metrics = {
    frames,
    silent,
    referenceEnergy,
    candidateEnergy,
    referenceRmsDb,
    candidateRmsDb,
    retention,
    changeDb
  };
  for (const [key, value] of Object.entries(metrics))
    if (typeof value === 'number' && !Number.isFinite(value))
      return reject('nonFiniteMetric', `${key} is not finite`);
  return Object.freeze(metrics);
}

// Compare onset, tail and noise windows after aligning equal-length spans.
// Windows use zero-based frame bounds [start, end) relative to the aligned span.
export function compareSpeechProxy(options) {
  const optionError = checkOptions(options, COMPARE_OPTION_KEYS);
  if (optionError) return reject('invalidOptions', optionError);
  if (!options || !('reference' in options) || !('candidate' in options))
    return reject('invalidOptions', 'reference and candidate waveforms are required');
  const span = validateAlignment(options.reference, options.candidate, {
    sampleRate: options.sampleRate ?? 48000,
    referenceLatency: options.referenceLatency ?? 0,
    candidateLatency: options.candidateLatency ?? 0
  });
  if (!span.ok) return span;
  const windows = options.windows;
  if (!isPlainObject(windows))
    return reject('invalidWindows', 'windows must define onset, tail and noise spans');
  const names = Object.keys(windows);
  if (names.length !== SPEECH_PROXY_WINDOW_NAMES.length ||
      !SPEECH_PROXY_WINDOW_NAMES.every(name => Object.hasOwn(windows, name)))
    return reject('invalidWindows', 'windows must contain exactly onset, tail and noise');
  const measured = {};
  for (const name of SPEECH_PROXY_WINDOW_NAMES) {
    const window = windows[name];
    const badWindow = validateWindow(window, name, span.frames);
    if (badWindow) return badWindow;
    const reading = measureWindow(
      span.reference,
      span.candidate,
      span.referenceLatency,
      span.candidateLatency,
      window.start,
      window.end
    );
    if (reading.ok === false) return reading;
    measured[name] = Object.freeze({ start: window.start, end: window.end, ...reading });
  }
  return Object.freeze({
    ok: true,
    sampleRate: span.sampleRate,
    frames: span.frames,
    referenceLatency: span.referenceLatency,
    candidateLatency: span.candidateLatency,
    trimmedReference: span.trimmedReference,
    trimmedCandidate: span.trimmedCandidate,
    windows: Object.freeze(measured)
  });
}
