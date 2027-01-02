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
    // Run epoch boundary, exercised directly (not 2^64 calls):
    // 0 -> 1, ordinary increment, UINT64_MAX exhausts instead of
    // wrapping, and exhaustion never recovers for the object.
    {
        bool exhausted = false;
        check(fw::nextRunEpoch(0, exhausted) == 1 && !exhausted, "first run epoch is not 1");
        check(fw::nextRunEpoch(41, exhausted) == 42 && !exhausted, "run epoch did not increment");
        check(fw::nextRunEpoch(std::numeric_limits<std::uint64_t>::max(), exhausted) == 0 &&
              exhausted,
              "run epoch wrapped at UINT64_MAX");
        check(fw::nextRunEpoch(1, exhausted) == 0 && exhausted, "exhausted run epoch recovered");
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
    // Restart: the receipt restarts at 1 and goes unknown (0 applied)
    // to actual only after the new run applies its first plan, but
    // the native run epoch never repeats: it is monotonic for the
    // life of this Session object, and terminal polls report 0.
    session.start({}, matrix, true);
    std::uint64_t firstEpoch = 0;
    until(session, [&](auto status) {
        if (status.runEpoch == 0) return false;
        firstEpoch = status.runEpoch;
        return status.phase == fw::Phase::running && status.updated &&
               status.planAccepted == 1 && status.planApplied == 1;
    });
    check(firstEpoch != 0, "running run reported no epoch");
    session.stop();
    until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    check(session.poll().runEpoch == 0, "terminal leaked the run epoch");
    session.start({}, matrix, true);
    until(session, [&](auto status) {
        return status.phase == fw::Phase::running && status.updated &&
               status.planAccepted == 1 && status.planApplied == 1 &&
               status.runEpoch != 0 && status.runEpoch != firstEpoch;
    });
    check(session.poll().runEpoch != firstEpoch, "restart reused the run epoch");
    // Read-only snapshot: same phase/epoch/serials as poll, repeatable,
    // and it must not join or clear anything for the next poll.
    {
        const auto snap = session.planReceiptSnapshot();
        check(snap.phase == fw::Phase::running && snap.runEpoch != 0 &&
                  snap.runEpoch != firstEpoch && snap.planAccepted == 1 && snap.planApplied == 1,
              "snapshot disagreed with the live run");
        const auto again = session.planReceiptSnapshot();
        check(again.phase == snap.phase && again.runEpoch == snap.runEpoch &&
                  again.planAccepted == snap.planAccepted && again.planApplied == snap.planApplied,
              "repeated snapshot was not stable");
    }
    session.stop();
    // The terminal state is visible through snapshots alone (no poll
    // join yet); the following normal poll still delivers it.
    {
        const auto deadline = std::chrono::steady_clock::now() + 3s;
        fw::PlanReceiptSnapshot snap;
        do {
            snap = session.planReceiptSnapshot();
            if (snap.phase == fw::Phase::stopped) break;
            std::this_thread::sleep_for(5ms);
        } while (std::chrono::steady_clock::now() < deadline);
        check(snap.phase == fw::Phase::stopped && snap.runEpoch == 0 &&
                  snap.planAccepted == 0 && snap.planApplied == 0,
              "snapshot did not report the terminal state cleanly");
        const auto terminal = session.poll();
        check(terminal.phase == fw::Phase::stopped && terminal.runEpoch == 0,
              "poll after snapshots lost the terminal state");
    }
    // Restart still works after snapshot-only terminal observation.
    session.start({}, matrix, true);
    until(session, [](auto status) {
        return status.phase == fw::Phase::running && status.planAccepted == 1 &&
               status.planApplied == 1 && status.runEpoch != 0;
    });
    session.stop();
    until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    std::cout << "Native probe start, mute, stop, re-open and cancel passed without devices.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
