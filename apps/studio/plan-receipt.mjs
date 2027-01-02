// SPDX-License-Identifier: AGPL-3.0-only
// Read-only plan-receipt diagnostic cache. It actively asks the native
// bridge whether the latest posted mix plan was actually applied, so a
// review path never has to trust a JS-posted revision alone.
//
// The cache posts only `{action:'planReceipt', run, revision, query}`
// and never flushes, starts a take or changes audio. `query` is a
// JS-owned bounded sequence (1..PLAN_RECEIPT_QUERY_MAX): every issued
// query is unique, exhaustion fails closed instead of wrapping, and the
// native bridge echoes the number so a response can be matched to the
// one outstanding request. A response is accepted only when its echo,
// run, revision and binding match both the outstanding request and the
// caller's current running state (in use, phase 'running', no queued
// plan, no switching/unavailable port and no hold safety coverage).
// Old, reordered, duplicate, malformed, unknown or otherwise unmatched
// responses never confirm anything: a matching `unknown` withdraws any
// cached receipt, and a matching `pending` un-confirms.
//
// Freshness is re-judged on every read, not only on delivery. `latest`
// and `pending` re-check the live owner identity (run, revision,
// binding) and eligibility each time; a stale cached receipt or
// outstanding request is cleared and never revives when the owner
// returns to the same identity — a new query (and a fresh native
// response) is required. Issuing a new eligible query clears any prior
// confirmation first, so no old `applied` is visible while waiting, and
// a throwing post leaves nothing outstanding or cached. A response
// matching the outstanding query but no longer matching the live owner
// withdraws both slots; responses for other query numbers are ignored
// and cannot pollute the new outstanding request. Confirmation is only
// the native `applied` state for the exact identity; it proves a Mixer
// apply completed, not hardware playback. The mount owner also calls
// `invalidate()` on effective plan events (posted mixes, stop/start,
// hold/hotkey and swap/portStatus admission) so transient safety
// coverage that ends before the next read cannot resurrect a receipt.
export const PLAN_RECEIPT_QUERY_MAX = 2147483647;

const STATES = new Set(['pending', 'applied', 'unknown']);
const FIELDS = new Set(['type', 'run', 'revision', 'state', 'query', 'binding']);
const isSafeInteger = value => Number.isSafeInteger(value);

// A safety-coverage flag is present when it is a non-empty string, a
// positive number, `true`, or a non-empty Set/array. Empty forms and
// an absent (undefined) flag are clear. Any other representation is
// unknown, so it fails closed as
// covered rather than guessing that a safety gate is idle.
function covered(value) {
  if (value === undefined) return false;
  if (value === true) return true;
  if (value === false) return false;
  if (typeof value === 'string') return value.length > 0;
  if (typeof value === 'number') return !Number.isFinite(value) || value > 0;
  if (value instanceof Set) return value.size > 0;
  if (Array.isArray(value)) return value.length > 0;
  return true;
}
const sameIdentity = (a, b) => a && b &&
  a.run === b.run && a.revision === b.revision && a.binding === b.binding;

// Normalise the caller's live owner state, or null when the diagnostic
// must not run: not in use, not running, unknown identity, a plan still
// queued to post, a swap in flight, an unavailable port, or hold safety
// coverage. `binding` is optional and means 0 when absent.
function currentSnapshot(current) {
  let value;
  try { value = current(); } catch { return null; }
  if (!value || typeof value !== 'object' || Array.isArray(value)) return null;
  if (value.inUse !== true || value.phase !== 'running') return null;
  if (!isSafeInteger(value.run) || value.run < 1) return null;
  if (!isSafeInteger(value.revision) || value.revision < 1) return null;
  const binding = value.binding ?? 0;
  if (!isSafeInteger(binding) || binding < 0) return null;
  if (value.queued !== false) return null;
  if (covered(value.switching) || covered(value.unavailable) || covered(value.hold)) return null;
  return { run: value.run, revision: value.revision, binding };
}

export function createPlanReceiptQuery({ post, current, firstQuery = 1 } = {}) {
  if (typeof post !== 'function' || typeof current !== 'function' ||
      !isSafeInteger(firstQuery) || firstQuery < 1 || firstQuery > PLAN_RECEIPT_QUERY_MAX)
    throw new TypeError('planReceipt query needs post, current and a bounded first query');
  let nextQuery = firstQuery;
  let outstanding = null;
  let cached = null;
  function invalidate() { outstanding = null; cached = null; }
  // Re-judge eligibility and identity against the live owner. A
  // snapshot that is missing or safety-covered clears both slots;
  // a valid snapshot clears only the slot whose identity moved on.
  function refresh() {
    const snapshot = currentSnapshot(current);
    if (!snapshot) { invalidate(); return null; }
    if (cached && !sameIdentity(cached, snapshot)) cached = null;
    if (outstanding && !sameIdentity(outstanding, snapshot)) outstanding = null;
    return snapshot;
  }
  function query() {
    const snapshot = currentSnapshot(current);
    if (!snapshot) { invalidate(); return null; }
    if (nextQuery > PLAN_RECEIPT_QUERY_MAX) {
      // Exhausted: fail closed rather than reuse or wrap a sequence.
      invalidate();
      return null;
    }
    // Clear any prior confirmation before posting: while this query is
    // outstanding there is no `applied` receipt to report.
    cached = null;
    const issued = { query: nextQuery++, ...snapshot };
    outstanding = issued;
    try { post({ action: 'planReceipt', run: issued.run, revision: issued.revision, query: issued.query }); }
    catch { outstanding = null; return null; }
    return Object.freeze({ ...issued });
  }
  function receive(data) {
    if (!data || typeof data !== 'object' || Array.isArray(data)) return null;
    const keys = Object.keys(data);
    if ((keys.length !== 5 && keys.length !== 6) || !keys.every(key => FIELDS.has(key)) ||
        data.type !== 'planReceipt' || !['run', 'revision', 'state', 'query'].every(key => Object.hasOwn(data, key)))
      return null;
    const binding = Object.hasOwn(data, 'binding') ? data.binding : 0;
    if (!outstanding || !isSafeInteger(data.query) || data.query < 1 || data.query > PLAN_RECEIPT_QUERY_MAX ||
        data.query !== outstanding.query || !isSafeInteger(data.run) || data.run < 1 ||
        !isSafeInteger(data.revision) || data.revision < 1 || !isSafeInteger(binding) || binding < 0 ||
        !STATES.has(data.state)) return null;
    if (data.run !== outstanding.run || data.revision !== outstanding.revision || binding !== outstanding.binding) {
      // A response for another identity must not destroy the outstanding
      // request; only a response matching the outstanding request but
      // no longer matching the live owner (below) withdraws it. A
      // later `pending`/`latest` read re-judges against the live owner
      // and clears the outstanding request if the identity has moved.
      return null;
    }
    const now = currentSnapshot(current);
    if (!now) { invalidate(); return null; }
    if (!sameIdentity(now, { run: data.run, revision: data.revision, binding })) { invalidate(); return null; }
    outstanding = null;
    if (data.state === 'unknown') {
      cached = null;
      return null;
    }
    cached = Object.freeze({
      run: data.run, revision: data.revision, binding, state: data.state,
      confirmed: data.state === 'applied', query: data.query
    });
    return cached;
  }
  return {
    query,
    receive,
    pending: () => { refresh(); return outstanding ? Object.freeze({ ...outstanding }) : null; },
    latest: () => { refresh(); return cached; },
    invalidate
  };
}
