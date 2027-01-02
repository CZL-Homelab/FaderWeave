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
// plan). Old, reordered, duplicate, malformed, unknown or otherwise
// unmatched responses never confirm anything: a matching `unknown`
// withdraws any cached receipt, and a matching `pending` un-confirms.
// Confirmation is only the native `applied` state for the exact
// identity; it proves a Mixer apply completed, not hardware playback.
export const PLAN_RECEIPT_QUERY_MAX = 2147483647;

const STATES = new Set(['pending', 'applied', 'unknown']);
const FIELDS = new Set(['type', 'run', 'revision', 'state', 'query', 'binding']);
const isSafeInteger = value => Number.isSafeInteger(value);

// Normalise the caller's live owner state, or null when the diagnostic
// must not run: not in use, not running, unknown identity, or a plan
// still queued to post. `binding` is optional and means 0 when absent.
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
  return { run: value.run, revision: value.revision, binding };
}

export function createPlanReceiptQuery({ post, current, firstQuery = 1 } = {}) {
  if (typeof post !== 'function' || typeof current !== 'function' ||
      !isSafeInteger(firstQuery) || firstQuery < 1 || firstQuery > PLAN_RECEIPT_QUERY_MAX)
    throw new TypeError('planReceipt query needs post, current and a bounded first query');
  let nextQuery = firstQuery;
  let outstanding = null;
  let cached = null;
  function query() {
    const snapshot = currentSnapshot(current);
    if (!snapshot) return null;
    if (nextQuery > PLAN_RECEIPT_QUERY_MAX) {
      // Exhausted: fail closed rather than reuse or wrap a sequence.
      outstanding = null;
      cached = null;
      return null;
    }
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
      // no longer matching the live owner (below) withdraws it.
      return null;
    }
    const now = currentSnapshot(current);
    if (!now) return null;
    if (now.run !== data.run || now.revision !== data.revision || now.binding !== binding) {
      outstanding = null;
      return null;
    }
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
    pending: () => outstanding ? Object.freeze({ ...outstanding }) : null,
    latest: () => cached,
    invalidate() { outstanding = null; cached = null; }
  };
}
