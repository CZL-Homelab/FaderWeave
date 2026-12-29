// SPDX-License-Identifier: AGPL-3.0-only
// Optional 5x4 interview rehearsal. No streams, host, IPC or disk in the timed loop.
#include "audio/mixer.hpp"
#include "audio/programme.hpp"
#include <bit>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>

using namespace fw;

namespace {
constexpr unsigned warmup = 50, blocks = 500;
using Clock = std::chrono::steady_clock;

unsigned measure(unsigned round, bool on) {
    Matrix mix;
    mix.inputs = 5;
    mix.outputs = 4;
    constexpr int gains[] = {-4,-6,-6,-9,-14};
    for (unsigned i = 0; i < mix.inputs; ++i) {
        const float level = std::pow(10.f,(gains[i] - 6) / 20.f);
        for (unsigned j = 0; j < mix.outputs; ++j)
            if ((!j || i != 3) && !(j == 2 && i == 1) && !(j == 3 && i == 2))
                mix.sends[i][j] = {level,level};
    }
    auto mixer = std::make_unique<Mixer>();
    mixer->apply(mix);
    Probe source;
    auto meter = on ? std::make_unique<ProgrammeMeter>(1) : nullptr;
    std::array<Frame, period> tap{};
    std::array<double, blocks> times{};
    unsigned hash = 0, missed = 0;
    for (unsigned n = 0; n < warmup + blocks; ++n) {
        const auto start = Clock::now();
        source.tick(*mixer,5,4,1,tap,meter.get());
        const double us = std::chrono::duration<double,std::micro>(Clock::now()-start).count();
        if (n >= warmup) {
            times[n-warmup] = us;
            if (us >= 10000) ++missed;
        }
        for (auto sample : tap)
            for (float side : {sample.l,sample.r}) hash = 31u * hash + std::bit_cast<unsigned>(side);
    }
    if (!hash || mixer->readMeters().resyncs || (on && !meter->reading().integrated))
        throw std::runtime_error("Probe integrity");
    std::sort(times.begin(),times.end());
    std::cout << round << ',' << (on ? "on" : "off") << ',' << times[blocks/2] << ','
              << times[blocks*95/100] << ',' << times[blocks*99/100] << ',' << times.back()
              << ',' << missed << ',' << hash << '\n';
    return hash;
}
} // namespace

int main() {
    std::cout << "pair,meter,p50_us,p95_us,p99_us,max_us,over_10ms,checksum\n" << std::fixed << std::setprecision(2);
    for (unsigned i = 1; i <= 5; ++i) {
        const auto expected = measure(i,i%2 == 0);
        if (measure(i,i%2 != 0) != expected) return 1;
    }
}
