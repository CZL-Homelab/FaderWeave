// SPDX-License-Identifier: AGPL-3.0-only
// Offline synthetic speech-proxy batch comparison only. Candidates are compared
// against one reference with the existing window metrics. Results preserve input
// order, summarize per-window medians, and make no listening-quality ranking.

import {
  SPEECH_PROXY_WINDOW_NAMES,
  compareSpeechProxy
} from './audition-metrics.mjs';

export const SPEECH_PROXY_BATCH_LIMITS = Object.freeze({
  maxCandidates: 64,
  maxLabelLength: 64,
  // Aggregate (reference.length + candidate.length) sample work across all candidates.
  maxTotalSamples: 64 * 1024 * 1024
});
const BATCH_OPTION_KEYS = new Set([
  'reference',
  'candidates',
  'sampleRate',
  'referenceLatency',
  'candidateLatency',
  'windows'
]);
const CANDIDATE_KEYS = new Set(['label', 'candidate', 'candidateLatency']);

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

function validateBatch(options) {
  if (!isPlainObject(options))
    return { error: reject('invalidOptions', 'Options must be a plain object') };
  for (const key of Object.keys(options))
    if (!BATCH_OPTION_KEYS.has(key))
      return { error: reject('invalidOptions', `Unknown option: ${key}`) };
  if (!Object.hasOwn(options, 'reference') ||
      !Object.hasOwn(options, 'candidates') ||
      !Object.hasOwn(options, 'windows'))
    return { error: reject('invalidOptions', 'reference, candidates and windows are required') };
  if (!Array.isArray(options.candidates) || options.candidates.length === 0)
    return { error: reject('invalidCandidates', 'candidates must be a non-empty array') };
  if (options.candidates.length > SPEECH_PROXY_BATCH_LIMITS.maxCandidates)
    return {
      error: reject('tooManyCandidates',
        `candidates exceeds the limit of ${SPEECH_PROXY_BATCH_LIMITS.maxCandidates}`)
    };

  const entries = [];
  for (let index = 0; index < options.candidates.length; ++index) {
    const entry = options.candidates[index];
    if (!isPlainObject(entry))
      return { error: reject('invalidCandidates', `Candidate ${index} must be a plain object`) };
    for (const key of Object.keys(entry))
      if (!CANDIDATE_KEYS.has(key))
        return { error: reject('invalidCandidates', `Candidate ${index} has unknown field: ${key}`) };
    if (!Object.hasOwn(entry, 'candidate'))
      return {
        error: reject('invalidCandidates',
          `Candidate ${index} must include a candidate waveform`)
      };
    const hasLabel = Object.hasOwn(entry, 'label') && entry.label !== undefined;
    const label = hasLabel ? entry.label : null;
    if (hasLabel &&
        (typeof label !== 'string' || label.length < 1 ||
         label.length > SPEECH_PROXY_BATCH_LIMITS.maxLabelLength))
      return {
        error: reject('invalidCandidates',
          `Candidate ${index} label must be a non-empty string up to ${SPEECH_PROXY_BATCH_LIMITS.maxLabelLength} characters`)
      };
    entries.push({
      index,
      label,
      candidate: entry.candidate,
      candidateLatency: entry.candidateLatency
    });
  }
  return { entries };
}

function waveformLength(value) {
  if (!Array.isArray(value) &&
      !(ArrayBuffer.isView(value) && !(value instanceof DataView)))
    return 0;
  const length = value.length;
  if (!Number.isSafeInteger(length) || length < 0) return 0;
  return Math.min(length, SPEECH_PROXY_BATCH_LIMITS.maxTotalSamples + 1);
}

function validateBatchWork(options, entries) {
  const limit = SPEECH_PROXY_BATCH_LIMITS.maxTotalSamples;
  const referenceLength = waveformLength(options.reference);
  let total = 0;
  for (const entry of entries) {
    const candidateLength = waveformLength(entry.candidate);
    const pairLength = referenceLength + candidateLength;
    if (!Number.isSafeInteger(pairLength) || pairLength > limit - total)
      return reject('batchWorkLimit',
        `Aggregate speech-proxy sample work exceeds the limit of ${limit}`);
    total += pairLength;
  }
  return null;
}

function median(values) {
  if (values.length === 0) return null;
  const sorted = [...values].sort((a, b) => a - b);
  const middle = sorted.length >> 1;
  if (sorted.length % 2 === 1) return sorted[middle];
  const lower = sorted[middle - 1];
  const upper = sorted[middle];
  const sum = lower + upper;
  return Number.isFinite(sum) ? sum / 2 : lower / 2 + upper / 2;
}

function summarizeWindow(name, candidateResults) {
  const retentions = [];
  const changeDbs = [];
  let silentCount = 0;
  const invalidReasons = [];
  for (const result of candidateResults) {
    if (!result.ok) {
      const rejected = result.rejected[0];
      invalidReasons.push(Object.freeze({
        index: result.index,
        label: result.label,
        code: rejected.code,
        detail: rejected.detail
      }));
      continue;
    }
    const reading = result.windows[name];
    // Candidate-silent windows are valid zero-retention readings, not missing data.
    retentions.push(reading.retention);
    if (reading.silent) silentCount += 1;
    else changeDbs.push(reading.changeDb);
  }
  const validCount = retentions.length;
  return Object.freeze({
    validCount,
    silentCount,
    nonSilentCount: changeDbs.length,
    invalidCount: invalidReasons.length,
    median: Object.freeze({
      retention: median(retentions),
      // Silent candidates have no finite dB value; their count stays separate.
      changeDb: median(changeDbs)
    }),
    invalidReasons: Object.freeze(invalidReasons)
  });
}

function summarizeCoverage(candidateResults) {
  let validCount = 0;
  for (const result of candidateResults)
    if (result.ok) validCount += 1;
  const totalCount = candidateResults.length;
  const invalidCount = totalCount - validCount;
  return Object.freeze({
    totalCount,
    validCount,
    invalidCount,
    // Silent candidates are valid zero-retention readings, not invalid data.
    hasComparableCandidates: validCount > 0,
    allInvalid: invalidCount === totalCount
  });
}

// Compare the same reference against every candidate in input order.
// Structural batch errors reject the call. Per-candidate failures are reported
// as invalid reasons and excluded from that window's counts and medians.
// Coverage reports result availability only; metrics are not a listening ranking.
export function compareSpeechProxyBatch(options) {
  const checked = validateBatch(options);
  if (checked.error) return checked.error;
  const workError = validateBatchWork(options, checked.entries);
  if (workError) return workError;
  const shared = {
    reference: options.reference,
    sampleRate: options.sampleRate ?? 48000,
    referenceLatency: options.referenceLatency ?? 0,
    candidateLatency: options.candidateLatency ?? 0,
    windows: options.windows
  };
  const candidateResults = checked.entries.map(entry => {
    const comparison = compareSpeechProxy({
      reference: shared.reference,
      candidate: entry.candidate,
      sampleRate: shared.sampleRate,
      referenceLatency: shared.referenceLatency,
      candidateLatency: entry.candidateLatency ?? shared.candidateLatency,
      windows: shared.windows
    });
    if (!comparison.ok) {
      return Object.freeze({
        index: entry.index,
        label: entry.label,
        ok: false,
        rejected: comparison.rejected
      });
    }
    return Object.freeze({
      index: entry.index,
      label: entry.label,
      ok: true,
      sampleRate: comparison.sampleRate,
      frames: comparison.frames,
      referenceLatency: comparison.referenceLatency,
      candidateLatency: comparison.candidateLatency,
      trimmedReference: comparison.trimmedReference,
      trimmedCandidate: comparison.trimmedCandidate,
      windows: comparison.windows
    });
  });
  const windows = {};
  for (const name of SPEECH_PROXY_WINDOW_NAMES)
    windows[name] = summarizeWindow(name, candidateResults);
  return Object.freeze({
    ok: true,
    candidates: Object.freeze(candidateResults),
    windows: Object.freeze(windows),
    coverage: summarizeCoverage(candidateResults)
  });
}
