// SPDX-License-Identifier: AGPL-3.0-only
// Pure-JS reference model for the native multitrack timeline core.
// Source of truth: apps/native/audio/multitrack.hpp and multitrack.cpp on
// origin/feat/multitrack-timeline-core. This is a reference for the shared
// stem-timeline rules only: synchronous, in-memory sinks, no files, devices,
// threads, timers or realtime guarantee. Sinks are caller-owned objects with
// append(bytes, firstFrame) and seal(committed) returning booleans; the model
// itself stores no payloads.
//
// DISAGREEMENTS WITH tests/research/stem-clock.mjs (documented, not resolved
// silently — this model follows the native core):
// - Capacity: native is an absolute total cap of 65536 accepted frames for
//   the whole run; overflow permanently fails the run and seals to the
//   prefix. Stem-clock instead bounds 65536 *unacknowledged* frames
//   (accepted - min(written)), so a full window can drain via acknowledge()
//   and resume, and it adds a separate huge maxFrames "limit" reason.
//   Here an oversize count collapses to the single "capacity" failure.
// - Malformed pushes: native returns false for wrong phase, wrong frame
//   count, count 0, firstFrame != accepted (gap/duplicate) and length
//   mismatch, leaving the run running with accepted unchanged. Stem-clock
//   fails the whole take on a gap/duplicate ("clock") or bad probe
//   ("interrupted"). Only capacity and sink failures are terminal here.
// - Written/completion: stem-clock advances accepted on offer() and written
//   only via separate acknowledge() calls; stop() enters a recoverable
//   "draining" state completed by later acks. Native push() appends
//   synchronously to every sink, written advances per successful append,
//   accepted advances only if every append succeeds, and finish() is
//   synchronous: written != accepted is terminal failed/"sink", never a
//   wait. After a sink failure some tracks may have written > accepted;
//   stem-clock written can never exceed accepted.
// - Lifecycle/empty: stem-clock begin() requires a local+confirmed approval
//   and may start a fresh take after failed/complete; an empty stop() fails
//   with "empty". Native begin() requires only the idle phase (single use,
//   no reset after complete/failed/cancelled), and an empty finish() with
//   successful seals completes. Approval and "empty" are not modelled.
// - Mute mechanism: stem-clock mutes are graph-derived mask bits; native
//   mute is a per-track flag. The overlap is that a muted track never
//   shortens the interval: it writes zero bytes of identical length.
// - Seals/recovery: native seals every sink exactly once to the common
//   prefix (accepted) on any exit from running/draining, recovered only if
//   every seal succeeds, and a failed seal forbids complete/cancelled.
//   Stem-clock has no sinks, seals or recovered flag at all.

export const MAX_TRACKS = 3;
export const CAPACITY_FRAMES = 65536;
export const MAX_BYTES_PER_FRAME = 8;

export function createStemTimeline(bytesPerFrame) {
  const tracks = []; // { id, sink, muted, written }
  let phase = 'idle';
  let reason = 'none';
  let accepted = 0; // Common frame count accepted by all tracks.
  let committed = 0; // Requested common prefix passed to every seal().
  let recovered = false; // True only when every seal() returned success.
  let sealed = false;

  function sealAll() {
    if (sealed) return recovered;
    sealed = true;
    committed = accepted;
    let ok = true;
    for (const track of tracks) {
      if (!track.sink.seal(committed)) ok = false;
    }
    recovered = ok;
    return ok;
  }

  function fail(nextReason) {
    if (phase !== 'running') return;
    phase = 'failed';
    reason = nextReason;
    sealAll();
  }

  return {
    // Register a track before begin(). Returns false with no state change
    // on: idle phase violation, empty id, null sink, a fourth track, a
    // duplicate id, or a duplicate sink object.
    addTrack(id, sink) {
      if (phase !== 'idle' || !sink || typeof id !== 'string' || id.length === 0 ||
          tracks.length >= MAX_TRACKS) return false;
      if (tracks.some((track) => track.id === id)) {
        reason = 'duplicate_track';
        return false;
      }
      if (tracks.some((track) => track.sink === sink)) {
        reason = 'duplicate_sink';
        return false;
      }
      tracks.push({ id, sink, muted: false, written: 0 });
      return true;
    },

    // Start the run. Requires 1..MAX_TRACKS registered tracks, a
    // bytesPerFrame in 1..MAX_BYTES_PER_FRAME, and the idle phase.
    begin() {
      if (typeof bytesPerFrame !== 'number' || !Number.isInteger(bytesPerFrame) ||
          bytesPerFrame < 1 || bytesPerFrame > MAX_BYTES_PER_FRAME ||
          phase !== 'idle' || tracks.length === 0) {
        if (typeof bytesPerFrame !== 'number' || !Number.isInteger(bytesPerFrame) ||
            bytesPerFrame < 1 || bytesPerFrame > MAX_BYTES_PER_FRAME) {
          reason = 'bad_frame_range';
        }
        return false;
      }
      // Clear any rejection reason recorded while registering tracks.
      reason = 'none';
      committed = 0;
      recovered = false;
      sealed = false;
      phase = 'running';
      return true;
    },

    // Append one batch to every track: payloads.length must equal the
    // registered track count exactly, each payload must be count *
    // bytesPerFrame bytes long, and all payloads share
    // [firstFrame, firstFrame + count). Muted tracks receive zero bytes of
    // identical length instead of their supplied payload. Returns false
    // (leaving the run running) on wrong phase, wrong frame count,
    // count 0, firstFrame != accepted, or a length mismatch; capacity
    // overflow and sink failures fail the run and seal to accepted.
    push(payloads, count, firstFrame) {
      if (phase !== 'running') return false;
      if (!Array.isArray(payloads) || payloads.length !== tracks.length ||
          !Number.isSafeInteger(count) || count <= 0 ||
          !Number.isSafeInteger(firstFrame) || firstFrame !== accepted) return false;
      // Capacity first, before any count * bytesPerFrame arithmetic.
      if (count > CAPACITY_FRAMES - accepted) {
        fail('capacity');
        return false;
      }
      const expected = count * bytesPerFrame;
      if (payloads.some((payload) => !(payload instanceof Uint8Array) || payload.length !== expected)) {
        return false;
      }
      let ok = true;
      for (let i = 0; i < tracks.length; i += 1) {
        const track = tracks[i];
        const data = track.muted ? new Uint8Array(expected) : payloads[i];
        // Count only what this track actually accepted, and keep trying
        // the remaining tracks after a failure.
        if (track.sink.append(data, firstFrame)) track.written += count;
        else ok = false;
      }
      if (!ok) {
        fail('sink');
        return false;
      }
      accepted += count;
      return true;
    },

    // Applies from the next batch boundary, never mid-batch.
    setMuted(index, muted) {
      if (!Number.isInteger(index) || index < 0 || index >= tracks.length) return;
      if (phase !== 'running' && phase !== 'draining') return;
      tracks[index].muted = Boolean(muted);
    },

    // running -> draining, then complete only if every registered track
    // wrote exactly the accepted count and every seal succeeded.
    finish() {
      if (phase !== 'running') return;
      phase = 'draining';
      const aligned = tracks.every((track) => track.written === accepted);
      if (!aligned) {
        phase = 'failed';
        reason = 'sink';
        sealAll();
        return;
      }
      if (!sealAll()) {
        phase = 'failed';
        reason = 'sink';
        return;
      }
      phase = 'complete';
    },

    // running/draining -> cancelled. Seals every track exactly once.
    cancel() {
      if (phase !== 'running' && phase !== 'draining') return;
      if (!sealAll()) {
        phase = 'failed';
        reason = 'sink';
        return;
      }
      phase = 'cancelled';
      reason = 'interrupted';
    },

    status() {
      return {
        phase,
        reason,
        accepted,
        committed,
        recovered,
        written: tracks.map((track) => track.written),
        tracks: tracks.length,
      };
    },
  };
}
