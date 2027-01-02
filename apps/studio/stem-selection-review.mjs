// SPDX-License-Identifier: AGPL-3.0-only
// Read-only review of an explicit multitrack stem selection against the
// current local Studio run. This module mirrors the native take gate's
// fixed 1..3 Programme/Host/Guest identities only. It never maps an
// arbitrary bus to a formal track kind, opens no file or device, reads no
// path or device target into its result, calls no host, and does not
// authorize recording.
import { validateGraph } from '../../packages/routes/workflow.mjs';

export const STEM_SELECTION_ROLES = Object.freeze(['Programme', 'Host', 'Guest']);
export const MAX_STEM_SELECTION = STEM_SELECTION_ROLES.length;

const roles = new Set(STEM_SELECTION_ROLES);
const plain = value => !!value && typeof value === 'object' && !Array.isArray(value);
// An explicitly supplied idle runtime field may use any of Studio's actual
// representations, but an omitted or malformed field is not confirmed idle.
const idle = value => value === '' || value === false || value === null;
// Mirrors validTarget() in studio.mjs for an output bus. Recording requires a
// bound output; empty, input, application and loopback keys are not outputs.
const outputTarget = value => typeof value === 'string' && /^o:[a-f0-9]{64}$/.test(value);

function unavailable(list, id) {
  if (!(list instanceof Set) && !Array.isArray(list)) throw Error('Unsupported unavailable state');
  for (const entry of list) if (typeof entry !== 'string' || !entry) throw Error('Invalid unavailable entry');
  return list instanceof Set ? list.has(id) : list.includes(id);
}

// Input: { mix, runtime, run, selection }.
//   selection: explicit [{role, busId}] with 1..3 unique roles and buses.
//   runtime:   {local, run, phase, remote, live, switching, take, unavailable}.
// Returns null on any failure or when validation cannot be completed.
// On success returns only the validated run and copied role/busId pairs.
export function reviewStemSelection(input) {
  try {
    if (!plain(input)) return null;
    const { mix, runtime, run, selection } = input;
    if (!plain(mix) || !Array.isArray(mix.inputs) || !Array.isArray(mix.buses) || !plain(mix.racks)) return null;
    if (!plain(runtime) || runtime.local !== true || runtime.run !== run ||
        !Number.isSafeInteger(run) || run <= 0 || runtime.phase !== 'running' ||
        runtime.remote !== false || runtime.live !== false ||
        !Object.hasOwn(runtime, 'switching') || !idle(runtime.switching) ||
        !Object.hasOwn(runtime, 'take') || !idle(runtime.take) ||
        !Object.hasOwn(runtime, 'unavailable')) return null;
    if (!Array.isArray(selection) || selection.length < 1 || selection.length > MAX_STEM_SELECTION) return null;

    const selectedRoles = new Set(), selectedBuses = new Set(), selectedTargets = new Set();
    const tracks = [];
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
      tracks.push({ role, busId });
    }
    return { run, tracks };
  } catch {
    return null;
  }
}

export const stemSelectionReview = reviewStemSelection;
