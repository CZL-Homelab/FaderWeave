// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Read-only native Matrix -> SparseState shadow adapter (R&D only).
//
// This header converts one production fw::Matrix (the dense 8x8
// linear send table in mixer.hpp) into the fw::SparseState model used
// by the sparse admission / execution / gate / publisher stack, for
// offline comparison only. It is NOT production wiring: it opens no
// devices, files, timers, threads or network, is linked into no host,
// changes neither Matrix nor the sparse headers, apart from renaming
// the sparse roster type Channel -> SparseChannel (see the note at the
// includes) so Matrix and SparseState can share a translation unit, and never mutates the
// input Matrix. A shadow state is a configuration projection, not
// verified sound at a receiving end; the live Mixer remains the audio
// authority.
//
// Equivalence boundary -- only plans SparseState can express exactly
// are accepted. Everything else is rejected with a typed error rather
// than approximated:
//   * Shape: 1..maxInputs inputs and 1..maxOutputs outputs. Cells
//     outside the active inputs x outputs rectangle are not part of
//     the plan (studio_bridge fills only the active rectangle), but
//     every one of the 64 cells must still be finite.
//   * Sends: symmetric stereo (l == r exactly). An asymmetric send is
//     a pan-like stereo effect the single-gain SparseState edge cannot
//     represent. Non-finite gains, negative gains and gains whose
//     dB value falls outside (-60, 12] are rejected; a non-zero gain
//     is stored as dB = 20*log10(gain) and must round-trip back to the
//     original float gain within 1e-6 relative. Zero sends are
//     omitted: a zero gain contributes nothing, exactly as an absent
//     edge does, and the Executor would exclude a -60 dB edge anyway.
//   * Input processing: only the all-off Processing (no high-pass,
//     gate, compressor, mono or invert). Processing happens upstream
//     of the sparse Executor's pre-processed input blocks.
//   * Bus modes: stereo only. Mono and swap fold or exchange the two
//     channels, which a single stereo gain cannot express.
//   * DSP: every send rack and every bus rack must be empty. Any
//     fx::Node is unknown to this adapter and rejects the whole plan.
//   * Alignment: every active output must have alignment.frames == 0.
//     Output delay is downstream of the sparse Executor. A storage
//     pointer with zero frames is inert and accepted.
//
// Explicit stop / mute: Matrix carries neither a run state nor mute
// flags, so the caller states them. `stopped` (default true, matching
// SparseState and Studio's stopped-at-launch policy) is applied with
// the existing stop()/start() admission operations, and per-slot
// input/output mutes with setMuted(). Neither removes configured
// edges; the sparse gate closes them, as in the live mix. The
// Matrix::restart history flags are control history, not steady-state
// gain state, and do not affect the shadow.
//
// Identity: local ids are NOT persistent identity. Channel identity
// in the Matrix is the active slot, never a label or binding (none are
// supplied; channels are added with empty label/binding). Admission
// assigns monotonic serial ids in insertion order, so inputs receive
// ids 1..inputs and outputs inputs+1..inputs+outputs for a given
// active shape -- but every conversion rebuilds the state from
// createRouter(), discarding any previous lineage. The same slot
// therefore gets the same local id on the next conversion even when
// the roster was reordered, a channel was replaced, or the shape
// changed (output local ids shift when the input count changes).
// inputIds / outputIds report the slot -> local id mapping for THIS
// snapshot only; never carry a local id across conversions.
//
// External roster identity (optional, explicit, snapshot-scoped):
// when a caller supplies ExternalRosterIdentity, the adapter returns
// the external-id <-> local-id mapping for this snapshot only
// (inputExternalIds / outputExternalIds plus the local*IdFor /
// external*IdFor lookups). External ids are opaque caller-chosen
// non-zero uint32 values: never derived from a label, binding, slot
// or local id, and never invented or persisted by this adapter.
// Input and output namespaces are independent, so the same value may
// name one input and one output; within one direction every active
// slot must have a distinct non-zero id and inactive slots must be
// 0. Missing, duplicate or stray entries reject the whole conversion
// with ShadowError::externalIdentity. There is no registry or
// carry-over between calls: reordering a roster, replacing a
// channel -- even with the same label -- or changing the shape
// requires the caller to supply a fresh explicit mapping and obtain
// new control authorization (through the existing SessionGate
// versioned submit) before the new local ids may be used. An
// external id must only ever be resolved against the ShadowResult
// that returned it, never against a later snapshot's state.
//
// Construction uses only the existing admission API (createRouter,
// addChannel, connectBatch, setMuted, start/stop) on a private draft
// and publishes the result only if every step succeeded. On any
// rejection the result state is a default empty SparseState and ok
// is false: no partial plan ever escapes. The tier is always 16 --
// its budget (16 inputs, 16 outputs, 128 edges, fan-in 8) covers an
// 8x8 plan with at most 64 edges and fan-in 8, so the production
// capacity is never expanded. The caller then hands the state to the
// existing SessionGate / BlockPublisher; this adapter duplicates no
// gate, execution or publication logic.
#include "audio/mixer.hpp"           // fw::Matrix, Processing, BusMode, fx::Plan
#include "audio/sparse_admission.hpp" // fw::SparseState and admission API
// The sparse roster type is fw::SparseChannel, not fw::Channel: that
// name is the mixer strip class in mixer.hpp, and the two headers
// must be includable together for this adapter.
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace fw::sparse_shadow {

enum class ShadowError : unsigned {
    none,
    shape,      // Null Matrix, or inputs/outputs outside 1..maxInputs / 1..maxOutputs.
    nonFinite,  // Any of the 64 send gains is NaN or infinite.
    asymmetric, // An active send has l != r.
    gainRange,  // Negative, below/above (-60, 12] dB, or dB round-trip drift.
    processing, // An active input has a processing switch on.
    busMode,    // An active output is mono or swap.
    dsp,        // A send or bus effect rack is non-empty.
    alignment,  // An active output has a non-zero alignment delay.
    admission,  // The existing admission API rejected a pre-validated plan.
    externalIdentity, // Supplied external roster mapping is missing (0 for an
                      // active slot), duplicated within a direction, or
                      // non-zero for an inactive slot. See header.
};

// Explicit external roster identity, supplied by the caller when
// (and only when) the snapshot must be addressed by something other
// than its non-persistent local ids. See the header: opaque non-zero
// unique ids, independent input/output namespaces, 0 for inactive
// slots. Engaged as a whole -- both directions or neither.
struct ExternalRosterIdentity {
    std::array<std::uint32_t, maxInputs> inputIds{};
    std::array<std::uint32_t, maxOutputs> outputIds{};
};

struct ShadowRequest {
    const Matrix* matrix = nullptr; // Read-only source; never mutated.
    bool stopped = true;            // Explicit run state, see header.
    std::array<bool, maxInputs> inputMuted{};   // Active slots only.
    std::array<bool, maxOutputs> outputMuted{}; // Active slots only.
    std::optional<ExternalRosterIdentity> externalIdentity; // Optional; see header.
};

struct ShadowResult {
    bool ok = false;
    ShadowError error = ShadowError::none;
    SparseState state; // On failure: a default empty SparseState.
    // Slot -> local serial id for THIS snapshot only. Not persistent
    // identity: a fresh conversion reassigns ids from scratch.
    std::array<std::uint32_t, maxInputs> inputIds{};
    std::array<std::uint32_t, maxOutputs> outputIds{};
    // External roster identity for THIS snapshot only; meaningful only
    // when hasExternalIdentity is true and the slot is active, else 0.
    // See the header and the local*IdFor / external*IdFor lookups.
    bool hasExternalIdentity = false;
    std::array<std::uint32_t, maxInputs> inputExternalIds{};
    std::array<std::uint32_t, maxOutputs> outputExternalIds{};
    unsigned inputs = 0;
    unsigned outputs = 0;
    std::size_t edges = 0; // Configured (non-zero) sends in `state`.
};

namespace detail {

inline ShadowResult failure(ShadowError error) {
    ShadowResult result;
    result.error = error;
    return result;
}

// External roster identity must be complete and unique for the
// active shape: every active slot non-zero, no duplicates within a
// direction (the other direction's namespace is independent), and 0
// for every inactive slot. Bounded by maxInputs / maxOutputs.
inline bool externalIdentityValid(const ExternalRosterIdentity& identity,
                                  unsigned inputs, unsigned outputs) noexcept {
    for (unsigned i = 0; i < maxInputs; ++i) {
        if (i < inputs) {
            if (identity.inputIds[i] == 0) return false;
            for (unsigned k = 0; k < i; ++k)
                if (identity.inputIds[k] == identity.inputIds[i]) return false;
        } else if (identity.inputIds[i] != 0) {
            return false;
        }
    }
    for (unsigned j = 0; j < maxOutputs; ++j) {
        if (j < outputs) {
            if (identity.outputIds[j] == 0) return false;
            for (unsigned k = 0; k < j; ++k)
                if (identity.outputIds[k] == identity.outputIds[j]) return false;
        } else if (identity.outputIds[j] != 0) {
            return false;
        }
    }
    return true;
}

// dB value for a non-zero symmetric gain, or nullopt when the gain is
// not equivalently expressible as a SparseState edge. See header.
inline std::optional<double> gainToDb(float gain) noexcept {
    if (!std::isfinite(gain) || gain <= 0.0f) return std::nullopt;
    const double db = 20.0 * std::log10(static_cast<double>(gain));
    if (!(db > -60.0 && db <= 12.0)) return std::nullopt;
    const float roundTrip = static_cast<float>(std::pow(10.0, db / 20.0));
    if (!std::isfinite(roundTrip) ||
        std::fabs(static_cast<double>(roundTrip) - static_cast<double>(gain)) >
            1e-6 * static_cast<double>(gain))
        return std::nullopt;
    return db;
}

} // namespace detail

// Convert `request.matrix` into a shadow SparseState, or reject it.
// Read-only and side-effect free apart from the returned value. The
// input Matrix is never modified, and no host, device or publisher is
// touched: feed a successful result to fw::sparse_publish::BlockPublisher
// (or SessionGate) for offline comparison.
inline ShadowResult convertShadow(const ShadowRequest& request) {
    const Matrix* matrix = request.matrix;
    if (!matrix || matrix->inputs == 0 || matrix->inputs > maxInputs ||
        matrix->outputs == 0 || matrix->outputs > maxOutputs)
        return detail::failure(ShadowError::shape);

    // External identity is validated against the active shape before
    // any admission work, so a bad roster mapping leaves no partial
    // plan behind. It is never derived or carried over from a
    // previous conversion.
    if (request.externalIdentity && !detail::externalIdentityValid(*request.externalIdentity, matrix->inputs, matrix->outputs))
        return detail::failure(ShadowError::externalIdentity);

    for (unsigned i = 0; i < maxInputs; ++i)
        for (unsigned j = 0; j < maxOutputs; ++j)
            if (!std::isfinite(matrix->sends[i][j].l) || !std::isfinite(matrix->sends[i][j].r))
                return detail::failure(ShadowError::nonFinite);

    for (unsigned i = 0; i < matrix->inputs; ++i)
        for (unsigned j = 0; j < matrix->outputs; ++j)
            if (matrix->sends[i][j].l != matrix->sends[i][j].r)
                return detail::failure(ShadowError::asymmetric);

    for (unsigned i = 0; i < matrix->inputs; ++i) {
        const Processing& p = matrix->processing[i];
        if (p.highPass || p.gate || p.compressor || p.mono || p.invert)
            return detail::failure(ShadowError::processing);
    }
    for (unsigned j = 0; j < matrix->outputs; ++j)
        if (matrix->modes[j] != BusMode::stereo)
            return detail::failure(ShadowError::busMode);

    for (unsigned i = 0; i <= maxInputs; ++i) // i == fx::bus is the bus row.
        for (unsigned j = 0; j < matrix->outputs; ++j)
            if (!matrix->effects.rack(i, j).empty())
                return detail::failure(ShadowError::dsp);

    for (unsigned j = 0; j < matrix->outputs; ++j)
        if (matrix->alignment[j].frames != 0)
            return detail::failure(ShadowError::alignment);

    // Precompute the expressible sends before touching admission, so a
    // gain rejection also leaves no partial plan behind.
    std::vector<SendRequest> requests;
    requests.reserve(static_cast<std::size_t>(matrix->inputs) * matrix->outputs);
    for (unsigned i = 0; i < matrix->inputs; ++i)
        for (unsigned j = 0; j < matrix->outputs; ++j) {
            const float gain = matrix->sends[i][j].l;
            if (gain == 0.0f) continue; // No contribution; omit the edge.
            const std::optional<double> db = detail::gainToDb(gain);
            if (!db) return detail::failure(ShadowError::gainRange);
            requests.push_back(SendRequest{0, 0, *db}); // ids filled below.
        }

    AdmissionOutcome created = createRouter(16); // Tier 16 covers 8x8; see header.
    if (!created.ok) return detail::failure(ShadowError::admission);
    SparseState state = created.state;

    ShadowResult result;
    result.inputs = matrix->inputs;
    result.outputs = matrix->outputs;
    for (unsigned i = 0; i < matrix->inputs; ++i) {
        AdmissionOutcome added = addChannel(state, ChannelKind::Input);
        if (!added.ok) return detail::failure(ShadowError::admission);
        state = added.state;
        result.inputIds[i] = state.channels().back().id;
    }
    for (unsigned j = 0; j < matrix->outputs; ++j) {
        AdmissionOutcome added = addChannel(state, ChannelKind::Output);
        if (!added.ok) return detail::failure(ShadowError::admission);
        state = added.state;
        result.outputIds[j] = state.channels().back().id;
    }
    // Fill ids in the same input-major order the requests were built.
    {
        std::size_t k = 0;
        for (unsigned i = 0; i < matrix->inputs; ++i)
            for (unsigned j = 0; j < matrix->outputs; ++j) {
                if (matrix->sends[i][j].l == 0.0f) continue;
                requests[k].from = result.inputIds[i];
                requests[k].to = result.outputIds[j];
                ++k;
            }
    }
    if (!requests.empty()) {
        AdmissionOutcome connected = connectBatch(state, requests);
        if (!connected.ok) return detail::failure(ShadowError::admission);
        state = connected.state;
    }
    result.edges = state.edgeCount();

    for (unsigned i = 0; i < matrix->inputs; ++i)
        if (request.inputMuted[i]) {
            AdmissionOutcome muted = setMuted(state, result.inputIds[i], true);
            if (!muted.ok) return detail::failure(ShadowError::admission);
            state = muted.state;
        }
    for (unsigned j = 0; j < matrix->outputs; ++j)
        if (request.outputMuted[j]) {
            AdmissionOutcome muted = setMuted(state, result.outputIds[j], true);
            if (!muted.ok) return detail::failure(ShadowError::admission);
            state = muted.state;
        }
    if (!request.stopped) {
        AdmissionOutcome started = start(state);
        if (!started.ok) return detail::failure(ShadowError::admission);
        state = started.state;
    }

    if (request.externalIdentity) {
        result.hasExternalIdentity = true;
        result.inputExternalIds = request.externalIdentity->inputIds;
        result.outputExternalIds = request.externalIdentity->outputIds;
    }
    result.ok = true;
    result.error = ShadowError::none;
    result.state = std::move(state);
    return result;
}

// Snapshot-scoped external <-> local lookups. Each resolves only
// against the ShadowResult that returned it: a failed result, a
// result built without external identity, a zero external id, an
// unknown id, or a local id outside the active roster yields
// nullopt. Never resolve against another snapshot's state.
inline std::optional<std::uint32_t> localInputIdFor(const ShadowResult& result, std::uint32_t externalId) noexcept {
    if (!result.ok || !result.hasExternalIdentity || externalId == 0) return std::nullopt;
    for (unsigned i = 0; i < result.inputs; ++i)
        if (result.inputExternalIds[i] == externalId) return result.inputIds[i];
    return std::nullopt;
}
inline std::optional<std::uint32_t> externalInputIdFor(const ShadowResult& result, std::uint32_t localId) noexcept {
    if (!result.ok || !result.hasExternalIdentity || localId == 0) return std::nullopt;
    for (unsigned i = 0; i < result.inputs; ++i)
        if (result.inputIds[i] == localId) return result.inputExternalIds[i];
    return std::nullopt;
}
inline std::optional<std::uint32_t> localOutputIdFor(const ShadowResult& result, std::uint32_t externalId) noexcept {
    if (!result.ok || !result.hasExternalIdentity || externalId == 0) return std::nullopt;
    for (unsigned j = 0; j < result.outputs; ++j)
        if (result.outputExternalIds[j] == externalId) return result.outputIds[j];
    return std::nullopt;
}
inline std::optional<std::uint32_t> externalOutputIdFor(const ShadowResult& result, std::uint32_t localId) noexcept {
    if (!result.ok || !result.hasExternalIdentity || localId == 0) return std::nullopt;
    for (unsigned j = 0; j < result.outputs; ++j)
        if (result.outputIds[j] == localId) return result.outputExternalIds[j];
    return std::nullopt;
}

} // namespace fw::sparse_shadow
