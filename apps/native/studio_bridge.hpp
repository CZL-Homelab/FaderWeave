// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/session.hpp"
#include "audio/take_owner_observation.hpp"
#include "audio/audition.hpp"
#include "json.hpp"
#include <atomic>
#include <functional>
#include <limits>
#include <optional>
#include <future>

namespace fw {

enum class Playback { unknown, muted, unmuted, denied, unsupported, inactive };

struct RecordChoice {
    std::unique_ptr<RecordSink> sink;
    RecordError error = RecordError::none; // No sink and no error means user cancellation.
};

// Validates renderer requests and owns one audio session. All rules that must
// match between platforms live here. A host derives from this class to supply
// its dialogs and shortcuts. All calls belong to the owner's UI thread.
class StudioBridge {
public:
    using Sender = std::function<void(const wchar_t*)>;
    struct Platform {
        BackendFactory backend = nullptr;
        Catalog (*scan)() = nullptr; // Runs on a separate thread.
        Playback (*playback)(const std::wstring&) = nullptr;
    };
    StudioBridge(Sender reply, Platform services, bool isolated = false)
        : test(isolated), publish(std::move(reply)), platform(services), audio(services.backend),
          ownerId_(nextOwnerId()) {}
    virtual ~StudioBridge();
    StudioBridge(const StudioBridge&) = delete;
    StudioBridge& operator=(const StudioBridge&) = delete;

    void request(std::wstring_view json) noexcept;
    void poll(bool background = false);
    void stop();
    void trayToggle();
    void loseHold();
    bool recording() const noexcept { return takeRun && take.phase != RecordPhase::selecting; }
    unsigned recordingSlot() const noexcept { return takeSlot; }
    unsigned recordedFrames() const noexcept { return take.frames; }
    RecordError lastRecordError() const noexcept { return take.reason; }
    void stopRecording() noexcept;
    unsigned timer(bool background) const noexcept;
    bool active() const noexcept { return runId != 0; }
    bool running() const noexcept { return active() && last == Phase::running && !stopping; }
    bool failed() const noexcept { return last == Phase::failed; }
    bool probing() const noexcept { return running() && probe; }
    bool chinese() const noexcept { return zh; }
    unsigned registered() const noexcept { return keyCount(); }
    unsigned conflicts() const noexcept { return requested - keyCount(); }
    int muted() const noexcept { return running() && slot && !waiting ? int(isMuted) : -1; }

protected:
    const bool test; // Never opens devices, dialogs, connections or system shortcuts.
    Sender publish;
    void trigger(std::wstring_view label, bool tray);

    // Whether a visible window can review a new recording file.
    virtual bool canReview() const noexcept { return false; }
    // Only a foreground Studio window may offer and confirm a live replacement.
    virtual bool canSwap() const noexcept { return false; }
    // May run a modal event loop. The bridge checks every gate again afterwards.
    virtual RecordChoice reviewRecording(unsigned, bool, bool) noexcept { return {nullptr, RecordError::unavailable}; }
    // Host-owned foreground consent prompt, on the owner's UI
    // thread. The default denies: a host without a real modal
    // returns cancelled, so no production host can grant consent
    // through this seam until it implements one. The bridge
    // opens a mock review first and re-issues a live observation
    // afterwards, so an approved outcome is only a report, never
    // a grant. Hosts must return windowLost when the prompt
    // closes without a decision because its window lost
    // foreground, cancelled on any dismissal, and must never
    // read the request as permission to trust a bool.
    virtual OwnerConsentOutcome reviewConsent(const OwnerConsentRequest&) noexcept {
        return OwnerConsentOutcome::cancelled;
    }

    virtual std::wstring reviewMedia(unsigned, bool, std::wstring_view) noexcept { return {}; }

    // System-wide shortcuts. Labels that cannot be registered are omitted from activeKeys().
    // A host that must wait for the system reports pending keys after bindKeys(). It then
    // calls publishKeys() once the answer is known and again whenever it changes.
    virtual void bindKeys(const std::vector<std::wstring>&) {}
    virtual void releaseKeys() noexcept {}
    virtual std::vector<std::wstring> activeKeys() const { return {}; }
    virtual unsigned keyCount() const noexcept { return 0; }
    virtual bool keysPending() const noexcept { return false; }
    void publishKeys();
    virtual bool bindHold(const std::vector<std::wstring>&) { return false; }
    virtual void releaseHold() noexcept {}
    virtual bool stillPressed(std::wstring_view) const noexcept { return true; }
    void holdKey(std::wstring_view key, bool down);

    // Optional read-only observer of another local mixer.
    virtual void observe(unsigned id, unsigned port, const std::wstring& code);
    virtual void endObserve() noexcept {}
    virtual void pollObserver() {}

private:
    friend struct Simulation; // Isolated tests wire mock registrations to a probe.
    const Platform platform;
    void resetKeys() noexcept;
    // Applies the current plan. Only a renderer mix that is applied
    // verbatim (no safe override, no pending transfer, no unavailable
    // port) may record its Session serial; every other apply, including
    // hold and hotkey gates, invalidates any recorded receipt. The
    // serial is never published: confirmation is made only by poll(),
    // from the Session's accepted and applied receipts.
    void updateAudio(bool rendererMix = false, unsigned revision = 0);
    struct PlanReceipt {
        bool present = false, confirmed = false;
        unsigned run = 0, revision = 0, binding = 0;
        std::uint64_t serial = 0;
    } planReceipt;
    void invalidatePlanReceipt() noexcept { planReceipt = {}; }
    void updatePlanReceipt(const Status&);
    void planReceiptRequest(const json::Value&);
    // Read-only owner observation for experimental take freshness.
    // Diagnostic only: built only from private bridge state, never
    // exposed over the request surface and never mutated by
    // diagnostics, and never accepted as approval by any gate.
    OwnerObservation ownerObservation() const noexcept;
    // Issue an opaque owner observation token for experimental
    // take freshness. Built only from private bridge state plus
    // one fresh Session plan-receipt snapshot; returns nullopt
    // unless every owner condition holds at that instant. Only
    // this class can construct a token, and no request, JS value
    // or diagnostic reply can produce one. Host thread only.
    std::optional<OwnerIssuedObservation> issueOwnerObservation() noexcept;
    // Mock-only foreground review consent. beginMockConsent()
    // records the owner state once (eligibility only:
    // foreground/reviewable plus receipt, hold, transfer and
    // unavailable checks) for the requested run/revision/
    // binding; it is not consent and grants nothing.
    // decideMockConsent() accepts the handle by move and returns
    // a fresh OwnerIssuedObservation only when the decision is
    // an explicit approval and a second, live issuance matches
    // the recorded owner, Session, identity, epoch and serial
    // exactly. Rejection, cancellation, a moved-from handle, or
    // any change in between returns nullopt. Exactly one review
    // is live at a time: a successful begin supersedes every
    // earlier handle, whose decide then fails closed without
    // disturbing the current review; a failed begin changes
    // nothing. No renderer
    // request can begin or decide one: no host UI is wired to
    // this contract, so it adds no request or record
    // permission. Host thread only.
    std::optional<MockConsent> beginMockConsent(unsigned run, unsigned revision,
                                                unsigned binding) noexcept;
    std::optional<OwnerIssuedObservation> decideMockConsent(MockConsent consent,
                                                            MockConsentDecision decision) noexcept;
    // Host-consent path over the mock pair: begin a review, run
    // the host's reviewConsent() prompt while a pending flag is
    // set (a re-entrant request fails closed), then decide
    // through decideMockConsent(). Only an approved outcome
    // with a second live issuance matching the begin record
    // yields a token; rejection, cancellation, window loss or
    // any owner-state change in between returns nullopt and
    // consumes the review either way. Private and reachable
    // only through the Simulation test seam: no production
    // host overrides reviewConsent() yet, so this path is
    // still test-only and the default prompt denies. Host
    // thread only.
    std::optional<OwnerIssuedObservation> requestOwnerConsent(unsigned run, unsigned revision,
                                                              unsigned binding) noexcept;
    bool consentPending() const noexcept { return consentPending_; }
    bool consentPending_ = false;
    std::uint64_t nextConsentNonce_ = 1;
    // Nonce of the one live MockConsent, if any. Only a
    // successful begin sets it (superseding earlier handles);
    // deciding the live handle clears it. A superseded or
    // already-decided handle no longer matches it.
    std::uint64_t activeConsentNonce_ = 0;
    std::uint64_t ownerId() const noexcept { return ownerId_; }
    static std::uint64_t nextOwnerId() noexcept {
        static std::atomic<std::uint64_t> counter{1};
        std::uint64_t current = counter.load(std::memory_order_relaxed);
        while (current != std::numeric_limits<std::uint64_t>::max()) {
            if (counter.compare_exchange_weak(current, current + 1, std::memory_order_relaxed))
                return current;
        }
        return 0; // Exhausted: issuance fails closed.
    }
    void publishRecording(RecordStatus state);
    void pollRecording();
    void mediaRequest(const json::Value&);
    void pollMedia(bool background);
    unsigned mediaSlot = 0, mediaReview = 0;
    std::wstring mediaUrl;
    MediaStatus sentMedia{};
    // One cancellable offline job per desktop. It never owns a Session or Backend.
    void compare(const json::Value& request);
    void discardComparison(bool notify);
    void pollComparison(bool background);
    void publishComparison(const wchar_t* state);
    unsigned comparisonId = 0;
    bool knownInterviewRoutes = false;
    std::shared_ptr<std::atomic_bool> cancelComparison;
    std::future<void> comparing;
    std::shared_ptr<audition::Comparison> comparison;
    using Clock = std::chrono::steady_clock;
    struct Hold {
        unsigned slot = 0;
        bool global = false, conflict = false, speaking = false, coughing = false, latched = false;
        std::wstring talk, cough;
        Clock::time_point until{};
        bool closed() const noexcept {
            return slot && (conflict || latched || coughing || (!talk.empty() && !speaking));
        }
    } hold;
    unsigned holdEpoch = 0, assignedInputs = 0;
    void holdRequest(const json::Value&);
    void resetHold() noexcept;
    void publishHold();
    void pollHold();
    Matrix current{};
    unsigned epoch = 0, serial = 0, waiting = 0, requested = 0, slot = 0;
    Clock::time_point deadline{};
    std::wstring toggle;
    bool stopping = false, probe = false, zh = true, isMuted = false, held = false;
    Session audio;
    const std::uint64_t ownerId_; // 0 only when the sequence is exhausted.
    std::uint64_t nextObservationNonce_ = 1;
    RecordStatus take{};
    unsigned takeSlot = 0, takeRun = 0, assignedOutputs = 0;
    bool cancelReview = false, inReview = false;
    std::future<Catalog> scanning;
    Catalog devices;
    void inspect(const json::Value&,std::wstring_view action);
    bool blockedDiagnostic(bool output, unsigned index) const noexcept;
    bool browsing = false;
    unsigned binding = 0, replacementBuffer = 0;
    Patch bindings;
    Catalog candidates;
    unsigned browseRun = 0, swapSerial = 0, scanId = 0, unavailable = 0;
    struct Replacement {
        unsigned scan = 0, ticket = 0, revision = 0, index = 0;
        bool output = false;
        Device candidate;
        Clock::time_point expires;
    } review, transfer;
    void swapRequest(const json::Value&, std::wstring_view action);
    void pollSwap(const Status&);
    void swapReply(bool reviewing, unsigned scan, unsigned ticket, const wchar_t* reason);
    unsigned nextId() noexcept {
        swapSerial = swapSerial==2147483647u ? 1 : swapSerial+1;
        return swapSerial;
    }
    bool readingInput = false;
    std::array<std::wstring, maxInputs> captureIds;
    std::array<std::wstring, maxOutputs> playbackIds;
    std::future<Playback> reading;
    unsigned appMask = 0;
    unsigned readRun = 0, readSlot = 0, readTicket = 0;
    unsigned runId = 0, lastRun = 0, version = 0, observing = 0;
    unsigned inputs = 0, outputs = 0;
    bool rehearsal = false;
    unsigned meterEpoch = 0;
    std::uint64_t meterTick = 0;
    bool meterFailed = false;
    Phase last = Phase::idle;
};
} // namespace fw
