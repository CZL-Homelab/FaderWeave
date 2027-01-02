// SPDX-License-Identifier: AGPL-3.0-only
// Read-only diagnostic review of an explicit multitrack stem selection
// against the current local Studio run. This module mirrors the native take
// gate's fixed 1..3 Programme/Host/Guest identities only. It never maps an
// arbitrary bus to a formal track kind, opens no file or device, reads no
// path or device target into its result, calls no host, and does not
// authorize recording.
//
// Studio's `revision` increments only when sendMix posts a mix plan. A queued
// requestAnimationFrame (Studio's `queued`) may still hold an unflushed plan,
// and a live hardware swap is not itself a revision bump. The revision is
// therefore not an independent security identity. Each issued review object
// is bound in a private in-memory WeakMap to the opaque output targets that
// were actually validated for its ordered selection; this proof is never
// exposed in the result, JSON or persistent storage. A recheck requires the
// original frozen review object and the same current run, revision, ordered
// selection and exact targets, so clones, lookalikes, stale reviews and
// same-bus target swaps fail closed. A trusted owner must still flush pending
// work and confirm the actual device/routing state before any later decision;
// the recheck stays diagnostic and is never final recording authorization.
import { validateGraph } from '../../packages/routes/workflow.mjs';

export const STEM_SELECTION_ROLES = Object.freeze(['Programme', 'Host', 'Guest']);
export const MAX_STEM_SELECTION = STEM_SELECTION_ROLES.length;

const roles = new Set(STEM_SELECTION_ROLES);
// Private in-memory proof from the exact issued frozen review object to its
// ordered opaque output targets. It is never attached to results or serialized.
const reviewProofs = new WeakMap();
const plain = value => !!value && typeof value === 'object' && !Array.isArray(value);
// An explicitly supplied idle runtime field may use any of Studio's actual
// representations, but an omitted or malformed field is not confirmed idle.
const idle = value => value === '' || value === false || value === null;
// Studio clears its coalesced sendMix handle to null after flushing. Missing
// queued state is not proof that all plans were flushed; a scheduled frame ID
// or any other value fails closed.
const flushed = value => value === false || value === null;
const positiveSafeInteger = value => Number.isSafeInteger(value) && value > 0;
const revisionCounter = value => Number.isSafeInteger(value) && value >= 0;
// Mirrors validTarget() in studio.mjs for an output bus. Recording requires a
// bound output; empty, input, application and loopback keys are not outputs.
const outputTarget = value => typeof value === 'string' && /^o:[a-f0-9]{64}$/.test(value);

function unavailable(list, id) {
  if (!(list instanceof Set) && !Array.isArray(list)) throw Error('Unsupported unavailable state');
  for (const entry of list) if (typeof entry !== 'string' || !entry) throw Error('Invalid unavailable entry');
  return list instanceof Set ? list.has(id) : list.includes(id);
}

function validReview(review) {
  if (!plain(review)) return false;
  const keys = Object.keys(review);
  if (keys.length !== 3 || !Object.hasOwn(review, 'run') ||
      !Object.hasOwn(review, 'revision') || !Object.hasOwn(review, 'tracks')) return false;
  if (!positiveSafeInteger(review.run) || !revisionCounter(review.revision)) return false;
  if (!Array.isArray(review.tracks) || review.tracks.length < 1 ||
      review.tracks.length > MAX_STEM_SELECTION) return false;
  const selectedRoles = new Set(), selectedBuses = new Set();
  for (const track of review.tracks) {
    if (!plain(track)) return false;
    const trackKeys = Object.keys(track);
    if (trackKeys.length !== 2 || !Object.hasOwn(track, 'role') ||
        !Object.hasOwn(track, 'busId')) return false;
    if (!roles.has(track.role) || typeof track.busId !== 'string' || !track.busId) return false;
    if (selectedRoles.has(track.role) || selectedBuses.has(track.busId)) return false;
    selectedRoles.add(track.role);
    selectedBuses.add(track.busId);
  }
  return true;
}

// Input: { mix, runtime, run, revision, selection }.
//   selection: explicit [{role, busId}] with 1..3 unique roles and buses.
//   runtime:   {local, run, revision, phase, remote, live, switching, take,
//               queued, unavailable}.
//   run/revision are the requested identity and must match runtime exactly;
//   revision is Studio's current non-negative safe integer sendMix counter.
// Returns null on any failure or when validation cannot be completed.
// On success returns a deeply frozen { run, revision, tracks } copy in the
// caller's selection order, with no device target or path, and privately
// binds that exact object in a WeakMap to its selected opaque targets.
function buildReview(input) {
  try {
    if (!plain(input)) return null;
    const { mix, runtime, run, revision, selection } = input;
    if (!Object.hasOwn(input, 'run') || !Object.hasOwn(input, 'revision') ||
        !Object.hasOwn(input, 'selection')) return null;
    if (!plain(mix) || !Array.isArray(mix.inputs) || !Array.isArray(mix.buses) || !plain(mix.racks)) return null;
    if (!plain(runtime) || runtime.local !== true ||
        !positiveSafeInteger(run) || !Object.hasOwn(runtime, 'run') || runtime.run !== run ||
        !revisionCounter(revision) || !Object.hasOwn(runtime, 'revision') || runtime.revision !== revision ||
        runtime.phase !== 'running' ||
        runtime.remote !== false || runtime.live !== false ||
        !Object.hasOwn(runtime, 'switching') || !idle(runtime.switching) ||
        !Object.hasOwn(runtime, 'take') || !idle(runtime.take) ||
        !Object.hasOwn(runtime, 'queued') || !flushed(runtime.queued) ||
        !Object.hasOwn(runtime, 'unavailable')) return null;
    if (!Array.isArray(selection) || selection.length < 1 || selection.length > MAX_STEM_SELECTION) return null;

    const selectedRoles = new Set(), selectedBuses = new Set(), selectedTargets = new Set();
    const tracks = [], targets = [];
    for (const item of selection) {
      if (!plain(item)) return null;
      const keys = Object.keys(item);
      if (keys.length !== 2 || !Object.hasOwn(item, 'role') || !Object.hasOwn(item, 'busId')) return null;
      const { role, busId } = item;
      if (!roles.has(role) || typeof busId !== 'string' || !busId) return null;
      if (selectedRoles.has(role) || selectedBuses.has(busId)) return null;

      let bus;
      let count = 0;
      for (const candidate of mix.buses) {
        if (candidate?.id !== busId) continue;
        bus = candidate;
        count++;
      }
      if (count !== 1 || !outputTarget(bus.target)) return null;
      if (selectedTargets.has(bus.target) ||
          mix.buses.some(candidate => candidate !== bus && candidate?.target === bus.target)) return null;
      const loopbackKey = bus.target.slice(2);
      if (mix.inputs.some(candidate => candidate?.target === 'l:' + loopbackKey)) return null;
      if (unavailable(runtime.unavailable, busId)) return null;
      if (!Object.hasOwn(mix.racks, busId)) return null;
      const rack = mix.racks[busId];
      if (!plain(rack) || !Array.isArray(rack.nodes) || !Array.isArray(rack.links)) return null;
      validateGraph(rack);
      if (!rack.nodes.some(node => node?.id === 'rec' && node.kind === 'recorder')) return null;
      if (!rack.links.some(link => link?.from === 'out' && link.to === 'rec' && link.port === 0)) return null;

      selectedRoles.add(role);
      selectedBuses.add(busId);
      selectedTargets.add(bus.target);
      tracks.push(Object.freeze({ role, busId }));
      targets.push(bus.target);
    }
    return {
      review: Object.freeze({ run, revision, tracks: Object.freeze(tracks) }),
      targets: Object.freeze(targets)
    };
  } catch {
    return null;
  }
}

export function reviewStemSelection(input) {
  const built = buildReview(input);
  if (!built) return null;
  reviewProofs.set(built.review, built.targets);
  return built.review;
}

function recheckArgs(review, input) {
  if (input !== undefined) return [review, input];
  if (!plain(review) || !Object.hasOwn(review, 'review')) return [review, input];
  const { review: prior, ...current } = review;
  return [prior, current];
}

// Diagnostic-only recheck against a fresh snapshot. It requires the exact
// frozen review object issued by reviewStemSelection (verified through the
// private WeakMap identity, not by shape), the current legal run/revision and
// ordered selection, and an exact match for every selected opaque target.
// Clones, forged lookalikes, stale reviews, target swaps even at the same
// revision, changed selections, missing fields or a pending queued plan fail
// closed with null. The proof stays only in module-private memory and never
// appears in results or JSON. This remains a diagnostic and never standalone
// recording authorization; a trusted owner must confirm device state.
export function recheckStemSelection(priorReview, input) {
  try {
    const [review, request] = recheckArgs(priorReview, input);
    if (!validReview(review)) return null;
    if (!Object.isFrozen(review) || !Object.isFrozen(review.tracks) ||
        !review.tracks.every(track => Object.isFrozen(track))) return null;
    const proof = reviewProofs.get(review);
    if (!Array.isArray(proof)) return null;
    const built = buildReview(request);
    if (!built) return null;
    const { review: current, targets } = built;
    if (review.run !== current.run || review.revision !== current.revision) return null;
    if (review.tracks.length !== current.tracks.length ||
        proof.length !== targets.length) return null;
    for (let index = 0; index < current.tracks.length; index++) {
      const prior = review.tracks[index], next = current.tracks[index];
      if (prior.role !== next.role || prior.busId !== next.busId) return null;
      if (proof[index] !== targets[index]) return null;
    }
    reviewProofs.set(current, targets);
    return current;
  } catch {
    return null;
  }
}

export const stemSelectionReview = reviewStemSelection;
export const stemSelectionRecheck = recheckStemSelection;
export const diagnosticStemSelectionRecheck = recheckStemSelection;
