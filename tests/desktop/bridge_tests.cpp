// SPDX-License-Identifier: AGPL-3.0-only
#include "studio_bridge.hpp"
#include "audio/take_plan_freshness.hpp"
#include "panel_meters.hpp"
#include "panel_request.hpp"
#include <cmath>
#include <iostream>

static_assert([] {
    fw::PanelMeters meters, second;
    if (meters.interval(0,true) || meters.interval(35,true)!=35 || meters.interval(250,true)!=125) return false;
    if (!meters.receive(L"deck-watch:off",true) || meters.watching(true) || meters.interval(250,true)!=250) return false;
    if (meters.receive(L"deck-watch:other",true) || meters.watching(true)) return false;
    if (second.receive(L"deck-watch:off",true,true) || meters.receive(L"deck2-watch:on",true)) return false;
    const auto period = [&](bool visible, bool phone = false) {
        return meters.interval(250,true,second.watching(visible,phone));
    };
    if (period(true)!=125 || period(false)!=250 || period(false,true)!=125) return false;
    if (!second.receive(L"deck2-watch:off",true,true) || period(true)!=250) return false;
    if (!second.receive(L"deck2-watch:on",true,true) || period(true)!=125) return false;
    if (!meters.receive(L"deck-watch:on",true) || period(true)!=125) return false;
    meters.receive(L"deck-watch:off",true);
    if (!meters.watching(false,true) || meters.interval(250,true,true)!=125) return false;
    meters.reset();
    if (meters.watching(false) || !meters.watching(true)) return false;
    meters.receive(L"deck-watch:off",false);
    return meters.watching(true) && meters.receive(L"deck-watch:on",true) && meters.interval(250,false)==250;
}(), "Only visible meter consumers can increase the background poll rate");

// Compile-time isolation: the owner-issuance and mock-consent
// pair are private StudioBridge members, reachable only through
// the Simulation test seam below. The public R&D gate
// capture() is likewise linked into no host target (see
// apps/native/CMakeLists.txt), so no production or renderer
// path can call either. If any of these becomes public, this
// file stops compiling instead of silently widening the seam.
template <class T> concept CanBeginMockConsent = requires(T& host) { host.beginMockConsent(1, 1, 0); };
template <class T> concept CanDecideMockConsent =
    requires(T& host, fw::MockConsent consent) { host.decideMockConsent(std::move(consent), fw::MockConsentDecision::approved); };
template <class T> concept CanIssueOwnerObservation = requires(T& host) { host.issueOwnerObservation(); };
template <class T> concept CanRequestOwnerConsent = requires(T& host) { host.requestOwnerConsent(1, 1, 0); };
template <class T> concept CanObserveOwner = requires(T& host) { host.ownerObservation(); };
static_assert(!CanBeginMockConsent<fw::StudioBridge>, "beginMockConsent must stay private");
static_assert(!CanDecideMockConsent<fw::StudioBridge>, "decideMockConsent must stay private");
static_assert(!CanIssueOwnerObservation<fw::StudioBridge>, "issueOwnerObservation must stay private");
static_assert(!CanObserveOwner<fw::StudioBridge>, "ownerObservation must stay private");
static_assert(!CanRequestOwnerConsent<fw::StudioBridge>, "requestOwnerConsent must stay private");

static void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// Test-only seam over the bridge's private receipt update: feed a
// synthetic Status exactly as poll() would, without touching audio.
namespace fw {
struct Simulation {
    static std::uint64_t accepted(StudioBridge& host) {
        std::lock_guard lock(host.audio.mutex);
        return host.audio.pendingPlanSerial;
    }
    static void feedPlanReceipt(StudioBridge& host, const Status& status) {
        host.updatePlanReceipt(status);
    }
    static Session& session(StudioBridge& host) { return host.audio; }
    static OwnerObservation ownerObservation(StudioBridge& host) { return host.ownerObservation(); }
    static std::uint64_t ownerId(StudioBridge& host) { return host.ownerId(); }
    static std::optional<OwnerIssuedObservation> issueOwnerObservation(StudioBridge& host) {
        return host.issueOwnerObservation();
    }
    static std::optional<MockConsent> beginMockConsent(StudioBridge& host, unsigned run,
                                                       unsigned revision, unsigned binding) {
        return host.beginMockConsent(run, revision, binding);
    }
    static std::optional<OwnerIssuedObservation> decideMockConsent(StudioBridge& host,
                                                                   MockConsent consent,
                                                                   MockConsentDecision decision) {
        return host.decideMockConsent(std::move(consent), decision);
    }
    static std::optional<OwnerIssuedObservation> requestOwnerConsent(StudioBridge& host,
                                                                     unsigned run, unsigned revision,
                                                                     unsigned binding) {
        return host.requestOwnerConsent(run, revision, binding);
    }
    static bool consentPending(StudioBridge& host) { return host.consentPending(); }
    // Test-only seams mirroring feedPlanReceipt: inject the two
    // bridge-private blockers a synthetic probe cannot produce
    // (no real backend reports unavailable / pending transfers).
    static void setUnavailable(StudioBridge& host, unsigned mask) { host.unavailable = mask; }
    static void setTransfer(StudioBridge& host, unsigned ticket) { host.transfer.ticket = ticket; }
    // Test-only seam mirroring setTransfer: record an endpoint
    // binding ticket a synthetic probe cannot produce (real
    // bindings arrive only through a swapCommit/pollSwap on a
    // non-probe backend). This changes only the bridge's
    // recorded ticket: a stale receipt is invalidated by the
    // next poll, and any later issuance still needs a real
    // poll-confirmed receipt for the new binding plus a fresh
    // Session snapshot, so nothing here is an all-true grant.
    static void setBinding(StudioBridge& host, unsigned ticket) { host.binding = ticket; }
};
} // namespace fw

// Test-only host: foreground / reviewable are mock permissions
// granted explicitly by the test, never by a diagnostic reply.
class TestBridge final : public fw::StudioBridge {
public:
    using fw::StudioBridge::StudioBridge;
    bool foreground = true, reviewable = true;
    bool canSwap() const noexcept override { return foreground; }
    bool canReview() const noexcept override { return reviewable; }
    // Scripted host prompt for the consent-callback tests: the
    // action runs while consentPending() is true, exactly as a
    // real modal's dispatch could change owner state, then the
    // scripted outcome is reported. Default: cancelled (deny).
    fw::OwnerConsentOutcome consentOutcome = fw::OwnerConsentOutcome::cancelled;
    std::function<void(TestBridge&)> consentAction;
    unsigned consentCalls = 0;
    fw::OwnerConsentOutcome reviewConsent(const fw::OwnerConsentRequest&) noexcept override {
        ++consentCalls;
        if (consentAction) consentAction(*this);
        return consentOutcome;
    }
};

static bool programmeControl() {
    using fw::json::Value;
    unsigned epoch = 0, messages = 0;
    bool invalid = false;
    fw::StudioBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"rejected") invalid = true;
        if (data[L"type"].string() != L"programme") return;
        ++messages;
        epoch = static_cast<unsigned>(data[L"epoch"].number());
        if (data.size() != 10 || data[L"run"].number() != 2 || data[L"incomplete"].boolean() ||
            data[L"ticks"].number() < 1 || data[L"truePeak"].number() < data[L"sample"].number()) invalid = true;
    }, {}, true);
    const auto request = Value::parse(LR"({"action":"start","probe":true,"inputs":["a","b","c","d","e"],
        "outputs":["a","b","c","d"]})");
    Value plan;
    plan.set(L"sends",Value::Array(20,Value::Array{0.2,0.2}));
    plan.set(L"processing",Value::Array(5,Value::Array{false,false,false}));
    for (int run : {1,2}) {
        auto start = request;
        start.set(L"plan",plan);
        start.set(L"run",run);
        start.set(L"rehearsal",run == 2);
        bridge.request(start.text());
        for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
        if (!bridge.probing()) return false;
        bridge.request(LR"({"action":"programme","run":1,"epoch":9,"enabled":true})");
        bridge.request(LR"({"action":"programme","run":2,"epoch":8,"enabled":true,"slot":3})");
        bridge.request(LR"({"action":"programme","run":2,"epoch":7,"enabled":"yes"})");
        if (run == 2) {
            bridge.request(LR"({"action":"programme","run":2,"epoch":2,"enabled":true})");
            bridge.request(LR"({"action":"programme","run":2,"epoch":1,"enabled":false})");
            for (int i = 0; i < 8; ++i) { pause(25); bridge.poll(true); }
            if (messages) return false;
            for (int tick = 0; tick < 400 && !messages; ++tick) { pause(5); bridge.poll(); }
            if (epoch != 2 || invalid) return false;
            bridge.request(LR"({"action":"programme","run":2,"epoch":3,"enabled":false})");
        }
        const auto before = messages;
        for (int i = 0; i < 10; ++i) { pause(20); bridge.poll(); }
        if (messages != before || !bridge.probing() || invalid) return false;
        bridge.stop();
        for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
        if (bridge.active()) return false;
    }
    return true;
}

static bool compressorLevels() {
    using fw::json::Value;
    unsigned seen = 0;
    bool invalid = false;
    fw::StudioBridge bridge([&](std::wstring_view text) {
        if (text.find(L"levels") == text.npos) return;
        const auto data = Value::parse(text);
        const auto* comp = data.find(L"compressor");
        if (!comp) { invalid = true; return; }
        const auto& entries = comp->array();
        if (entries.size() != 2) { invalid = true; return; }
        const auto checkEntry = [&](const Value& entry, bool live) {
            const auto& pair = entry.array();
            if (pair.size() != 2) { invalid = true; return; }
            const auto db = pair.at(0).number();
            if (!std::isfinite(db) || db > 0.0 || db < -60.0 || pair.at(1).boolean() != live ||
                (!live && db != 0.0)) invalid = true;
        };
        // Input x compresses and reports its actual reduction; input y is
        // off and reports unavailable.
        checkEntry(entries.at(0), true);
        checkEntry(entries.at(1), false);
        ++seen;
    }, {}, true);
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x","y"],"outputs":["z"],
        "plan":{"sends":[[1,1],[1,1]],"processing":[[false,false,true],[false,false,false]]}})");
    if (!bridge.active()) return false;
    for (int tick = 0; tick < 400 && seen < 3; ++tick) { pause(5); bridge.poll(); }
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return seen >= 3 && !invalid && !bridge.active();
}


// Native apply receipts are diagnostic only: a posted mix is pending, a
// real poll confirms only on exact accepted/applied equality, and hold,
// stop and restart invalidate. Device-free probe, no recording.
static bool planReceiptDiagnostic() {
    using fw::json::Value;
    std::wstring receiptState, badReply;
    unsigned echoedQuery = 0, querySequence = 0;
    int rejected = 0;
    fw::StudioBridge bridge([&](std::wstring_view text) {
        if (text.find(L"rejected") != text.npos) ++rejected;
        const auto data = Value::parse(text);
        if (data[L"type"].string() != L"planReceipt") return;
        receiptState = data[L"state"].string();
        echoedQuery = data.find(L"query") ? static_cast<unsigned>(data[L"query"].number()) : 0;
        if ((data.size() != 4 && data.size() != 5 && data.size() != 6) || (receiptState != L"unknown" &&
            receiptState != L"pending" && receiptState != L"applied") ||
            text.find(L"serial") != text.npos) badReply = text;
    }, {}, true);
    auto query = [&](unsigned run, unsigned revision) {
        receiptState.clear();
        echoedQuery = 0;
        const unsigned sent = ++querySequence;
        bridge.request(L"{\"action\":\"planReceipt\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) +
                       L",\"query\":" + std::to_wstring(sent) + L"}");
        if (echoedQuery != sent) badReply = L"query echo mismatch";
        return receiptState;
    };
    auto startRun = [&](unsigned run) {
        bridge.request(L"{\"action\":\"start\",\"run\":" + std::to_wstring(run) +
                       L",\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                       L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
        for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
        return bridge.running();
    };
    auto mix = [&](unsigned run, unsigned revision, bool open) {
        bridge.request(L"{\"action\":\"mix\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) +
                       L",\"plan\":{\"sends\":[[" + (open ? L"1,1" : L"0,0") +
                       L"]],\"processing\":[[false,false,false]]}}");
    };
    auto waitApplied = [&](unsigned run, unsigned revision) {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            if (query(run, revision) == L"applied") return true;
        }
        return false;
    };
    if (!startRun(1)) return false;
    if (query(1, 0) != L"unknown" || query(1, 1) != L"unknown") return false;
    for (const auto* malformed : {
            L"{\"action\":\"planReceipt\",\"run\":1}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":\"bad\",\"query\":7}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1.5,\"query\":7}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":-1,\"query\":7}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":0}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":\"bad\"}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":1.5}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":2147483648}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":7,\"slot\":1}",
            L"{\"action\":\"planReceipt\",\"run\":2,\"revision\":1,\"query\":7}",
            L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":99,\"query\":7}"}) {
        receiptState.clear();
        bridge.request(malformed);
        if (receiptState != L"unknown") return false;
    }
    if (rejected != 0 || !bridge.running() || !badReply.empty()) return false;
    mix(1, 1, true);
    if (query(1, 1) != L"pending" || !waitApplied(1, 1)) return false;
    mix(1, 2, false);
    mix(1, 3, true);
    if (query(1, 3) != L"pending" || query(1, 2) != L"unknown" || !waitApplied(1, 3)) return false;
    const int beforeRejected = rejected;
    bridge.request(LR"({"action":"mix","run":1,"revision":2,"plan":null})");
    bridge.request(LR"({"action":"mix","run":2,"revision":4,"plan":null})");
    if (rejected != beforeRejected || query(1, 3) != L"applied") return false;
    mix(1, 4, false);
    if (!waitApplied(1, 4)) return false;
    bridge.request(LR"({"action":"hold","run":1,"op":"arm","epoch":1,"slot":1,"talk":"Ctrl+F2","cough":"","global":false})");
    if (query(1, 4) != L"unknown") return false;
    for (int tick = 0; tick < 10; ++tick) { pause(5); bridge.poll(); }
    if (query(1, 4) != L"unknown") return false;
    bridge.request(LR"({"action":"hold","run":1,"op":"clear","epoch":1})");
    if (query(1, 4) != L"unknown") return false;
    mix(1, 5, true);
    if (query(1, 5) != L"pending" || !waitApplied(1, 5)) return false;
    // Non-sticky confirmation: feed synthetic statuses through the same
    // updatePlanReceipt seam poll() uses. A prior `applied` must not
    // survive a lagging applied receipt, a lost (0) receipt, a
    // superseded accepted serial, or a phase change; opening stays
    // pending even on exact receipts. Real polls re-confirm only when
    // the live status is again exactly applied.
    auto feed = [&](fw::Phase phase, std::uint64_t accepted, std::uint64_t applied) {
        fw::Status status;
        status.phase = phase;
        status.planAccepted = accepted;
        status.planApplied = applied;
        fw::Simulation::feedPlanReceipt(bridge, status);
    };
    auto serial = fw::Simulation::accepted(bridge);
    if (serial < 2) return false;
    feed(fw::Phase::running, serial, serial - 1);
    if (query(1, 5) != L"pending") return false;
    if (!waitApplied(1, 5)) return false;
    feed(fw::Phase::opening, serial, serial);
    if (query(1, 5) != L"pending") return false;
    if (!waitApplied(1, 5)) return false;
    feed(fw::Phase::running, 0, 0);
    if (query(1, 5) != L"unknown") return false;
    mix(1, 6, true);
    if (!waitApplied(1, 6)) return false;
    serial = fw::Simulation::accepted(bridge);
    feed(fw::Phase::running, serial + 1, serial + 1);
    if (query(1, 6) != L"unknown") return false;
    mix(1, 7, true);
    if (!waitApplied(1, 7)) return false;
    serial = fw::Simulation::accepted(bridge);
    feed(fw::Phase::closing, serial, serial);
    if (query(1, 7) != L"unknown") return false;
    mix(1, 8, true);
    if (!waitApplied(1, 8)) return false;
    serial = fw::Simulation::accepted(bridge);
    feed(fw::Phase::idle, serial, serial);
    if (query(1, 8) != L"unknown") return false;
    mix(1, 9, true);
    if (!waitApplied(1, 9)) return false;
    serial = fw::Simulation::accepted(bridge);
    feed(fw::Phase::failed, serial, serial);
    if (query(1, 9) != L"unknown") return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    if (bridge.active() || query(1, 5) != L"unknown") return false;
    if (!startRun(2)) return false;
    if (query(2, 0) != L"unknown" || query(2, 1) != L"unknown") return false;
    mix(2, 1, true);
    if (query(2, 1) != L"pending" || !waitApplied(2, 1)) return false;
    if (!badReply.empty()) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active() && badReply.empty();
}

// Owner-issued observation over real isolated StudioBridge
// probes: only a token issued by the bridge bound to the gate,
// from its own private state and a fresh Session snapshot,
// captures. The diagnostic OwnerObservation/predicate only
// reports owner state; a token from a second bridge with
// identical run/revision/binding, and a moved-from token, all
// fail closed. Non-foreground, mock denial, owner change,
// hold, transfer and unavailable all block issuance.
// planReceipt diagnostics never grant anything.
static bool ownerObservationContract() {
    using fw::json::Value;
    using namespace fw::multitrack_take;
    using namespace fw::take_authorization;
    using namespace fw::take_freshness;
    std::wstring receiptState;
    TestBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    auto query = [&](unsigned run, unsigned revision) {
        receiptState.clear();
        bridge.request(L"{\"action\":\"planReceipt\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) + L",\"query\":1}");
        return receiptState;
    };
    auto mix = [&](unsigned run, unsigned revision, bool open) {
        bridge.request(L"{\"action\":\"mix\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) +
                       L",\"plan\":{\"sends\":[[" + (open ? L"1,1" : L"0,0") +
                       L"]],\"processing\":[[false,false,false]]}}");
    };
    auto waitApplied = [&](unsigned run, unsigned revision) {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            if (query(run, revision) == L"applied") return true;
        }
        return false;
    };
    bridge.request(L"{\"action\":\"start\",\"run\":1,\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                   L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
    if (!bridge.running()) return false;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    const auto observe = [&] { return fw::Simulation::ownerObservation(bridge); };
    const auto issue = [&] { return fw::Simulation::issueOwnerObservation(bridge); };
    const auto identityFor = [](unsigned revision) { return PlanIdentity{1, revision, 0, 1}; };
    const auto roster = [] {
        return std::vector<TakeTrack>{TakeTrack::reviewedTrack(TrackKind::Programme),
                                      TakeTrack::reviewedTrack(TrackKind::Host)};
    }();
    // No mix yet: the private receipt is absent, so no token
    // can be issued, even with both mock grants on.
    if (observe().receiptPresent || issue().has_value()) return false;
    mix(1, 1, true);
    if (query(1, 1) != L"pending" || !waitApplied(1, 1)) return false;
    const auto good = observe();
    if (!fw::ownerObservationAllowsFreshReview(good) || good.run != 1 || good.revision != 1 ||
        good.binding != 0 || !good.receiptConfirmed) return false;
    auto token = issue();
    if (!token.has_value() || !token->issued()) return false;
    auto captured = gate.captureFromIssuedOwner(identityFor(1), std::move(*token));
    if (!captured.has_value()) return false;
    // The moved-from token is dead: presenting it again fails
    // closed and leaves the live capture alone.
    if (token->issued() || gate.captureFromIssuedOwner(identityFor(1), std::move(*token)).has_value())
        return false;
    if (!gate.armFresh(*captured, identityFor(1),
                       ArmRequest{TakeSource::LocalForeground, true, roster, "owner-1", 1}).ok) return false;
    if (!gate.stop().ok) return false;
    // Non-foreground and mock permission denial block issuance.
    bridge.foreground = false;
    if (observe().foreground || issue().has_value()) return false;
    bridge.foreground = true;
    auto keptToken = issue();
    if (!keptToken.has_value()) return false;
    bridge.reviewable = false;
    if (observe().reviewable || issue().has_value()) return false;
    bridge.reviewable = true;
    auto kept = gate.captureFromIssuedOwner(identityFor(1), std::move(*keptToken));
    if (!kept.has_value()) return false;
    if (!gate.armFresh(*kept, identityFor(1),
                       ArmRequest{TakeSource::LocalForeground, true, roster, "owner-2", 2}).ok) return false;
    if (!gate.stop().ok) return false;
    // Owner change: a new revision supersedes the previous one,
    // and a token for the new revision rejects the old identity.
    mix(1, 2, false);
    if (!waitApplied(1, 2) || observe().revision != 2) return false;
    auto revisedToken = issue();
    if (!revisedToken.has_value() ||
        gate.captureFromIssuedOwner(identityFor(1), std::move(*revisedToken)).has_value())
        return false;
    auto revisedToken2 = issue();
    if (!revisedToken2.has_value()) return false;
    auto revised = gate.captureFromIssuedOwner(identityFor(2), std::move(*revisedToken2));
    if (!revised.has_value()) return false;
    if (!gate.cancelReview(*revised)) return false;
    // Hold gate: a closed talk gate blocks issuance, and its
    // safe apply invalidates the private receipt.
    mix(1, 3, false);
    if (!waitApplied(1, 3)) return false;
    bridge.request(LR"({"action":"hold","run":1,"op":"arm","epoch":1,"slot":1,"talk":"Ctrl+F2","cough":"","global":false})");
    const auto heldObs = observe();
    if (!heldObs.holdGate || heldObs.receiptPresent || issue().has_value()) return false;
    bridge.request(LR"({"action":"hold","run":1,"op":"clear","epoch":1})");
    mix(1, 4, true);
    if (!waitApplied(1, 4)) return false;
    // Pending transfer and unavailable block; a planReceipt
    // diagnostic reply (still "applied") grants neither.
    fw::Simulation::setTransfer(bridge, 42);
    if (!observe().transferPending || issue().has_value()) return false;
    fw::Simulation::setTransfer(bridge, 0);
    fw::Simulation::setUnavailable(bridge, 1u << 8);
    if (!observe().unavailable || query(1, 4) != L"applied" || issue().has_value()) return false;
    fw::Simulation::setUnavailable(bridge, 0);
    // A standalone gate (no bound owner) rejects even a genuine
    // token from this bridge.
    {
        MultiTrackTakeCoordinator standaloneTake(2);
        FreshTakeGate standalone(standaloneTake, fw::Simulation::session(bridge));
        auto foreignToken = issue();
        if (!foreignToken.has_value() ||
            standalone.captureFromIssuedOwner(identityFor(4), std::move(*foreignToken)).has_value())
            return false;
    }
    auto finalToken = issue();
    if (!finalToken.has_value()) return false;
    auto final = gate.captureFromIssuedOwner(identityFor(4), std::move(*finalToken));
    if (!final.has_value()) return false;
    if (!gate.cancelReview(*final)) return false;
    // Second bridge, same run/revision/binding values, different
    // bridge and Session objects: its token must not satisfy the
    // first bridge's gate, but must satisfy its own.
    TestBridge other([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    other.request(L"{\"action\":\"start\",\"run\":1,\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                  L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400 && !other.running(); ++tick) { pause(5); other.poll(); }
    if (!other.running()) return false;
    other.request(L"{\"action\":\"mix\",\"run\":1,\"revision\":1,"
                  L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400; ++tick) {
        pause(5);
        other.poll();
        receiptState.clear();
        other.request(L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":1}");
        if (receiptState == L"applied") break;
        if (tick == 399) return false;
    }
    if (fw::Simulation::ownerId(other) == fw::Simulation::ownerId(bridge)) return false;
    auto otherToken = fw::Simulation::issueOwnerObservation(other);
    if (!otherToken.has_value()) return false;
    if (gate.captureFromIssuedOwner(identityFor(1), std::move(*otherToken)).has_value()) return false;
    {
        MultiTrackTakeCoordinator otherTake(2);
        FreshTakeGate otherGate(otherTake, fw::Simulation::session(other),
                                fw::Simulation::ownerId(other));
        auto ownToken = fw::Simulation::issueOwnerObservation(other);
        if (!ownToken.has_value()) return false;
        auto own = otherGate.captureFromIssuedOwner(identityFor(1), std::move(*ownToken));
        if (!own.has_value()) return false;
        if (!otherGate.armFresh(*own, identityFor(1),
                                ArmRequest{TakeSource::LocalForeground, true, roster, "owner-other", 1}).ok)
            return false;
        if (!otherGate.stop().ok) return false;
    }
    other.stop();
    for (int tick = 0; tick < 400 && other.active(); ++tick) { pause(5); other.poll(); }
    if (other.active()) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    const auto stopped = observe();
    return !bridge.active() && !stopped.running && !stopped.receiptPresent && !issue().has_value();
}

// Mock-only foreground review consent over a real isolated
// StudioBridge probe: begin records eligibility only, decide
// needs an explicit approval plus a second live issuance that
// matches the first exactly. Rejection, cancellation and any
// plan, hold, transfer, unavailable, foreground, stop or
// restart change between begin and decide fail closed. The
// happy path returns a token the owner-bound gate accepts.
static bool mockConsentContract() {
    using fw::json::Value;
    using namespace fw::multitrack_take;
    using namespace fw::take_authorization;
    using namespace fw::take_freshness;
    std::wstring receiptState;
    TestBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    auto query = [&](unsigned run, unsigned revision) {
        receiptState.clear();
        bridge.request(L"{\"action\":\"planReceipt\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) + L",\"query\":1}");
        return receiptState;
    };
    auto mix = [&](unsigned run, unsigned revision, bool open) {
        bridge.request(L"{\"action\":\"mix\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) +
                       L",\"plan\":{\"sends\":[[" + (open ? L"1,1" : L"0,0") +
                       L"]],\"processing\":[[false,false,false]]}}");
    };
    auto waitApplied = [&](unsigned run, unsigned revision) {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            if (query(run, revision) == L"applied") return true;
        }
        return false;
    };
    auto startRun = [&](unsigned run) {
        bridge.request(L"{\"action\":\"start\",\"run\":" + std::to_wstring(run) +
                       L",\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                       L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
        for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
        return bridge.running();
    };
    using fw::MockConsent;
    using fw::MockConsentDecision;
    const auto begin = [&](unsigned run, unsigned revision, unsigned binding) {
        return fw::Simulation::beginMockConsent(bridge, run, revision, binding);
    };
    const auto decide = [&](MockConsent& consent, MockConsentDecision decision) {
        return fw::Simulation::decideMockConsent(bridge, std::move(consent), decision);
    };
    const auto roster = [] {
        return std::vector<TakeTrack>{TakeTrack::reviewedTrack(TrackKind::Programme),
                                      TakeTrack::reviewedTrack(TrackKind::Host)};
    }();
    if (!startRun(1)) return false;
    mix(1, 1, true);
    if (!waitApplied(1, 1)) return false;
    // Wrong identity at begin: no review is opened.
    if (begin(1, 2, 0).has_value()) return false;
    // Rejection and cancellation discard, even with live state
    // unchanged.
    {
        auto consent = begin(1, 1, 0);
        if (!consent.has_value() ||
            decide(*consent, MockConsentDecision::rejected).has_value()) return false;
    }
    {
        auto consent = begin(1, 1, 0);
        if (!consent.has_value() ||
            decide(*consent, MockConsentDecision::cancelled).has_value()) return false;
    }
    // Plan change during the modal: serial and revision moved.
    {
        auto consent = begin(1, 1, 0);
        if (!consent.has_value()) return false;
        mix(1, 2, false);
        if (!waitApplied(1, 2) ||
            decide(*consent, MockConsentDecision::approved).has_value()) return false;
    }
    // Pending transfer during the modal.
    {
        auto consent = begin(1, 2, 0);
        if (!consent.has_value()) return false;
        fw::Simulation::setTransfer(bridge, 7);
        if (decide(*consent, MockConsentDecision::approved).has_value()) return false;
        fw::Simulation::setTransfer(bridge, 0);
    }
    // Unavailable port during the modal.
    {
        auto consent = begin(1, 2, 0);
        if (!consent.has_value()) return false;
        fw::Simulation::setUnavailable(bridge, 1u);
        if (decide(*consent, MockConsentDecision::approved).has_value()) return false;
        fw::Simulation::setUnavailable(bridge, 0);
    }
    // Foreground lost during the modal.
    {
        auto consent = begin(1, 2, 0);
        if (!consent.has_value()) return false;
        bridge.foreground = false;
        if (decide(*consent, MockConsentDecision::approved).has_value()) return false;
        bridge.foreground = true;
    }
    // Hold gate during the modal.
    {
        auto consent = begin(1, 2, 0);
        if (!consent.has_value()) return false;
        bridge.request(LR"({"action":"hold","run":1,"op":"arm","epoch":1,"slot":1,"talk":"Ctrl+F2","cough":"","global":false})");
        if (decide(*consent, MockConsentDecision::approved).has_value()) return false;
        bridge.request(LR"({"action":"hold","run":1,"op":"clear","epoch":1})");
        mix(1, 3, true);
        if (!waitApplied(1, 3)) return false;
    }
    // Stop during the modal.
    {
        auto consent = begin(1, 3, 0);
        if (!consent.has_value()) return false;
        bridge.stop();
        for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
        if (bridge.active() || decide(*consent, MockConsentDecision::approved).has_value()) return false;
    }
    // Restart on a new run: consent for the old run cannot be
    // decided, but a fresh review on the new run approves and
    // its token captures through the owner-bound gate.
    if (!startRun(2)) return false;
    mix(2, 1, true);
    if (!waitApplied(2, 1)) return false;
    {
        auto consent = begin(1, 3, 0);
        if (consent.has_value()) return false;
    }
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    auto consent = begin(2, 1, 0);
    if (!consent.has_value()) return false;
    auto token = decide(*consent, MockConsentDecision::approved);
    if (!token.has_value()) return false;
    auto captured = gate.captureFromIssuedOwner(PlanIdentity{2, 1, 0, 1}, std::move(*token));
    if (!captured.has_value()) return false;
    if (!gate.armFresh(*captured, PlanIdentity{2, 1, 0, 1},
                       ArmRequest{TakeSource::LocalForeground, true, roster, "consent-1", 1}).ok)
        return false;
    if (!gate.stop().ok) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active();
}


// Binding change between begin and decide: a review opened
// under binding 0 cannot be approved after the endpoint
// binding moves to 7 (the receipt goes stale until a new mix
// is poll-confirmed under the new binding), and a failed
// decide does not consume the valid later request: a fresh
// begin/decide under binding 7 still issues a token the
// owner-bound gate accepts. The binding is set through the
// Simulation seam because synthetic probes cannot run a
// swapCommit; issuance still requires the real poll
// confirmation and Session snapshot for the new binding.
static bool mockConsentBindingChange() {
    using fw::json::Value;
    using namespace fw::multitrack_take;
    using namespace fw::take_authorization;
    using namespace fw::take_freshness;
    std::wstring receiptState;
    unsigned levels = 0;
    TestBridge bridge([&](std::wstring_view text) {
        if (text.find(L"levels") != text.npos) ++levels;
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    auto query = [&](unsigned run, unsigned revision) {
        receiptState.clear();
        bridge.request(L"{\"action\":\"planReceipt\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) + L",\"query\":1}");
        return receiptState;
    };
    auto mix = [&](unsigned run, unsigned revision, bool open) {
        bridge.request(L"{\"action\":\"mix\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) +
                       L",\"plan\":{\"sends\":[[" + (open ? L"1,1" : L"0,0") +
                       L"]],\"processing\":[[false,false,false]]}}");
    };
    auto waitApplied = [&](unsigned run, unsigned revision) {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            if (query(run, revision) == L"applied") return true;
        }
        return false;
    };
    using fw::MockConsent;
    using fw::MockConsentDecision;
    const auto begin = [&](unsigned run, unsigned revision, unsigned binding) {
        return fw::Simulation::beginMockConsent(bridge, run, revision, binding);
    };
    const auto decide = [&](MockConsent& consent, MockConsentDecision decision) {
        return fw::Simulation::decideMockConsent(bridge, std::move(consent), decision);
    };
    const auto roster = [] {
        return std::vector<TakeTrack>{TakeTrack::reviewedTrack(TrackKind::Programme),
                                      TakeTrack::reviewedTrack(TrackKind::Host)};
    }();
    bridge.request(L"{\"action\":\"start\",\"run\":1,\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                   L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
    if (!bridge.running()) return false;
    mix(1, 1, true);
    if (!waitApplied(1, 1)) return false;
    // Review opened under the unbound ticket.
    auto stale = begin(1, 1, 0);
    if (!stale.has_value()) return false;
    // Endpoint binding moves before the decision: the receipt
    // is stale, so neither the old request nor a premature
    // new-binding request can be opened or approved.
    fw::Simulation::setBinding(bridge, 7);
    if (decide(*stale, MockConsentDecision::approved).has_value()) return false;
    if (stale->issued()) return false; // Failed decide still moves the handle.
    if (begin(1, 1, 7).has_value() || begin(1, 1, 0).has_value()) return false;
    // The failed decide used only read-only snapshots: poll
    // events still arrive on the owner's next poll.
    const unsigned levelsBefore = levels;
    for (int tick = 0; tick < 400 && levels == levelsBefore; ++tick) { pause(5); bridge.poll(); }
    if (levels == levelsBefore) return false;
    // A new mix poll-confirmed under binding 7 opens a valid
    // later request; the earlier rejection did not consume it.
    mix(1, 2, false);
    if (!waitApplied(1, 2)) return false;
    if (begin(1, 2, 0).has_value() || begin(1, 1, 7).has_value()) return false;
    auto consent = begin(1, 2, 7);
    if (!consent.has_value()) return false;
    auto token = decide(*consent, MockConsentDecision::approved);
    if (!token.has_value()) return false;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    auto captured = gate.captureFromIssuedOwner(PlanIdentity{1, 2, 7, 1}, std::move(*token));
    if (!captured.has_value()) return false;
    if (!gate.armFresh(*captured, PlanIdentity{1, 2, 7, 1},
                       ArmRequest{TakeSource::LocalForeground, true, roster, "consent-binding", 1}).ok)
        return false;
    if (!gate.stop().ok) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active();
}


// Repeated independent consent cycles on one probe: a denied
// or cancelled review leaves no residue, a decided handle is
// single-use by move, two reviews opened over unchanged state
// can be decided in either order, and a token decided by a
// second bridge never satisfies the first bridge's gate.
// Failed decides use only read-only snapshots, so poll events
// keep arriving afterwards.
static bool mockConsentRepeatedCyclesAndSingleUse() {
    using fw::json::Value;
    using namespace fw::multitrack_take;
    using namespace fw::take_authorization;
    using namespace fw::take_freshness;
    std::wstring receiptState;
    unsigned levels = 0;
    TestBridge bridge([&](std::wstring_view text) {
        if (text.find(L"levels") != text.npos) ++levels;
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    auto query = [&](unsigned run, unsigned revision) {
        receiptState.clear();
        bridge.request(L"{\"action\":\"planReceipt\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) + L",\"query\":1}");
        return receiptState;
    };
    auto waitApplied = [&](unsigned run, unsigned revision) {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            if (query(run, revision) == L"applied") return true;
        }
        return false;
    };
    using fw::MockConsent;
    using fw::MockConsentDecision;
    const auto begin = [&](unsigned run, unsigned revision, unsigned binding) {
        return fw::Simulation::beginMockConsent(bridge, run, revision, binding);
    };
    const auto decide = [&](MockConsent& consent, MockConsentDecision decision) {
        return fw::Simulation::decideMockConsent(bridge, std::move(consent), decision);
    };
    const auto roster = [] {
        return std::vector<TakeTrack>{TakeTrack::reviewedTrack(TrackKind::Programme),
                                      TakeTrack::reviewedTrack(TrackKind::Host)};
    }();
    const auto armWith = [&](FreshTakeGate& gate, const FreshCapture& captured, unsigned run,
                             unsigned revision, unsigned binding, unsigned generation) {
        return gate.armFresh(captured, PlanIdentity{run, revision, binding, 1},
                             ArmRequest{TakeSource::LocalForeground, true, roster, "cycle", generation}).ok;
    };
    bridge.request(L"{\"action\":\"start\",\"run\":1,\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                   L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
    if (!bridge.running()) return false;
    bridge.request(L"{\"action\":\"mix\",\"run\":1,\"revision\":1,\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    if (!waitApplied(1, 1)) return false;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    // Deny: no token, handle consumed by the move, a second
    // decide on the moved-from handle fails, and poll events
    // still arrive.
    {
        auto consent = begin(1, 1, 0);
        if (!consent.has_value()) return false;
        const unsigned before = levels;
        if (decide(*consent, MockConsentDecision::rejected).has_value() || consent->issued() ||
            decide(*consent, MockConsentDecision::approved).has_value())
            return false;
        for (int tick = 0; tick < 400 && levels == before; ++tick) { pause(5); bridge.poll(); }
        if (levels == before) return false;
    }
    // Cancel, then a fresh approve on the same identity works.
    {
        auto consent = begin(1, 1, 0);
        if (!consent.has_value() || decide(*consent, MockConsentDecision::cancelled).has_value())
            return false;
        auto retry = begin(1, 1, 0);
        if (!retry.has_value()) return false;
        auto token = decide(*retry, MockConsentDecision::approved);
        if (!token.has_value()) return false;
        auto captured = gate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*token));
        if (!captured.has_value() || !gate.cancelReview(*captured)) return false;
    }
    // A second begin over unchanged state supersedes the first:
    // only the latest review can be decided. The superseded
    // approval fails closed, the live one yields a token that
    // arms through the same gate, and deciding the superseded
    // handle first does not veto the live one.
    {
        auto first = begin(1, 1, 0);
        auto second = begin(1, 1, 0);
        if (!first.has_value() || !second.has_value()) return false;
        if (decide(*first, MockConsentDecision::approved).has_value()) return false;
        auto tokenB = decide(*second, MockConsentDecision::approved);
        if (!tokenB.has_value()) return false;
        auto capturedB = gate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*tokenB));
        if (!capturedB.has_value() || !armWith(gate, *capturedB, 1, 1, 0, 1)) return false;
        if (!gate.stop().ok) return false;
    }
    {
        auto first = begin(1, 1, 0);
        auto second = begin(1, 1, 0);
        if (!first.has_value() || !second.has_value()) return false;
        if (decide(*first, MockConsentDecision::rejected).has_value()) return false;
        auto token = decide(*second, MockConsentDecision::approved);
        if (!token.has_value()) return false;
        auto captured = gate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*token));
        if (!captured.has_value() || !gate.cancelReview(*captured)) return false;
    }
    // A failed begin (wrong identity) supersedes nothing: the
    // review already open can still be decided.
    {
        auto consent = begin(1, 1, 0);
        if (!consent.has_value() || begin(1, 2, 0).has_value()) return false;
        auto token = decide(*consent, MockConsentDecision::approved);
        if (!token.has_value()) return false;
        auto captured = gate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*token));
        if (!captured.has_value() || !gate.cancelReview(*captured)) return false;
    }
    // A second bridge with identical run/revision/binding
    // decides its own token, but the first bridge's gate
    // rejects it; its own gate accepts it.
    {
        TestBridge other([&](std::wstring_view text) {
            const auto data = Value::parse(text);
            if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
        }, {}, true);
        other.request(L"{\"action\":\"start\",\"run\":1,\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                      L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
        for (int tick = 0; tick < 400 && !other.running(); ++tick) { pause(5); other.poll(); }
        if (!other.running()) return false;
        other.request(L"{\"action\":\"mix\",\"run\":1,\"revision\":1,\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            other.poll();
            receiptState.clear();
            other.request(L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":1}");
            if (receiptState == L"applied") break;
            if (tick == 399) return false;
        }
        auto consent = fw::Simulation::beginMockConsent(other, 1, 1, 0);
        if (!consent.has_value()) return false;
        auto foreign = fw::Simulation::decideMockConsent(other, std::move(*consent),
                                                         MockConsentDecision::approved);
        if (!foreign.has_value()) return false;
        if (gate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*foreign)).has_value())
            return false;
        MultiTrackTakeCoordinator otherTake(2);
        FreshTakeGate otherGate(otherTake, fw::Simulation::session(other),
                                fw::Simulation::ownerId(other));
        auto ownConsent = fw::Simulation::beginMockConsent(other, 1, 1, 0);
        if (!ownConsent.has_value()) return false;
        auto own = fw::Simulation::decideMockConsent(other, std::move(*ownConsent),
                                                     MockConsentDecision::approved);
        if (!own.has_value()) return false;
        auto ownCaptured = otherGate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*own));
        if (!ownCaptured.has_value() || !armWith(otherGate, *ownCaptured, 1, 1, 0, 1) ||
            !otherGate.stop().ok)
            return false;
        other.stop();
        for (int tick = 0; tick < 400 && other.active(); ++tick) { pause(5); other.poll(); }
        if (other.active()) return false;
    }
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active();
}

// Supersession across a restart: the Session epoch is
// lifetime-monotonic, so a consent opened before a stop
// cannot be decided after the restart even though the plan
// serial is re-issued from 1. A fresh begin on the
// restarted run decides normally.
static bool mockConsentSupersessionAndRestart() {
    using fw::json::Value;
    using namespace fw::multitrack_take;
    using namespace fw::take_authorization;
    using namespace fw::take_freshness;
    std::wstring receiptState;
    TestBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    auto waitApplied = [&](unsigned run, unsigned revision) {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            receiptState.clear();
            bridge.request(L"{\"action\":\"planReceipt\",\"run\":" + std::to_wstring(run) +
                           L",\"revision\":" + std::to_wstring(revision) + L",\"query\":1}");
            if (receiptState == L"applied") return true;
        }
        return false;
    };
    auto startRun = [&](unsigned run) {
        bridge.request(L"{\"action\":\"start\",\"run\":" + std::to_wstring(run) +
                       L",\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                       L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
        for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
        return bridge.running();
    };
    using fw::MockConsent;
    using fw::MockConsentDecision;
    const auto begin = [&](unsigned run, unsigned revision, unsigned binding) {
        return fw::Simulation::beginMockConsent(bridge, run, revision, binding);
    };
    const auto decide = [&](MockConsent& consent, MockConsentDecision decision) {
        return fw::Simulation::decideMockConsent(bridge, std::move(consent), decision);
    };
    if (!startRun(1)) return false;
    bridge.request(L"{\"action\":\"mix\",\"run\":1,\"revision\":1,\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    if (!waitApplied(1, 1)) return false;
    const auto beforeRestart = fw::Simulation::session(bridge).planReceiptSnapshot();
    if (beforeRestart.runEpoch == 0 || beforeRestart.planApplied == 0) return false;
    auto stale = begin(1, 1, 0);
    if (!stale.has_value()) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    if (bridge.active()) return false;
    // Restart re-issues the same serial under a new epoch:
    // the old consent must not decide. (Run numbers are monotonic in
    // StudioBridge, so the restart uses run 2; the epoch
    // snapshot below is what distinguishes the reused serial.)
    if (!startRun(2)) return false;
    bridge.request(L"{\"action\":\"mix\",\"run\":2,\"revision\":1,\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    if (!waitApplied(2, 1)) return false;
    const auto afterRestart = fw::Simulation::session(bridge).planReceiptSnapshot();
    // The restart replays start+mix, so the serial returns
    // to the same value under a strictly newer epoch.
    if (afterRestart.planApplied != beforeRestart.planApplied ||
        afterRestart.runEpoch <= beforeRestart.runEpoch) return false;
    if (decide(*stale, MockConsentDecision::approved).has_value()) return false;
    auto consent = begin(2, 1, 0);
    if (!consent.has_value()) return false;
    auto token = decide(*consent, MockConsentDecision::approved);
    if (!token.has_value()) return false;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    auto captured = gate.captureFromIssuedOwner(PlanIdentity{2, 1, 0, 1}, std::move(*token));
    if (!captured.has_value() || !gate.cancelReview(*captured)) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active();
}

// Queued-swap and applied-serial admission, in owner order.
// StudioBridge calls all belong to the owner's UI thread and
// Session::replace / planReceiptSnapshot take the Session
// mutex, so there is no concurrent admission path to lock:
// the renderer entry, the queued-transfer window and the
// post-mix revision move are exercised in a fixed order with
// the existing Simulation seams, never with a fabricated
// all-true state. A probe renderer swap is rejected before
// any Session replace, a queued transfer blocks begin and
// decide, a failed begin does not supersede the live review,
// and a consent opened before a mix revision moves cannot
// decide afterwards.
static bool queuedSwapAndStaleBindingAdmission() {
    using fw::json::Value;
    std::wstring receiptState;
    unsigned swapRejected = 0;
    TestBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
        if ((data[L"type"].string() == L"swapReview" || data[L"type"].string() == L"swapResult") &&
            data[L"why"].string() == L"rejected")
            ++swapRejected;
    }, {}, true);
    auto query = [&](unsigned run, unsigned revision) {
        receiptState.clear();
        bridge.request(L"{\"action\":\"planReceipt\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) + L",\"query\":1}");
        return receiptState;
    };
    auto waitApplied = [&](unsigned run, unsigned revision) {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            if (query(run, revision) == L"applied") return true;
        }
        return false;
    };
    auto mix = [&](unsigned run, unsigned revision) {
        bridge.request(L"{\"action\":\"mix\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) +
                       L",\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    };
    using fw::MockConsent;
    using fw::MockConsentDecision;
    const auto begin = [&](unsigned run, unsigned revision, unsigned binding) {
        return fw::Simulation::beginMockConsent(bridge, run, revision, binding);
    };
    const auto decide = [&](MockConsent& consent, MockConsentDecision decision) {
        return fw::Simulation::decideMockConsent(bridge, std::move(consent), decision);
    };
    bridge.request(L"{\"action\":\"start\",\"run\":1,\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                   L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
    if (!bridge.running()) return false;
    mix(1, 1);
    if (!waitApplied(1, 1)) return false;
    // Renderer swap entry on a probe: rejected, and the run,
    // receipt and admission path are untouched.
    bridge.request(LR"({"action":"swapReview","run":1,"scan":1,"revision":1,"output":false,"slot":1,"from":"x","to":"y"})");
    bridge.request(LR"({"action":"swapCommit","run":1,"scan":1,"ticket":99})");
    bridge.request(LR"({"action":"swapCancel","run":1,"scan":1})");
    if (swapRejected != 2 || !bridge.running() || query(1, 1) != L"applied") return false;
    if (!fw::Simulation::issueOwnerObservation(bridge).has_value()) return false;
    // Queued swap: the bridge transfer ticket is set
    // synchronously at commit on the owner thread, before the
    // worker applies it. Begin and decide both fail closed;
    // the failed begin does not supersede the live review.
    auto consent = begin(1, 1, 0);
    if (!consent.has_value()) return false;
    fw::Simulation::setTransfer(bridge, 42);
    if (fw::Simulation::issueOwnerObservation(bridge).has_value() || begin(1, 1, 0).has_value())
        return false;
    fw::Simulation::setTransfer(bridge, 0);
    auto token = decide(*consent, MockConsentDecision::approved);
    if (!token.has_value()) return false;
    // A decide attempted while a transfer is queued is
    // consumed and fails; a fresh review then works.
    auto queued = begin(1, 1, 0);
    if (!queued.has_value()) return false;
    fw::Simulation::setTransfer(bridge, 42);
    if (decide(*queued, MockConsentDecision::approved).has_value()) return false;
    fw::Simulation::setTransfer(bridge, 0);
    // Revision move: a consent opened at revision 1 cannot
    // decide once the owner has accepted revision 2, even
    // before the new plan is poll-confirmed.
    auto stale = begin(1, 1, 0);
    if (!stale.has_value()) return false;
    mix(1, 2);
    if (decide(*stale, MockConsentDecision::approved).has_value()) return false;
    if (!waitApplied(1, 2)) return false;
    if (!begin(1, 2, 0).has_value()) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active();
}

// Object lifecycle of the real issuance -> take-gate path: an
// OwnerIssuedObservation stores only ids and values, never a
// pointer into its issuing bridge or Session. It therefore
// stays a valid issued() handle after the issuer is destroyed,
// but a gate bound to a different owner or a different Session
// object must reject it, because owner ids and Session
// instance ids are never reused.
static bool issuedTokenOutlivesIssuerBridge() {
    using fw::json::Value;
    using namespace fw::multitrack_take;
    using namespace fw::take_freshness;
    std::wstring receiptState;
    std::optional<fw::OwnerIssuedObservation> token;
    std::uint64_t firstOwner = 0, firstSession = 0;
    {
        TestBridge bridge([&](std::wstring_view text) {
            const auto data = Value::parse(text);
            if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
        }, {}, true);
        bridge.request(L"{\"action\":\"start\",\"run\":1,\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                       L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
        for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
        if (!bridge.running()) return false;
        bridge.request(L"{\"action\":\"mix\",\"run\":1,\"revision\":1,\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            receiptState.clear();
            bridge.request(L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":1}");
            if (receiptState == L"applied") break;
            if (tick == 399) return false;
        }
        token = fw::Simulation::issueOwnerObservation(bridge);
        if (!token.has_value()) return false;
        firstOwner = fw::Simulation::ownerId(bridge);
        firstSession = fw::Simulation::session(bridge).planReceiptSnapshot().sessionId;
        bridge.stop();
        for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
        if (bridge.active()) return false;
    } // Issuing bridge and its Session are destroyed here.
    if (!token->issued()) return false;
    TestBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    bridge.request(L"{\"action\":\"start\",\"run\":1,\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                   L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
    if (!bridge.running()) return false;
    bridge.request(L"{\"action\":\"mix\",\"run\":1,\"revision\":1,\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400; ++tick) {
        pause(5);
        bridge.poll();
        receiptState.clear();
        bridge.request(L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":1}");
        if (receiptState == L"applied") break;
        if (tick == 399) return false;
    }
    if (fw::Simulation::ownerId(bridge) == firstOwner ||
        fw::Simulation::session(bridge).planReceiptSnapshot().sessionId == firstSession)
        return false; // Ids must not be recycled onto the new objects.
    // A gate bound to the dead issuer's owner id but the new
    // Session rejects on session id; a gate bound to the new
    // owner rejects on owner id. Neither touches its registry.
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate oldOwnerGate(take, fw::Simulation::session(bridge), firstOwner);
    if (oldOwnerGate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*token)).has_value())
        return false;
    if (oldOwnerGate.hasLiveCapture()) return false;
    MultiTrackTakeCoordinator take2(2);
    FreshTakeGate newOwnerGate(take2, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    auto fresh = fw::Simulation::issueOwnerObservation(bridge);
    if (!fresh.has_value()) return false;
    // The new owner's gate accepts its own fresh token; the
    // moved-from handle it leaves behind admits nothing.
    auto own = newOwnerGate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*fresh));
    if (!own.has_value() || !newOwnerGate.cancelReview(*own)) return false;
    if (newOwnerGate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*fresh)).has_value())
        return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active();
}

// Termination pre-state: a token issued while running must
// fail closed, with a clear nullopt and an untouched gate
// registry, once the run has stopped. A fresh issuance on the
// restarted run captures normally through the same gate.
static bool issuedTokenFailsClosedAfterStop() {
    using fw::json::Value;
    using namespace fw::multitrack_take;
    using namespace fw::take_freshness;
    std::wstring receiptState;
    TestBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    auto waitApplied = [&](unsigned run, unsigned revision) {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            receiptState.clear();
            bridge.request(L"{\"action\":\"planReceipt\",\"run\":" + std::to_wstring(run) +
                           L",\"revision\":" + std::to_wstring(revision) + L",\"query\":1}");
            if (receiptState == L"applied") return true;
        }
        return false;
    };
    auto startRun = [&](unsigned run) {
        bridge.request(L"{\"action\":\"start\",\"run\":" + std::to_wstring(run) +
                       L",\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                       L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
        for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
        return bridge.running();
    };
    if (!startRun(1)) return false;
    bridge.request(L"{\"action\":\"mix\",\"run\":1,\"revision\":1,\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    if (!waitApplied(1, 1)) return false;
    auto token = fw::Simulation::issueOwnerObservation(bridge);
    if (!token.has_value()) return false;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    if (bridge.active()) return false;
    if (gate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*token)).has_value())
        return false;
    if (gate.hasLiveCapture() || gate.hasFreshApproval()) return false;
    if (!startRun(2)) return false;
    bridge.request(L"{\"action\":\"mix\",\"run\":2,\"revision\":1,\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    if (!waitApplied(2, 1)) return false;
    auto fresh = fw::Simulation::issueOwnerObservation(bridge);
    if (!fresh.has_value()) return false;
    auto captured = gate.captureFromIssuedOwner(PlanIdentity{2, 1, 0, 1}, std::move(*fresh));
    if (!captured.has_value() || !gate.cancelReview(*captured)) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active();
}

// Owner issuance and mock consent must not consume poll
// events: issuing a token, beginning/deciding a review and
// capturing through the gate use only read-only snapshots,
// so the owner's next poll() still delivers levels and the
// planReceipt diagnostic still answers from live state.
static bool ownerIssuancePreservesPollEvents() {
    using fw::json::Value;
    using namespace fw::take_freshness;
    unsigned levels = 0;
    std::wstring receiptState;
    TestBridge bridge([&](std::wstring_view text) {
        if (text.find(L"levels") != text.npos) ++levels;
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    bridge.request(L"{\"action\":\"start\",\"run\":1,\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                   L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
    if (!bridge.running()) return false;
    bridge.request(L"{\"action\":\"mix\",\"run\":1,\"revision\":1,"
                   L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
    for (int tick = 0; tick < 400; ++tick) {
        pause(5);
        bridge.poll();
        receiptState.clear();
        bridge.request(L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":1}");
        if (receiptState == L"applied") break;
        if (tick == 399) return false;
    }
    const unsigned levelsBefore = levels;
    auto token = fw::Simulation::issueOwnerObservation(bridge);
    if (!token.has_value()) return false;
    auto consent = fw::Simulation::beginMockConsent(bridge, 1, 1, 0);
    if (!consent.has_value()) return false;
    auto decided = fw::Simulation::decideMockConsent(bridge, std::move(*consent),
                                                     fw::MockConsentDecision::approved);
    if (!decided.has_value()) return false;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    auto captured = gate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*decided));
    if (!captured.has_value()) return false;
    // Poll events still arrive after all of the above.
    for (int tick = 0; tick < 400 && levels == levelsBefore; ++tick) { pause(5); bridge.poll(); }
    if (levels == levelsBefore) return false;
    receiptState.clear();
    bridge.request(L"{\"action\":\"planReceipt\",\"run\":1,\"revision\":1,\"query\":1}");
    if (receiptState != L"applied") return false;
    if (!gate.cancelReview(*captured)) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active();
}

// Host-consent callback end to end: requestOwnerConsent() opens a
// mock review, runs the scripted host prompt while pending, and
// decides through the re-issuing path. Approval yields a token
// the owner-bound gate captures; rejection, cancellation and
// window loss grant nothing, and a binding, serial or run/epoch
// change during the prompt fails the approval even when the
// prompt reports approved. A re-entrant request fails closed.
static bool hostConsentCallbackContract() {
    using fw::json::Value;
    using namespace fw::multitrack_take;
    using namespace fw::take_authorization;
    using namespace fw::take_freshness;
    std::wstring receiptState;
    TestBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    auto query = [&](unsigned run, unsigned revision) {
        receiptState.clear();
        bridge.request(L"{\"action\":\"planReceipt\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) + L",\"query\":1}");
        return receiptState;
    };
    auto mix = [&](unsigned run, unsigned revision, bool open) {
        bridge.request(L"{\"action\":\"mix\",\"run\":" + std::to_wstring(run) +
                       L",\"revision\":" + std::to_wstring(revision) +
                       L",\"plan\":{\"sends\":[[" + (open ? L"1,1" : L"0,0") +
                       L"]],\"processing\":[[false,false,false]]}}");
    };
    auto waitApplied = [&](unsigned run, unsigned revision) {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            if (query(run, revision) == L"applied") return true;
        }
        return false;
    };
    auto startRun = [&](unsigned run) {
        bridge.request(L"{\"action\":\"start\",\"run\":" + std::to_wstring(run) +
                       L",\"probe\":true,\"inputs\":[\"x\"],\"outputs\":[\"y\"],"
                       L"\"plan\":{\"sends\":[[1,1]],\"processing\":[[false,false,false]]}}");
        for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
        return bridge.running();
    };
    const auto request = [&](unsigned run, unsigned revision, unsigned binding) {
        return fw::Simulation::requestOwnerConsent(bridge, run, revision, binding);
    };
    const auto roster = [] {
        return std::vector<TakeTrack>{TakeTrack::reviewedTrack(TrackKind::Programme),
                                      TakeTrack::reviewedTrack(TrackKind::Host)};
    }();
    if (!startRun(1)) return false;
    mix(1, 1, true);
    if (!waitApplied(1, 1)) return false;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    // Default prompt denies, and a wrong identity never runs it.
    if (request(1, 1, 0).has_value() || fw::Simulation::consentPending(bridge) ||
        bridge.consentCalls != 1) return false;
    if (request(1, 999, 0).has_value() || bridge.consentCalls != 1) return false;
    // Happy path: pending is visible inside the prompt, approval
    // yields a token the gate captures and arms.
    bool pendingSeen = false;
    bridge.consentOutcome = fw::OwnerConsentOutcome::approved;
    bridge.consentAction = [&](TestBridge& host) { pendingSeen = fw::Simulation::consentPending(host); };
    auto token = request(1, 1, 0);
    bridge.consentAction = nullptr;
    if (!pendingSeen || !token.has_value() || fw::Simulation::consentPending(bridge)) return false;
    {
        auto captured = gate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*token));
        if (!captured.has_value() ||
            !gate.armFresh(*captured, PlanIdentity{1, 1, 0, 1},
                           ArmRequest{TakeSource::LocalForeground, true, roster, "host-1", 1}).ok ||
            !gate.stop().ok) return false;
    }
    // Rejection, cancellation and window loss grant nothing.
    for (const auto outcome : {fw::OwnerConsentOutcome::rejected,
                               fw::OwnerConsentOutcome::cancelled,
                               fw::OwnerConsentOutcome::windowLost}) {
        bridge.consentOutcome = outcome;
        if (request(1, 1, 0).has_value() || fw::Simulation::consentPending(bridge)) return false;
    }
    // Binding moves during the prompt: an approved report still
    // fails the re-issuance. Re-mix under the restored binding.
    bridge.consentOutcome = fw::OwnerConsentOutcome::approved;
    bridge.consentAction = [](TestBridge& host) { fw::Simulation::setBinding(host, 7); };
    if (request(1, 1, 0).has_value()) return false;
    bridge.consentAction = nullptr;
    fw::Simulation::setBinding(bridge, 0);
    mix(1, 2, false);
    if (!waitApplied(1, 2)) return false;
    // Serial (revision) moves during the prompt: the approval is
    // for the old plan, so decide fails closed.
    bridge.consentAction = [&](TestBridge&) { mix(1, 3, false); waitApplied(1, 3); };
    if (request(1, 2, 0).has_value()) return false;
    bridge.consentAction = nullptr;
    // A re-entrant request during the prompt fails closed while
    // the outer approved prompt still yields a valid token.
    bool reentered = false;
    bridge.consentAction = [&](TestBridge& host) {
        reentered = !fw::Simulation::requestOwnerConsent(host, 1, 3, 0).has_value();
    };
    auto reenteredToken = request(1, 3, 0);
    bridge.consentAction = nullptr;
    if (!reentered || !reenteredToken.has_value()) return false;
    {
        auto captured = gate.captureFromIssuedOwner(PlanIdentity{1, 3, 0, 1}, std::move(*reenteredToken));
        if (!captured.has_value() ||
            !gate.armFresh(*captured, PlanIdentity{1, 3, 0, 1},
                           ArmRequest{TakeSource::LocalForeground, true, roster, "host-2", 2}).ok ||
            !gate.stop().ok) return false;
    }
    // Run/epoch changes during the prompt (stop then start a new
    // run): the approval is for a dead epoch and fails closed,
    // but a fresh prompt on the new run approves and captures.
    bridge.consentAction = [&](TestBridge& host) {
        host.stop();
        for (int tick = 0; tick < 400 && host.active(); ++tick) { pause(5); host.poll(); }
        startRun(2);
        mix(2, 1, true);
        waitApplied(2, 1);
    };
    if (request(1, 3, 0).has_value()) return false;
    bridge.consentAction = nullptr;
    auto fresh = request(2, 1, 0);
    if (!fresh.has_value()) return false;
    {
        auto captured = gate.captureFromIssuedOwner(PlanIdentity{2, 1, 0, 1}, std::move(*fresh));
        if (!captured.has_value() ||
            !gate.armFresh(*captured, PlanIdentity{2, 1, 0, 1},
                           ArmRequest{TakeSource::LocalForeground, true, roster, "host-3", 3}).ok ||
            !gate.stop().ok) return false;
    }
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active() && !fw::Simulation::consentPending(bridge);
}


// Foreground loss during the prompt: an approved report from a
// host that is no longer foreground fails the deciding
// re-issuance (canSwap() is re-read), while restoring
// foreground and asking again yields a capturable token.
// Distinct from hostConsentCallbackContract, which moves
// binding, serial and run/epoch during the prompt.
static bool hostConsentForegroundLossDuringPrompt() {
    using fw::json::Value;
    using namespace fw::multitrack_take;
    using namespace fw::take_authorization;
    using namespace fw::take_freshness;
    std::wstring receiptState;
    TestBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"planReceipt") receiptState = data[L"state"].string();
    }, {}, true);
    auto startRun = [&] {
        bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})");
        for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
        return bridge.running();
    };
    auto waitApplied = [&] {
        for (int tick = 0; tick < 400; ++tick) {
            pause(5);
            bridge.poll();
            receiptState.clear();
            bridge.request(LR"({"action":"planReceipt","run":1,"revision":1,"query":1})");
            if (receiptState == L"applied") return true;
        }
        return false;
    };
    if (!startRun()) return false;
    bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})");
    if (!waitApplied()) return false;
    MultiTrackTakeCoordinator take(2);
    FreshTakeGate gate(take, fw::Simulation::session(bridge), fw::Simulation::ownerId(bridge));
    bridge.consentOutcome = fw::OwnerConsentOutcome::approved;
    bridge.consentAction = [](TestBridge& host) { host.foreground = false; };
    if (fw::Simulation::requestOwnerConsent(bridge, 1, 1, 0).has_value()) return false;
    bridge.consentAction = nullptr;
    bridge.foreground = true;
    auto token = fw::Simulation::requestOwnerConsent(bridge, 1, 1, 0);
    if (!token.has_value()) return false;
    const auto roster = std::vector<TakeTrack>{TakeTrack::reviewedTrack(TrackKind::Programme),
                                               TakeTrack::reviewedTrack(TrackKind::Host)};
    auto captured = gate.captureFromIssuedOwner(PlanIdentity{1, 1, 0, 1}, std::move(*token));
    if (!captured.has_value() ||
        !gate.armFresh(*captured, PlanIdentity{1, 1, 0, 1},
                       ArmRequest{TakeSource::LocalForeground, true, roster, "host-fg", 1}).ok ||
        !gate.stop().ok) return false;
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return !bridge.active() && !fw::Simulation::consentPending(bridge);
}

// No consent request exists: the mock consent contract is
// reachable only through the owner's private C++ pair, never
// through the renderer request surface, so such actions are
// rejected like any unknown action and change nothing.
static bool consentHasNoRequestEntry() {
    unsigned rejected = 0;
    TestBridge bridge([&](std::wstring_view text) {
        if (text.find(L"rejected") != text.npos) ++rejected;
    }, {}, true);
    bridge.request(LR"({"action":"mockConsent","run":1,"revision":1,"binding":0})");
    bridge.request(LR"({"action":"consent","run":1,"decision":"approved"})");
    bridge.request(LR"({"action":"takeConsent","run":1,"revision":1})");
    bridge.request(LR"({"action":"issueOwnerObservation","run":1})");
    bridge.request(LR"({"action":"requestOwnerConsent","run":1,"revision":1,"binding":0})");
    bridge.request(LR"({"action":"reviewConsent","run":1,"revision":1,"binding":0})");
    return rejected == 6 && !bridge.active() && !bridge.running();
}

int main() {
    if (!programmeControl()) return 20;
    if (!compressorLevels()) return 22;
    if (!planReceiptDiagnostic()) return 23;
    if (!ownerObservationContract()) return 24;
    if (!mockConsentContract()) return 25;
    if (!mockConsentBindingChange()) return 28;
    if (!mockConsentRepeatedCyclesAndSingleUse()) return 29;
    if (!mockConsentSupersessionAndRestart()) return 30;
    if (!queuedSwapAndStaleBindingAdmission()) return 31;
    if (!issuedTokenOutlivesIssuerBridge()) return 32;
    if (!issuedTokenFailsClosedAfterStop()) return 33;
    if (!ownerIssuancePreservesPollEvents()) return 26;
    if (!consentHasNoRequestEntry()) return 27;
    if (!hostConsentCallbackContract()) return 34;
    if (!hostConsentForegroundLossDuringPrompt()) return 35;
    int rejected = 0, levels = 0, events = 0;
    int measured = 0, inspected = 0;
    if (!fw::panelRequest(std::wstring(256,L'{')) || fw::panelRequest(std::wstring(257,L'{'))) return 90;
    std::wstring layout=LR"({"panel":"save",)";
    layout.resize(512,L' ');
    if (!fw::panelRequest(layout) || fw::panelRequest(layout+L" ")) return 91;
    fw::StudioBridge bridge([&](std::wstring_view value) {
        if (value.find(L"rejected") != value.npos) ++rejected;
        if (value.find(L"levels") != value.npos) {
            const auto data = fw::json::Value::parse(value);
            if (data[L"fullScale"].number() == 0) ++levels;
            if (const auto* capture = data.find(L"capture")) {
                if ((*capture)[L"selection"].number()!=17 || !(*capture)[L"packet"].boolean() ||
                    (*capture)[L"raw"].number()!=(*capture)[L"processed"].number())
                    throw std::logic_error("Capture interval or subscription mismatch");
                ++inspected;
            }
            if (const auto* load = data.find(L"workerLoad")) {
                if (load->number() < 0 || load->number() > 100) throw std::logic_error("Bad worker load");
                ++measured;
            }
        }
        if (value.find(L"\"hotkey\"") != value.npos) ++events;
    }, {}, true);
    bridge.request(LR"({"action":"devices"})");
    bridge.request(LR"({"action":"start","run":1,"probe":false})");
    bridge.request(LR"({"action":"observe","id":1})");
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[500,1]],"processing":[[false,false,false]]}})");
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[],"processing":[[false,false,false]]}})");
    if (rejected != 5 || bridge.active()) return 1;
    // An object with the expected number of entries is not a list of channels.
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":{"x":1},"outputs":["y"],"plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})");
    if (rejected != 6 || bridge.active()) return 1;
    rejected = 5;
    constexpr auto start = LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})";
    bridge.request(start);
    if (!bridge.active()) return 2;
    for (int tick = 0; tick < 400 && levels < 2; ++tick) { pause(5); bridge.poll(); }
    if (!levels || measured || inspected) return 3;
    bridge.request(LR"({"action":"inspectInput","run":1,"selection":17})");
    bridge.request(LR"({"action":"inspectInput","run":2,"selection":33})");
    bridge.request(LR"({"action":"inspectInput","run":1,"selection":"bad"})");
    for (int i=0; i<400 && !inspected; ++i) { pause(5); bridge.poll(); }
    if (!inspected || !bridge.running()) return 31;
    bridge.request(LR"({"action":"inspectInput","run":1,"selection":0})");
    inspected=0;
    bridge.request(LR"({"action":"panelLoad","run":1,"enabled":true})");
    for (int i = 0; i < 400 && !measured; ++i) { pause(5); bridge.poll(); }
    if (!measured) return 20;
    bridge.request(LR"({"action":"panelLoad","run":1,"enabled":false})");
    bridge.request(LR"({"action":"panelLoad","run":2,"enabled":true})");
    bridge.request(LR"({"action":"panelLoad","run":1,"enabled":"yes"})");
    bridge.request(LR"({"action":"panelLoad","run":1,"slot":2})");
    measured = 0;
    for (int i = 0; i < 25; ++i) { pause(5); bridge.poll(); }
    if (measured) return 21;
    bridge.request(LR"({"action":"mix","run":1,"revision":2,"plan":{"sends":[[0,0]],"processing":[[false,true,false]]}})");
    bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":null})");
    bridge.request(LR"({"action":"mix","run":2,"revision":1,"plan":null})");
    if (rejected != 5) return 4;
    bridge.request(LR"({"action":"stop"})");
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    if (bridge.active() || inspected) return 5;
    bridge.request(start);
    if (bridge.active() || rejected != 6) return 6;

    const std::wstring prefix = LR"({"action":"start","run":2,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[1,1]],)";
    const auto invalid = [&](const std::wstring& fields) {
        const int before = rejected;
        bridge.request(prefix + fields + L"}}");
        return rejected == before + 1 && !bridge.active();
    };
    for (const auto fields : {
        LR"("processing":[[false,false,false,true]])",
        LR"("processing":[[false,false,false,true,1]])",
        LR"("processing":[[false,false,false]],"syncMs":[-1])",
        LR"("processing":[[false,false,false]],"syncMs":[251])",
        LR"("processing":[[false,false,false]],"syncMs":[1.5])",
        LR"("processing":[[false,false,false]],"syncMs":[])",
        LR"("processing":[[false,false,false]],"busMono":[])",
        LR"("processing":[[false,false,false]],"busSwap":[0])",
        LR"("processing":[[false,false,false]],"busMono":[true],"busSwap":[true])"
    }) if (!invalid(fields)) return 7;
    const std::wstring withGate = LR"("processing":[[false,true,false,true,true,)";
    for (const auto shape : {
        LR"({"threshold":-30,"attack":1,"hold":2,"release":3})",
        LR"({"threshold":-9,"attack":1,"hold":2,"release":3,"damping":-60})",
        LR"({"threshold":-30,"attack":1001,"hold":2,"release":3,"damping":-60})",
        LR"({"threshold":-30,"attack":1,"hold":5001,"release":3,"damping":-60})",
        LR"({"threshold":-30,"attack":1,"hold":2,"release":-1,"damping":-60})",
        LR"({"threshold":-30,"attack":1,"hold":2,"release":3,"damping":-61})"
    }) if (!invalid(withGate + shape + L"]]")) return 8;

    const int failures = rejected;
    levels = 0;
    bridge.request(LR"({"action":"start","run":2,"probe":true,"inputs":["x"],
        "outputs":["a","b","c","d","e","f","g","h"],"plan":{
        "sends":[[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1]],
        "processing":[[false,true,false,true,true,{"threshold":-60,"attack":0,"hold":5000,"release":5000,"damping":-10}]],
        "syncMs":[0,12,0,0,0,0,0,250],
        "busMono":[false,false,false,false,false,false,true,false],
        "busSwap":[false,false,false,false,false,false,false,true]}})");
    for (int tick = 0; tick < 400 && !levels && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    if (!levels || rejected != failures) return 9;
    bridge.request(LR"({"action":"mix","run":2,"revision":1,"plan":{
        "sends":[[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1]],
        "processing":[[false,false,false,false,true]]}})");
    if (!bridge.active() || rejected != failures) return 10;
    if (bridge.timer(false) != 35 || bridge.timer(true) != 250) return 12;
    levels = 0;
    for (int i=0; i<6; ++i) { pause(8); bridge.poll(true); }
    if (levels) return 13;
    // Isolated hosts simulate a registration conflict and never touch Windows keys.
    bridge.request(LR"({"action":"hotkeys","run":2,"epoch":1,"keys":["Ctrl+F7"],"toggle":"Ctrl+F7","slot":1,"muted":false})");
    if (bridge.registered() || bridge.conflicts()!=1 || bridge.muted()!=0) return 14;
    bridge.trayToggle();
    if (events!=1 || bridge.muted()!=-1 || bridge.timer(true)!=35) return 15;
    bridge.request(LR"({"action":"keyState","run":1,"epoch":1,"serial":1,"muted":true})");
    bridge.request(LR"({"action":"keyState","run":2,"epoch":2,"serial":1,"muted":true})");
    bridge.request(LR"({"action":"keyState","run":2,"epoch":1,"serial":2,"muted":true})");
    if (bridge.muted()!=-1) return 16;
    bridge.request(LR"({"action":"mix","run":2,"revision":2,"plan":{
        "sends":[[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0]],
        "processing":[[false,false,false]]}})");
    bridge.request(LR"({"action":"keyState","run":2,"epoch":1,"serial":1,"muted":true})");
    if (bridge.muted()!=1 || bridge.timer(true)!=250) return 17;
    bridge.request(LR"({"action":"hotkeys","run":2,"epoch":1,"keys":[],"toggle":"","muted":false})");
    if (bridge.muted()!=1 || rejected != failures) return 18;
    bridge.request(LR"({"action":"stop"})");
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    if (bridge.active()) return 11;
    bridge.trayToggle();
    if (bridge.muted()!=-1 || events!=1 || bridge.timer(true) || bridge.timer(false) || bridge.conflicts()) return 19;
    std::cout << "Bridge isolation, bounds, stale updates, channel modes, gate parameters, compressor readings and meters passed.\n";
}
