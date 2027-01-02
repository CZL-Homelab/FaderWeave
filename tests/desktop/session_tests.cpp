// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/session.hpp"
#include <chrono>
#include <iostream>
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

int main() try {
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
