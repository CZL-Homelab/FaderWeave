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
    fw::Session session;
    fw::Matrix matrix;
    matrix.inputs = fw::maxInputs;
    matrix.outputs = fw::maxOutputs;
    matrix.sends[0][0] = {1,1};
    matrix.sends[0][1] = {0,1};
    for (int i = 0; i < 4; ++i) {
        session.start({}, matrix, true);
        until(session, [](auto status) {
            return status.phase == fw::Phase::running && status.updated && status.meters.outputs[1].r > 0
                && status.meters.outputs[1].l == 0 && status.meters.outputs[0].l > 0;
        });
        auto next = matrix;
        ++next.inputs;
        bool rejected = false;
        try { session.apply(next); } catch (const std::logic_error&) { rejected = true; }
        check(rejected, "shape change accepted");
        next = matrix;
        next.sends[0][0] = {};
        session.apply(next);
        until(session, [](auto status) {
            return status.updated && status.meters.outputs[0].r == 0 && status.meters.outputs[1].r > 0;
        });
        session.stop();
        until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    }
    session.start({}, matrix, true);
    session.stop();
    until(session, [](auto status) { return status.phase == fw::Phase::stopped; });
    std::cout << "Native probe start, mute, stop, re-open and cancel passed without devices.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
