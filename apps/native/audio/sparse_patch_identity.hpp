// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
//
// Read-only fw::Patch -> fw::sparse_shadow::ExternalRosterIdentity
// binding helper (R&D only).
//
// This header turns a reviewed fw::Patch (apps/native/audio/backend.hpp)
// plus an explicit, owner-supplied per-slot mapping into the
// ExternalRosterIdentity that fw::sparse_shadow::convertShadow()
// accepts. It is the control-boundary half of the shadow roster:
// convertShadow() validates an already-built roster mapping against
// a Matrix shape, but nothing in the frozen shadow path checked that
// the mapping actually describes the devices a Patch would open.
// This helper closes only that gap.
//
// It is NOT production wiring and NOT production authentication: it
// opens no devices, files, timers, threads or network, is linked
// into no host, mutates neither the Patch nor any Matrix, and its
// output is only a mapping. A successful result still needs the
// usual trusted, versioned control submit (SessionGate /
// MatrixShadowSession) before any external id may address a live
// channel. The live Mixer remains the audio authority; a shadow
// snapshot is a configuration projection, not verified sound at a
// receiving end.
//
// Identity rule -- (slot, opaque key, Kind) and nothing else.
// An external numeric id is bound to exactly one slot of exactly
// one trusted snapshot, and only when the caller's expected binding
// for that slot states the same opaque Device.key and the same
// Device.kind as the Patch actually carries. The helper never
// derives identity from a title, endpoint, PID, birth, rate,
// channel count or preferred flag, and it performs no I/O at all:
// it never logs, prints, stores or otherwise records a real key.
// The owner supplies every binding explicitly; a slot, key or kind
// the owner did not state is a rejection, never a guess. Bindings
// may be supplied in any order: the result is indexed by slot, and
// reordering devices therefore requires fresh bindings that state
// where each key now sits. Replacing a device -- even with the same
// title -- changes its key, so bindings carrying the old key are
// rejected by keyMismatch instead of silently following the title.
//
// Actual Patch conventions (confirmed against the live paths).
//   * studio_bridge::patchFrom() fills only the requested
//     inputs/outputs and leaves every remaining slot at the default
//     Device (kind == Kind::empty, empty key/title/endpoint, all
//     numeric fields zero, preferred false). It requires a
//     non-empty key, rejects Kind::empty, and requires
//     (kind == Kind::output) == writing: inputs may be input,
//     loopback, app or media; outputs must be output.
//   * Session::run() iterates only the Matrix's input/output
//     counts and skips Kind::empty slots inside that range, so a
//     live Patch DOES allow unassigned (empty) slots within the
//     active shape -- for example a 3x3 run with slot 0 unassigned
//     on both sides. Session::replace() is stricter (input slots
//     only Kind::input, output slots only Kind::output), but this
//     helper follows patchFrom(), the path that builds a start
//     Patch.
//
// Applicability precondition -- fail closed on unassigned slots.
// ExternalRosterIdentity has no "unassigned" representation: every
// active slot must carry a distinct non-zero id. A Patch with an
// empty active slot, or an active slot with an empty key, therefore
// cannot be mapped and is rejected (unassigned / emptyKey) rather
// than approximated with a 0 or invented id. This helper applies
// only to a fully-assigned Patch: every active slot has a non-empty
// key and a direction-legal kind, and every slot at or beyond the
// shape is still fully default (any residue there is rejected).
// Any other shape, kind, key, binding or id is rejected with a
// typed IdentityError and an all-zero identity: no partial mapping
// ever escapes.
//
// Owner: PatchIdentitySource::Owner is a label, not
// authentication, exactly as TrustedControl is in the gate and
// shadow session. It exists only so unknown source values
// (including casts from unknown enumerators) are rejected without
// touching anything. Only the single in-process control owner that
// reviewed the Patch may supply bindings; this header adds no
// transport, signing or persistence trust.
//
// External-id namespaces: as in ExternalRosterIdentity, input and
// output ids are independent, so the same numeric value may name
// one input and one output, but within one direction every active
// slot needs a distinct non-zero id and every binding must name
// exactly one active slot of that direction -- no missing, extra
// or duplicate bindings. Duplicate opaque keys anywhere in the
// active shape (either direction) are rejected: one key must name
// at most one slot in a trusted snapshot.
#include "audio/backend.hpp"             // fw::Patch, fw::Device, fw::Kind
#include "audio/sparse_matrix_shadow.hpp" // fw::sparse_shadow::ExternalRosterIdentity

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fw::sparse_patch_identity {

// Label only, not authentication (see header). Owner is the
// in-process control owner that reviewed the Patch and supplied
// the bindings.
enum class PatchIdentitySource : unsigned { Owner = 0 };

inline constexpr bool isPatchIdentityOwner(PatchIdentitySource source) noexcept {
    return source == PatchIdentitySource::Owner;
}

enum class IdentityError : unsigned {
    none,
    nullPatch,       // No Patch supplied.
    unknownOwner,    // Source is not Owner (including unknown casts).
    shape,           // inputs/outputs outside 1..maxInputs / 1..maxOutputs.
    residue,         // A slot at or beyond the shape is not fully default.
    unassigned,      // An active slot has kind == Kind::empty. Live
                     // Session allows this; the shadow roster does not.
    emptyKey,        // An active Patch slot or expected binding has an
                     // empty opaque key.
    duplicateKey,    // The same opaque key names more than one active slot.
    wrongDirection,  // A Patch kind or expected kind is illegal for the
                     // slot's direction (output kind on an input,
                     // non-output kind on an output, or Kind::empty
                     // as an expected kind).
    wrongKind,       // Expected kind differs from the Patch slot's kind,
                     // although both are legal for the direction.
    keyMismatch,     // Expected key differs from the Patch slot's key
                     // (for example a same-title replacement).
    missingBinding,  // An active slot has no expected binding.
    extraBinding,    // A binding names a slot at or beyond the shape.
    duplicateBinding,// Two bindings name the same slot.
    zeroId,          // A binding carries external id 0.
    duplicateId,     // An external id repeats within one direction.
};

// One owner-stated expectation for one slot of one direction. The
// external id is bound only if kind and key both match the Patch
// slot exactly. Title, endpoint and every other Device field are
// deliberately absent: they never take part in identity.
struct SlotBinding {
    unsigned slot = 0;
    Kind kind = Kind::empty;
    std::wstring key; // Opaque. Never logged, printed or stored by this header.
    std::uint32_t externalId = 0;
};

struct PatchIdentityRequest {
    const Patch* patch = nullptr; // Read-only source; never mutated.
    unsigned inputs = 0;          // Active shape, as in Matrix::inputs.
    unsigned outputs = 0;         // Active shape, as in Matrix::outputs.
    // Owner-supplied expectations, in any order, exactly one per
    // active slot of each direction.
    std::vector<SlotBinding> inputBindings;
    std::vector<SlotBinding> outputBindings;
    PatchIdentitySource source = PatchIdentitySource::Owner;
};

struct PatchIdentityResult {
    bool ok = false;
    IdentityError error = IdentityError::none;
    // Meaningful only when ok is true. On failure this is the
    // default all-zero identity: no partial mapping escapes.
    fw::sparse_shadow::ExternalRosterIdentity identity{};
    unsigned inputs = 0;  // Active shape, meaningful only when ok.
    unsigned outputs = 0; // Active shape, meaningful only when ok.
};

namespace detail {

inline PatchIdentityResult failure(IdentityError error) {
    PatchIdentityResult result;
    result.error = error;
    return result;
}

// patchFrom() direction rule: inputs are any non-empty, non-output
// kind; outputs are Kind::output only. Kind::empty is handled
// separately as unassigned / wrongDirection, never as legal here.
inline bool directionLegal(Kind kind, bool output) noexcept {
    if (output) return kind == Kind::output;
    return kind == Kind::input || kind == Kind::loopback ||
           kind == Kind::app || kind == Kind::media;
}

// patchFrom() leaves unfilled slots at the default Device. A slot
// beyond the shape carrying anything else is residue from a prior,
// larger Patch and must fail closed instead of being ignored.
inline bool isDefaultDevice(const Device& device) noexcept {
    return device.kind == Kind::empty && device.key.empty() &&
           device.title.empty() && device.endpoint.empty() &&
           device.pid == 0 && device.birth == 0 && device.hz == 0 &&
           device.channels == 0 && !device.preferred;
}

// Validate one direction's active Patch slots and bindings, filling
// `filled`/`ids` (slot-indexed) on success. The duplicate-key scan
// runs against `priorKeys`, the keys already accepted for the other
// direction, so one opaque key names at most one active slot.
template <bool Output>
inline IdentityError bindDirection(const Patch& patch, unsigned count,
                                   const std::vector<SlotBinding>& bindings,
                                   const Device* const* priorKeys,
                                   unsigned priorCount,
                                   std::array<bool, maxInputs>& bound,
                                   std::array<std::uint32_t, maxInputs>& ids) noexcept {
    constexpr unsigned maxSlots = Output ? maxOutputs : maxInputs;
    std::array<const Device*, maxSlots> active{};
    for (unsigned slot = 0; slot < count; ++slot) {
        const Device& device = Output ? patch.outputs[slot] : patch.inputs[slot];
        if (device.kind == Kind::empty) return IdentityError::unassigned;
        if (device.key.empty()) return IdentityError::emptyKey;
        if (!directionLegal(device.kind, Output)) return IdentityError::wrongDirection;
        for (unsigned k = 0; k < slot; ++k)
            if (active[k]->key == device.key) return IdentityError::duplicateKey;
        for (unsigned k = 0; k < priorCount; ++k)
            if (priorKeys[k]->key == device.key) return IdentityError::duplicateKey;
        active[slot] = &device;
    }

    std::array<bool, maxSlots> seen{};
    for (const SlotBinding& binding : bindings) {
        if (binding.slot >= count) return IdentityError::extraBinding;
        if (seen[binding.slot]) return IdentityError::duplicateBinding;
        if (binding.externalId == 0) return IdentityError::zeroId;
        for (unsigned slot = 0; slot < count; ++slot)
            if (seen[slot] && ids[slot] == binding.externalId)
                return IdentityError::duplicateId;
        if (binding.key.empty()) return IdentityError::emptyKey;
        if (binding.kind == Kind::empty || !directionLegal(binding.kind, Output))
            return IdentityError::wrongDirection;
        const Device& device = *active[binding.slot];
        if (binding.kind != device.kind) return IdentityError::wrongKind;
        if (binding.key != device.key) return IdentityError::keyMismatch;
        seen[binding.slot] = true;
        bound[binding.slot] = true;
        ids[binding.slot] = binding.externalId;
    }
    for (unsigned slot = 0; slot < count; ++slot)
        if (!seen[slot]) return IdentityError::missingBinding;
    return IdentityError::none;
}

} // namespace detail

// Build the ExternalRosterIdentity for one fully-assigned Patch
// snapshot, or reject it. Read-only and side-effect free apart from
// the returned value: the Patch is never modified, no key is
// recorded anywhere, and no host, device or publisher is touched.
// Feed a successful identity into ShadowRequest::externalIdentity
// only through the trusted, versioned control path.
inline PatchIdentityResult buildExternalRosterIdentity(
    const PatchIdentityRequest& request) noexcept {
    if (!request.patch) return detail::failure(IdentityError::nullPatch);
    if (!isPatchIdentityOwner(request.source))
        return detail::failure(IdentityError::unknownOwner);
    if (request.inputs == 0 || request.inputs > maxInputs ||
        request.outputs == 0 || request.outputs > maxOutputs)
        return detail::failure(IdentityError::shape);

    const Patch& patch = *request.patch;
    for (unsigned slot = request.inputs; slot < maxInputs; ++slot)
        if (!detail::isDefaultDevice(patch.inputs[slot]))
            return detail::failure(IdentityError::residue);
    for (unsigned slot = request.outputs; slot < maxOutputs; ++slot)
        if (!detail::isDefaultDevice(patch.outputs[slot]))
            return detail::failure(IdentityError::residue);

    std::array<bool, maxInputs> boundInputs{};
    std::array<std::uint32_t, maxInputs> inputIds{};
    std::array<const Device*, maxInputs> inputDevices{};
    for (unsigned slot = 0; slot < request.inputs; ++slot)
        inputDevices[slot] = &patch.inputs[slot];
    if (const IdentityError error = detail::bindDirection<false>(
            patch, request.inputs, request.inputBindings,
            inputDevices.data(), 0, boundInputs, inputIds);
        error != IdentityError::none)
        return detail::failure(error);

    std::array<bool, maxOutputs> boundOutputs{};
    std::array<std::uint32_t, maxOutputs> outputIds{};
    if (const IdentityError error = detail::bindDirection<true>(
            patch, request.outputs, request.outputBindings,
            inputDevices.data(), request.inputs, boundOutputs, outputIds);
        error != IdentityError::none)
        return detail::failure(error);

    PatchIdentityResult result;
    result.ok = true;
    result.error = IdentityError::none;
    result.inputs = request.inputs;
    result.outputs = request.outputs;
    for (unsigned slot = 0; slot < request.inputs; ++slot)
        result.identity.inputIds[slot] = inputIds[slot];
    for (unsigned slot = 0; slot < request.outputs; ++slot)
        result.identity.outputIds[slot] = outputIds[slot];
    return result;
}

} // namespace fw::sparse_patch_identity
