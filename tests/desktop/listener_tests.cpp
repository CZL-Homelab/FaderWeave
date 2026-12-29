// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/audition.hpp"
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
using namespace fw;
using namespace fw::audition;
using namespace std::chrono_literals;
const std::atomic_bool active{false};

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Matrix allOpen() {
    Matrix mix;
    mix.inputs = 5;
    mix.outputs = 4;
    for (unsigned i = 0; i < mix.inputs; ++i)
        for (unsigned j = 0; j < mix.outputs; ++j)
            mix.sends[i][j] = {0.16f+0.025f*i,0.31f-0.02f*j};
    return mix;
}

void routing() {
    // Every subset of a listener's five sends with eight unrelated route
    // patterns elsewhere. The reference and adjustment must preserve pan.
    unsigned seed = 42;
    for (unsigned id = 1; id <= 4; ++id) {
        Submix branch;
        branch.listener = id;
        const unsigned banned = id==3 ? 10 : id==4 ? 12 : 0;
        check(branch.excluded()==banned,"exclusions");
        for (unsigned trial = 0; trial < 256; ++trial) {
            Matrix mix = allOpen();
            auto expected = mix.sends;
            for (unsigned i = 0; i < 5; ++i) {
                for (unsigned j = 0; j < 4; ++j) {
                    seed = seed*1664525u+1013904223u;
                    const bool selected = j+1==id;
                    if (!(selected ? trial & (1u<<i) : seed>>31)) mix.sends[i][j] = {};
                    expected[i][j] = selected && (banned & (1u<<i)) ? Frame{} : mix.sends[i][j];
                }
            }
            check(branch.apply(mix) && !std::memcmp(&mix.sends,&expected,sizeof(expected)),"wrong matrix");
        }
    }
    for (unsigned id : {0u,1u,3u,4u,5u}) {
        auto mix = allOpen();
        const auto before = mix.sends;
        Submix bad;
        bad.listener = id;
        bad.protect = id>0 && id<5;
        check(!bad.apply(mix) && !std::memcmp(&mix.sends,&before,sizeof(before)),"unsafe target");
        check(render(mix,{},active,bad).problem==Problem::invalid,"invalid render");
    }
    auto mix = allOpen();
    auto prior = mix.sends;
    Submix broken;
    broken.listener = 3;
    broken.levels[4].target = std::numeric_limits<double>::quiet_NaN();
    check(!broken.apply(mix) && !std::memcmp(&mix.sends,&prior,sizeof(prior)),"partial mutation");
}

fx::Draft parallel() {
    fx::Draft insert;
    check(insert.append(L"delay",0,0,std::array{43.,37.,100.}) &&
          insert.append(L"reverb",1,0,std::array{65.,58.,100.}) &&
          insert.append(L"mix",0,2,std::array{0.,-9.}),"parallel echo and reverb");
    return insert;
}

// Simulate an untrusted OBS feed with the actual output samples of a second
// mixer. The unprotected control must leak on each path for this to be useful.
void loopback(unsigned id, bool indirect) {
    const auto self = id-2, out = id-1;
    auto feeder = std::make_unique<Mixer>();
    auto control = std::make_unique<Mixer>();
    auto isolated = std::make_unique<Mixer>();
    auto src = allOpen();
    src.sends = {};
    src.sends[self][1] = {0.7f,0.45f};
    check(src.effects.attach(fx::bus,1,parallel()),"A2 insert");
    feeder->apply(src);
    auto plan = allOpen();
    plan.sends = {};
    plan.sends[indirect ? 3 : self][out] = {1.f,1.f};
    check(plan.effects.attach(fx::bus,out,parallel()),"return insert");
    control->apply(plan);
    Submix branch;
    branch.listener = id;
    check(branch.apply(plan),"guest policy");
    isolated->apply(plan);
    std::array<Frame,period> source{}, returned{}, reference{}, output{};
    bool sent = false, leaked = false;
    for (unsigned n = 0; n < 80; ++n) {
        // Include silence following a burst to cover tails.
        source.fill(n<20 ? Frame{0.3f,-0.1f} : Frame{});
        feeder->capture(self,source);
        feeder->render(1,returned);
        for (auto* mixer : {control.get(),isolated.get()}) {
            mixer->capture(self,source);
            mixer->capture(3,returned);
        }
        control->render(out,reference);
        isolated->render(out,output);
        for (unsigned i = 0; i < period; ++i) {
            sent |= returned[i].l!=0;
            leaked |= reference[i].l!=0;
            check(output[i].l==0 && output[i].r==0,"own voice in guest return");
        }
    }
    check(sent && leaked && !control->readMeters().resyncs && !feeder->readMeters().resyncs &&
          !isolated->readMeters().resyncs,"loopback control did not carry self");
}

void compareGuest(unsigned id) {
    Submix branch;
    branch.listener = id;
    const auto self = id-2, other = 3-self, out = id-1;
    auto risk = allOpen();
    risk.modes[out] = id==3 ? BusMode::mono : BusMode::swap;
    risk.sends[self][out] = risk.sends[3][out] = {63.f,61.f};
    check(risk.effects.attach(self,out,parallel()) && risk.effects.attach(3,out,parallel()) &&
          risk.effects.attach(other,out,parallel()) && risk.effects.attach(fx::bus,out,parallel()),"wet graph");
    branch.levels[self] = branch.levels[3] = {-59,12};
    branch.levels[other] = {-6,-12};
    auto clean = risk;
    clean.sends[self][out] = clean.sends[3][out] = {};
    const auto main = risk.sends;
    const auto left = render(risk,{},active,branch);
    const auto right = render(clean,{},active,branch);
    check(left.problem==Problem::none && right.problem==Problem::none &&
          !std::memcmp(&main,&risk.sends,sizeof(main)),"immutable snapshot");
    for (unsigned i = 0; i < 3; ++i) {
        const auto& a = left.results()[i];
        const auto& b = right.results()[i];
        check(a.samples.size()==length && b.samples.size()==length &&
              !std::memcmp(a.samples.data(),b.samples.data(),length*sizeof(Frame)) &&
              a.matched==b.matched && a.original==b.original && a.trim==b.trim &&
              a.peak==b.peak && a.envelope==b.envelope && a.latency==0,"contaminated preview");
    }
    const auto& trial = left.results()[2];
    check(trial.programme && trial.programme->listener==id && trial.programme->excluded==branch.excluded() &&
          trial.original!=left.results()[1].original,"allowed guest must still affect B");
    auto only = allOpen();
    only.sends = {};
    only.sends[self][out] = only.sends[3][out] = {0.8f,0.8f};
    auto silent = render(only,{},active,branch);
    check(silent.problem==Problem::silent && !silent.select(0) && silent.bus().empty(),"closed guest return");
    only.sends[other][out] = {0.4f,0.4f};
    check(render(only,{},active,branch).problem==Problem::none,"lost the opposite guest");
    const std::atomic_bool cancelled{true};
    check(render(risk,{},cancelled,branch).problem==Problem::cancelled,"cancelled preview");
}

void nonGuest() {
    // Hosts may deliberately monitor OBS. A2 keeps the original manual
    // programme sends as well. All other buses are disconnected.
    for (unsigned id : {1u,2u}) {
        auto mix = allOpen();
        mix.sends = {};
        mix.sends[3][id-1] = {0.3f,0.6f};
        Submix branch;
        branch.listener = id;
        const auto comparison = render(mix,{},active,branch);
        check(comparison.problem==Problem::none && comparison.results()[2].programme->excluded==0,
              "missing monitor or programme return");
        branch.listener = 3-id;
        check(render(mix,{},active,branch).problem==Problem::silent,"unselected bus bleed");
    }
}

void benchmark() {
    using Clock = std::chrono::steady_clock;
    const auto source = allOpen();
    std::cout << std::fixed << std::setprecision(8)
              << "listener,round,render_ms,spread_LU,peak_dBTP,PCM_bytes,checksum\n";
    for (unsigned round = 0; round < 5; ++round) {
        for (unsigned n = 0; n < 4; ++n) {
            Submix branch;
            branch.listener = (round+n)%4+1;
            branch.levels[0] = {-4,-10};
            const auto then = Clock::now();
            const auto result = render(source,{},active,branch);
            const auto elapsed = std::chrono::duration<double,std::milli>(Clock::now()-then).count();
            check(result.problem==Problem::none,"bench render");
            double lo=0, hi=-100, peak=-100, sum=0;
            for (const auto& clip : result.results()) {
                lo=std::min(lo,clip.matched);
                hi=std::max(hi,clip.matched);
                peak=std::max(peak,clip.peak);
                for (unsigned i=0; i<length; i+=311) sum+=clip.samples[i].l;
            }
            std::cout << branch.listener << ',' << round+1 << ',' << elapsed << ',' << hi-lo << ','
                      << peak << ',' << result.bus().size_bytes()*3 << ',' << sum << '\n';
            std::this_thread::sleep_for(60ms);
        }
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--bench") benchmark();
        else {
            routing();
            nonGuest();
            for (unsigned id : {3u,4u}) {
                loopback(id,false);
                loopback(id,true);
                compareGuest(id);
            }
            std::cout << "1024 matrices, 153600 silent stereo frames, 864000 identical preview frames\n";
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
