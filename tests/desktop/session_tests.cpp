// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/session.hpp"
#include <chrono>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {
using namespace std::chrono_literals;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

template<typename Predicate>
void until(fw::Session& session, Predicate success) {
    auto deadline = std::chrono::steady_clock::now() + 3s;
    do {
        auto report = session.poll();
        if (success(report)) return;
        if (report.phase == fw::Phase::failed) throw std::runtime_error("Probe failed");
        std::this_thread::sleep_for(5ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Probe timeout");
}
}

// Fails on enter(), before any stream, with quit untouched.
class FaultingBackend final : public fw::Backend {
public:
    void enter() override { throw fw::Failure{fw::Fault::none, 42}; }
    unsigned open(fw::Backend::Side, unsigned, const fw::Device&) override { return 0; }
    void start(fw::Backend::Side, unsigned) override {}
    void ready() override {}
    void wait(unsigned) override {}
    void read(unsigned, fw::Feed&) override {}
    void write(unsigned, fw::Feed&) override {}
    void close() noexcept override {}
    void cancel() noexcept override {}
};
std::unique_ptr<fw::Backend> createFaulting() { return std::make_unique<FaultingBackend>(); }
// First start gets no backend at all; the retry reaches a faulting one.
int flakyCalls = 0;
std::unique_ptr<fw::Backend> createFlaky() {
    if (++flakyCalls == 1) return nullptr;
    return std::make_unique<FaultingBackend>();
}

int main() try {
    // Receipt serial boundary, exercised directly (not 2^64 calls):
    // 0 -> 1, ordinary increment, UINT64_MAX exhausts instead of wrapping.
    {
        bool exhausted = false;
        check(fw::nextPlanSerial(0, exhausted) == 1 && !exhausted, "first receipt serial is not 1");
        check(fw::nextPlanSerial(41, exhausted) == 42 && !exhausted, "receipt serial did not increment");
        check(fw::nextPlanSerial(std::numeric_limits<std::uint64_t>::max(), exhausted) == 0 && exhausted,
              "receipt serial wrapped at UINT64_MAX");
        check(fw::nextPlanSerial(1, exhausted) == 0 && exhausted, "exhausted receipt serial recovered");
    }
    fw::WorkerLoad load;
    check(load.percent()<0, "empty load");
    load.add(1, 1ms, 10ms);
    load.add(1, 5ms, 20ms);
    check(load.percent()==20, "duration weighted load");
    load.add(3, 2ms, 4ms);
    check(load.percent()==50, "old observation retained");
    fw::Session session;
    fw::Matrix matrix;
    matrix.inputs = fw::maxInputs;
    matrix.outputs = fw::maxOutputs;
    matrix.sends[0][0] = {1,1};
    matrix.sends[0][1] = {0,1};
    for (int i = 0; i < 4; ++i) {
        session.start({}, matrix, true);
        until(session, [](auto status) {
            return status.phase == fw::Phase::running && status.updated && status.meters.load.percent()<0 && status.meters.outputs[1].r > 0
                && status.meters.outputs[1].l == 0 && status.meters.outputs[0].l > 0;
        });
        if (i==0) {
            auto sync=matrix;
            sync.alignment[0].frames=fw::maxSyncFrames;
            session.apply(sync);
            until(session, [](auto s){ return s.updated && s.meters.outputs[0].l==0 && s.meters.outputs[1].r>0; });
            until(session, [](auto s){ return s.updated && s.meters.outputs[0].l>0; });
            session.apply(matrix);
            until(session, [](auto s){ return s.updated && s.meters.outputs[0].l>0; });
        }
        auto next = matrix;
        ++next.inputs;
        bool rejected = false;
        try { session.apply(next); } catch (const std::logic_error&) { rejected = true; }
        check(rejected, "shape change accepted");
        session.measureLoad(true);
        until(session, [](const auto& status) {
            return status.updated && status.meters.load.percent() >= 0 && status.meters.load.percent() <= 100;
        });
        session.measureLoad(false);
        until(session, [](const auto& status) { return status.updated && status.meters.load.percent() < 0; });
        next = matrix;
        next.sends[0][0] = {};
        session.apply(next);
        until(session, [](auto status) {
            return status.updated && status.meters.outputs[0].r == 0 && status.meters.outputs[1].r > 0;
        });
        session.stop();
        until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    }
    // Plan receipt: accepted is issued on submit, applied only after the
    // worker finishes Mixer::apply. Serials are per-run, starting at 1.
    session.start({}, matrix, true);
    {
        auto first = session.poll();
        check(first.planAccepted == 1, "initial receipt serial is not 1");
        check(first.planApplied <= first.planAccepted, "applied ran ahead of accepted");
    }
    until(session, [](auto status) {
        return status.phase == fw::Phase::running && status.updated &&
               status.planAccepted == 1 && status.planApplied == 1;
    });
    // Two quick submissions, no poll between: only the last must be
    // applied, and intermediate serials may be coalesced away.
    auto muted = matrix;
    muted.sends[0][0] = {};
    const auto firstSerial = session.apply(muted);
    const auto lastSerial = session.apply(matrix);
    check(firstSerial == 2 && lastSerial == 3, "receipt serials are not monotonic within the run");
    until(session, [&](auto status) {
        return status.planAccepted == lastSerial && status.planApplied == lastSerial &&
               status.updated && status.meters.outputs[0].r > 0;
    });
    // A rejected shape must not advance the accepted serial.
    auto bad = matrix;
    ++bad.inputs;
    bool rejected = false;
    try { session.apply(bad); } catch (const std::logic_error&) { rejected = true; }
    check(rejected, "shape change accepted in receipt probe");
    check(session.poll().planAccepted == lastSerial, "rejected shape advanced the receipt");
    session.stop();
    // Closing (quit set synchronously by stop) issues no serial either;
    // only the Matrix path lands, and it must not advance the receipt.
    check(session.apply(matrix) == 0, "apply during closing issued a receipt");
    until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    {
        auto terminal = session.poll();
        check(terminal.planAccepted == 0 && terminal.planApplied == 0, "terminal leaked the old receipt");
    }
    // Late apply after a stopped terminal: the original Matrix path does
    // not throw, but no receipt may be issued or pollute the terminal.
    {
        auto late = matrix;
        late.sends[0][0] = {};
        check(session.apply(late) == 0, "late apply after stop issued a receipt");
        auto afterLate = session.poll();
        check(afterLate.phase == fw::Phase::stopped && afterLate.planAccepted == 0 && afterLate.planApplied == 0,
              "late apply polluted the terminal receipt");
    }
    // Fault terminal with quit still false: a late apply must likewise
    // return 0 and leave both receipts unknown, then a fresh probe start
    // recovers the receipt at 1 (covered by the restart below).
    {
        fw::Session faulted(createFaulting);
        faulted.start({}, matrix, false);
        fw::Status terminal;
        const auto deadline = std::chrono::steady_clock::now() + 3s;
        do {
            terminal = faulted.poll();
            if (terminal.phase == fw::Phase::failed) break;
            std::this_thread::sleep_for(5ms);
        } while (std::chrono::steady_clock::now() < deadline);
        check(terminal.phase == fw::Phase::failed && terminal.planAccepted == 0 && terminal.planApplied == 0,
              "fault terminal leaked a receipt");
        check(faulted.apply(matrix) == 0, "late apply after fault issued a receipt");
        auto afterLate = faulted.poll();
        check(afterLate.phase == fw::Phase::failed && afterLate.planAccepted == 0 && afterLate.planApplied == 0,
              "late apply polluted the fault receipt");
    }
    // Unsupported plans and channel counts are rejected before the
    // pending plan or receipt move: a delay past maxSyncFrames throws
    // from prepareStorage, before the session mutex, so the live plan
    // keeps sounding and the last applied serial stays confirmed.
    session.start({}, matrix, true);
    until(session, [](auto status) {
        return status.phase == fw::Phase::running && status.updated &&
               status.planAccepted == 1 && status.planApplied == 1 &&
               status.meters.outputs[0].l > 0;
    });
    {
        auto badDelay = matrix;
        badDelay.alignment[0].frames = fw::maxSyncFrames + 1;
        bool rejected = false;
        try { session.apply(badDelay); } catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "unsupported delay accepted");
        auto status = session.poll();
        check(status.planAccepted == 1 && status.planApplied == 1,
              "unsupported delay moved the receipt");
        check(session.effectivePlan().alignment[0].frames == 0 &&
              session.effectivePlan().sends[0][0].l == 1, "unsupported delay replaced the plan");
        until(session, [](auto s) {
            return s.updated && s.planApplied == 1 && s.meters.outputs[0].l > 0;
        });
        auto badCount = matrix;
        badCount.inputs = fw::maxInputs + 1;
        rejected = false;
        try { session.apply(badCount); } catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "channel count above max accepted");
        check(session.poll().planAccepted == 1, "channel-count rejection moved the receipt");
        auto muted = matrix;
        muted.sends[0][0] = {};
        check(session.apply(muted) == 2, "valid apply after rejections did not issue serial 2");
        until(session, [](auto s) { return s.planApplied == 2; });
    }
    session.stop();
    until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    // The same unsupported delay at start leaves no run and no receipt,
    // and a valid start recovers with the receipt at 1.
    {
        auto badDelay = matrix;
        badDelay.alignment[0].frames = fw::maxSyncFrames + 1;
        bool rejected = false;
        try { session.start({}, badDelay, true); } catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "unsupported delay accepted at start");
        auto status = session.poll();
        check(status.planAccepted == 0 && status.planApplied == 0,
              "failed start leaked a receipt");
    }
    session.start({}, matrix, true);
    until(session, [](auto status) {
        return status.phase == fw::Phase::running && status.planAccepted == 1 && status.planApplied == 1;
    });
    session.stop();
    until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    // A factory that returns no backend fails start before any run state
    // is published; the retry then reaches the fault terminal, and the
    // receipts stay unknown throughout.
    {
        fw::Session flaky(createFlaky);
        bool rejected = false;
        try { flaky.start({}, matrix, false); } catch (const std::runtime_error&) { rejected = true; }
        check(rejected, "null backend accepted at start");
        auto status = flaky.poll();
        check(status.planAccepted == 0 && status.planApplied == 0, "null-backend start leaked a receipt");
        flaky.start({}, matrix, false);
        until(flaky, [](auto status) { return status.phase == fw::Phase::failed; });
        check(flaky.poll().planAccepted == 0, "fault terminal after factory retry leaked a receipt");
    }
    // stop() then an immediate start, without any poll in between: the
    // previous worker has already reached its terminal phase, so the
    // new start joins it instead of refusing on a joinable thread.
    session.start({}, matrix, true);
    until(session, [](auto status) {
        return status.phase == fw::Phase::running && status.planApplied == 1;
    });
    session.stop();
    session.start({}, matrix, true);
    until(session, [](auto status) {
        return status.phase == fw::Phase::running && status.planAccepted == 1 && status.planApplied == 1;
    });
    session.stop();
    until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    // Restart: the receipt restarts at 1 and goes unknown (0 applied)
    // to actual only after the new run applies its first plan.
    session.start({}, matrix, true);
    until(session, [](auto status) {
        return status.phase == fw::Phase::running && status.updated &&
               status.planAccepted == 1 && status.planApplied == 1;
    });
    session.stop();
    until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    session.start({}, matrix, true);
    session.stop();
    until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    std::cout << "Native probe start, mute, stop, re-open and cancel passed without devices.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
