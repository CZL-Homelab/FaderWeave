// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::sparse_patch_identity::
// buildExternalRosterIdentity. Device-free, offline, synthetic
// keys only -- no real endpoint, title, PID or key appears here.
// Not a production check and deliberately not registered in CMake:
// compile directly with
//   g++ -std=c++20 -Wall -Wextra -Wpedantic -I apps/native
//       tests/desktop/sparse_patch_identity_tests.cpp
//       apps/native/audio/effects.cpp -o sparse_patch_identity_tests
// and run the binary. The helper is read-only and returns only a
// mapping; the tests assert its rejections and that a successful
// mapping feeds convertShadow() unchanged.
#include "audio/sparse_patch_identity.hpp"
#include "audio/sparse_matrix_shadow.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
using namespace fw;
using namespace fw::sparse_patch_identity;
using namespace fw::sparse_shadow;

void check(bool ok, const char* message) {
    if (!ok) { std::cerr << "Failed: " << message << '\n'; std::exit(1); }
}

Device dev(Kind kind, const wchar_t* key, const wchar_t* title = L"") {
    Device d;
    d.kind = kind;
    d.key = key;
    d.title = title;
    return d;
}

SlotBinding bind(unsigned slot, Kind kind, const wchar_t* key, std::uint32_t id) {
    SlotBinding b;
    b.slot = slot;
    b.kind = kind;
    b.key = key;
    b.externalId = id;
    return b;
}

// 2 inputs x 2 outputs, fully assigned, all kinds direction-legal.
Patch basePatch() {
    Patch p;
    p.inputs[0] = dev(Kind::input, L"synthetic-in-0", L"Mic");
    p.inputs[1] = dev(Kind::loopback, L"synthetic-in-1", L"Game");
    p.outputs[0] = dev(Kind::output, L"synthetic-out-0", L"Speakers");
    p.outputs[1] = dev(Kind::output, L"synthetic-out-1", L"Stream");
    return p;
}

PatchIdentityRequest baseRequest(const Patch& p) {
    PatchIdentityRequest r;
    r.patch = &p;
    r.inputs = 2;
    r.outputs = 2;
    r.inputBindings = {bind(0, Kind::input, L"synthetic-in-0", 101),
                       bind(1, Kind::loopback, L"synthetic-in-1", 102)};
    r.outputBindings = {bind(0, Kind::output, L"synthetic-out-0", 201),
                        bind(1, Kind::output, L"synthetic-out-1", 202)};
    return r;
}

PatchIdentityResult mustBuild(const PatchIdentityRequest& r, const char* message) {
    PatchIdentityResult out = buildExternalRosterIdentity(r);
    check(out.ok && out.error == IdentityError::none, message);
    return out;
}

void expectError(PatchIdentityRequest r, IdentityError want, const char* message) {
    PatchIdentityResult out = buildExternalRosterIdentity(r);
    check(!out.ok && out.error == want, message);
    bool zero = true;
    for (auto id : out.identity.inputIds) zero = zero && id == 0;
    for (auto id : out.identity.outputIds) zero = zero && id == 0;
    check(zero && out.inputs == 0 && out.outputs == 0,
          "failed build leaks no partial mapping");
}

void happyPathAndShadowIntegration() {
    Patch p = basePatch();
    PatchIdentityResult out = mustBuild(baseRequest(p), "fully-assigned patch maps");
    check(out.inputs == 2 && out.outputs == 2, "shape echoed on success");
    check(out.identity.inputIds[0] == 101 && out.identity.inputIds[1] == 102,
          "input ids land on their slots");
    check(out.identity.outputIds[0] == 201 && out.identity.outputIds[1] == 202,
          "output ids land on their slots");
    bool restZero = true;
    for (unsigned i = 2; i < maxInputs; ++i) restZero = restZero && out.identity.inputIds[i] == 0;
    for (unsigned j = 2; j < maxOutputs; ++j) restZero = restZero && out.identity.outputIds[j] == 0;
    check(restZero, "inactive slots stay zero");

    // The mapping feeds convertShadow() unchanged, and lookups stay
    // snapshot-scoped against the result that returned them.
    Matrix m;
    m.inputs = 2;
    m.outputs = 2;
    m.sends[0][0] = {1, 1};
    ShadowRequest req;
    req.matrix = &m;
    req.externalIdentity = out.identity;
    ShadowResult shadow = convertShadow(req);
    check(shadow.ok && shadow.hasExternalIdentity, "identity accepted by convertShadow");
    check(localInputIdFor(shadow, 102).value_or(0) == shadow.inputIds[1],
          "external input id resolves to its slot");
    check(externalOutputIdFor(shadow, shadow.outputIds[0]).value_or(0) == 201,
          "local output id resolves back to its external id");
    check(!localInputIdFor(shadow, 999), "unknown external id stays unresolved");
}

void bindingsMayBeShuffledAndNamespacesAreIndependent() {
    Patch p = basePatch();
    PatchIdentityRequest r = baseRequest(p);
    // Reverse both binding lists and reuse 101 on an output: input
    // and output id namespaces are independent.
    r.inputBindings = {bind(1, Kind::loopback, L"synthetic-in-1", 102),
                       bind(0, Kind::input, L"synthetic-in-0", 101)};
    r.outputBindings = {bind(1, Kind::output, L"synthetic-out-1", 202),
                        bind(0, Kind::output, L"synthetic-out-0", 101)};
    PatchIdentityResult out = mustBuild(r, "shuffled bindings still map by slot");
    check(out.identity.inputIds[0] == 101 && out.identity.inputIds[1] == 102,
          "slot-indexed result ignores binding order");
    check(out.identity.outputIds[0] == 101 && out.identity.outputIds[1] == 202,
          "same id may name one input and one output");
}

void allInputKindsAndIgnoredFields() {
    Patch p;
    p.inputs[0] = dev(Kind::input, L"synthetic-in-0");
    p.inputs[1] = dev(Kind::app, L"synthetic-in-1");
    p.inputs[2] = dev(Kind::media, L"synthetic-in-2");
    p.inputs[3] = dev(Kind::loopback, L"synthetic-in-3");
    p.outputs[0] = dev(Kind::output, L"synthetic-out-0");
    PatchIdentityRequest r;
    r.patch = &p;
    r.inputs = 4;
    r.outputs = 1;
    r.inputBindings = {bind(0, Kind::input, L"synthetic-in-0", 1),
                       bind(1, Kind::app, L"synthetic-in-1", 2),
                       bind(2, Kind::media, L"synthetic-in-2", 3),
                       bind(3, Kind::loopback, L"synthetic-in-3", 4)};
    r.outputBindings = {bind(0, Kind::output, L"synthetic-out-0", 1)};
    // Titles, endpoints, PIDs and rates are not identity: changing
    // them while key/kind/slot stay fixed must not change the map.
    p.inputs[0].title = L"Renamed";
    p.inputs[0].endpoint = L"synthetic-endpoint-elsewhere";
    p.inputs[0].pid = 4242;
    p.inputs[0].hz = 44100;
    p.inputs[0].channels = 2;
    p.inputs[0].preferred = true;
    PatchIdentityResult out = mustBuild(r, "all patchFrom input kinds map");
    check(out.identity.inputIds[3] == 4, "ignored fields do not disturb the mapping");
}

void sameTitleDifferentKeyAndReorder() {
    Patch p;
    p.inputs[0] = dev(Kind::input, L"synthetic-key-a", L"Mic");
    p.inputs[1] = dev(Kind::input, L"synthetic-key-b", L"Mic"); // Same title, other key.
    p.outputs[0] = dev(Kind::output, L"synthetic-out-0");
    PatchIdentityRequest r;
    r.patch = &p;
    r.inputs = 2;
    r.outputs = 1;
    r.inputBindings = {bind(0, Kind::input, L"synthetic-key-a", 101),
                       bind(1, Kind::input, L"synthetic-key-b", 102)};
    r.outputBindings = {bind(0, Kind::output, L"synthetic-out-0", 201)};
    check(mustBuild(r, "same title with distinct keys maps").identity.inputIds[1] == 102,
          "identity follows the key, not the shared title");

    // Reorder the devices: each key moves slot. Fresh bindings that
    // follow the keys produce the swapped mapping...
    p.inputs[0] = dev(Kind::input, L"synthetic-key-b", L"Mic");
    p.inputs[1] = dev(Kind::input, L"synthetic-key-a", L"Mic");
    PatchIdentityRequest fresh = r;
    fresh.inputBindings = {bind(0, Kind::input, L"synthetic-key-b", 102),
                           bind(1, Kind::input, L"synthetic-key-a", 101)};
    PatchIdentityResult out = mustBuild(fresh, "reorder with fresh bindings maps");
    check(out.identity.inputIds[0] == 102 && out.identity.inputIds[1] == 101,
          "ids follow their keys into the new slots");

    // ...while stale bindings naming the pre-reorder slots fail.
    expectError(r, IdentityError::keyMismatch, "stale pre-reorder binding rejected");

    // A same-title replacement: the title stays, the key changes,
    // and a binding carrying the old key must not follow the title.
    Patch replaced;
    replaced.inputs[0] = dev(Kind::input, L"synthetic-key-new", L"Mic");
    replaced.outputs[0] = dev(Kind::output, L"synthetic-out-0");
    PatchIdentityRequest oldKey;
    oldKey.patch = &replaced;
    oldKey.inputs = 1;
    oldKey.outputs = 1;
    oldKey.inputBindings = {bind(0, Kind::input, L"synthetic-key-a", 101)};
    oldKey.outputBindings = {bind(0, Kind::output, L"synthetic-out-0", 201)};
    expectError(oldKey, IdentityError::keyMismatch, "old key for same-title replacement rejected");
}

void unassignedSlotsFailClosed() {
    // Session::run() skips Kind::empty slots inside the Matrix
    // counts, so this Patch is live-legal -- but the shadow roster
    // has no unassigned representation, so mapping it must fail.
    Patch p = basePatch();
    p.inputs[0] = Device{};
    expectError(baseRequest(p), IdentityError::unassigned, "unassigned input slot rejected");

    Patch q = basePatch();
    q.outputs[1] = Device{};
    expectError(baseRequest(q), IdentityError::unassigned, "unassigned output slot rejected");

    Patch s = basePatch();
    s.inputs[0].key.clear(); // Kind present, opaque key missing.
    expectError(baseRequest(s), IdentityError::emptyKey, "active slot with empty key rejected");
}

void keysKindsAndShape() {
    Patch p = basePatch();
    PatchIdentityRequest r = baseRequest(p);
    r.inputBindings[0].key.clear();
    expectError(r, IdentityError::emptyKey, "binding with empty key rejected");

    Patch dup = basePatch();
    dup.inputs[1].key = dup.inputs[0].key;
    expectError(baseRequest(dup), IdentityError::duplicateKey, "duplicate key in one direction rejected");

    Patch cross = basePatch();
    cross.outputs[0].key = cross.inputs[0].key;
    expectError(baseRequest(cross), IdentityError::duplicateKey, "duplicate key across directions rejected");

    Patch wrongDir = basePatch();
    wrongDir.inputs[0].kind = Kind::output;
    expectError(baseRequest(wrongDir), IdentityError::wrongDirection, "output kind on an input rejected");

    Patch wrongOut = basePatch();
    wrongOut.outputs[0].kind = Kind::input;
    expectError(baseRequest(wrongOut), IdentityError::wrongDirection, "input kind on an output rejected");

    PatchIdentityRequest expWrongDir = baseRequest(p);
    expWrongDir.inputBindings[0].kind = Kind::output;
    expectError(expWrongDir, IdentityError::wrongDirection, "expected output kind on an input rejected");

    PatchIdentityRequest expWrongKind = baseRequest(p);
    expWrongKind.inputBindings[0].kind = Kind::loopback; // Legal for inputs, not this slot.
    expectError(expWrongKind, IdentityError::wrongKind, "legal-but-different expected kind rejected");

    PatchIdentityRequest shape0 = baseRequest(p);
    shape0.inputs = 0;
    expectError(shape0, IdentityError::shape, "zero inputs rejected");

    PatchIdentityRequest shape9 = baseRequest(p);
    shape9.outputs = maxOutputs + 1;
    expectError(shape9, IdentityError::shape, "outputs beyond maxOutputs rejected");

    PatchIdentityRequest nullReq;
    expectError(nullReq, IdentityError::nullPatch, "null Patch rejected");

    PatchIdentityRequest stranger = baseRequest(p);
    stranger.source = static_cast<PatchIdentitySource>(1u); // Unknown cast.
    expectError(stranger, IdentityError::unknownOwner, "unknown owner source rejected");
}

void residueBeyondShape() {
    Patch p = basePatch();
    // Slot 2 is beyond the 2x2 shape: a leftover device there is
    // residue from a larger Patch, not an extra slot to ignore.
    p.inputs[2] = dev(Kind::input, L"synthetic-stale-input");
    expectError(baseRequest(p), IdentityError::residue, "stale input beyond shape rejected");

    Patch q = basePatch();
    q.outputs[3].key = L"synthetic-stale-key"; // Kind empty, but not default.
    expectError(baseRequest(q), IdentityError::residue, "non-default output beyond shape rejected");
}

void bindingAndIdCompleteness() {
    Patch p = basePatch();

    PatchIdentityRequest missing = baseRequest(p);
    missing.inputBindings.pop_back();
    expectError(missing, IdentityError::missingBinding, "missing input binding rejected");

    PatchIdentityRequest extra = baseRequest(p);
    extra.outputBindings.push_back(bind(2, Kind::output, L"synthetic-out-x", 203));
    expectError(extra, IdentityError::extraBinding, "binding beyond shape rejected");

    PatchIdentityRequest dupSlot = baseRequest(p);
    dupSlot.inputBindings.push_back(bind(0, Kind::input, L"synthetic-in-0", 103));
    expectError(dupSlot, IdentityError::duplicateBinding, "duplicate slot binding rejected");

    PatchIdentityRequest zeroId = baseRequest(p);
    zeroId.inputBindings[1].externalId = 0;
    expectError(zeroId, IdentityError::zeroId, "zero external id rejected");

    PatchIdentityRequest dupId = baseRequest(p);
    dupId.inputBindings[1].externalId = 101;
    expectError(dupId, IdentityError::duplicateId, "duplicate id within a direction rejected");

    // Binding order must not hide a duplicate id: the repeated id
    // appears first here, the original second.
    PatchIdentityRequest dupIdReversed = baseRequest(p);
    dupIdReversed.inputBindings = {bind(1, Kind::loopback, L"synthetic-in-1", 101),
                                   bind(0, Kind::input, L"synthetic-in-0", 101)};
    expectError(dupIdReversed, IdentityError::duplicateId,
                "duplicate id found regardless of binding order");
}

void patchIsNotMutated() {
    Patch p = basePatch();
    std::vector<std::wstring> beforeIn, beforeOut;
    std::vector<Kind> kindsBeforeIn, kindsBeforeOut;
    for (const Device& d : p.inputs) { beforeIn.push_back(d.key); kindsBeforeIn.push_back(d.kind); }
    for (const Device& d : p.outputs) { beforeOut.push_back(d.key); kindsBeforeOut.push_back(d.kind); }
    (void)mustBuild(baseRequest(p), "mapping succeeds for mutation check");
    bool same = beforeIn.size() == p.inputs.size() && beforeOut.size() == p.outputs.size();
    for (unsigned i = 0; i < maxInputs; ++i)
        same = same && p.inputs[i].key == beforeIn[i] && p.inputs[i].kind == kindsBeforeIn[i];
    for (unsigned j = 0; j < maxOutputs; ++j)
        same = same && p.outputs[j].key == beforeOut[j] && p.outputs[j].kind == kindsBeforeOut[j];
    check(same, "input Patch is not mutated");
}
} // namespace

int main() {
    happyPathAndShadowIntegration();
    bindingsMayBeShuffledAndNamespacesAreIndependent();
    allInputKindsAndIgnoredFields();
    sameTitleDifferentKeyAndReorder();
    unassignedSlotsFailClosed();
    keysKindsAndShape();
    residueBeyondShape();
    bindingAndIdCompleteness();
    patchIsNotMutated();
    return 0;
}
