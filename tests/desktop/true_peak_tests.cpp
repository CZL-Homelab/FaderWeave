// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/audition.hpp"
#include "audio/programme.hpp"
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <stdexcept>

namespace {
using namespace fw;
using Block = std::vector<Frame>;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

double peak(const Block& frames) {
    auto meter = std::make_unique<ProgrammeMeter>(1);
    meter->consume(frames,0);
    return meter->finishPeak().value();
}

bool identical(const Block& a, const Block& b) {
    return a.size()==b.size() && std::memcmp(a.data(),b.data(),a.size()*sizeof(Frame))==0;
}

bool silent(std::span<const Frame> frames) {
    return std::all_of(frames.begin(),frames.end(),[](Frame f){return !f.l && !f.r;});
}

Block run(Block frames, unsigned size, ProgrammeLimiter& limiter) {
    limiter.enable(true);
    frames.resize(frames.size()+limiter.delay());
    auto remaining = std::span(frames);
    while (!remaining.empty()) {
        const auto part = remaining.first(std::min<std::size_t>(size,remaining.size()));
        limiter.process(part);
        remaining = remaining.subspan(part.size());
    }
    check(silent(std::span(frames).first(limiter.delay())),"lookahead leaked early");
    frames.erase(frames.begin(),frames.begin()+limiter.delay());
    return frames;
}

Block tone() {
    Block signal(rate/2);
    for (unsigned i = 0; i < signal.size(); ++i) {
        const double fade = std::min({1.,double(i)/period,double(signal.size()-i-1)/period});
        const auto v = float(1.1*fade*std::sin((i*0.5+0.25)*std::numbers::pi));
        signal[i] = {v,-v/2};
    }
    return signal;
}

void protection() {
    const auto raw = tone();
    auto before = std::make_unique<ProgrammeMeter>(1);
    before->consume(raw,0);
    const double sample = before->reading().sample.value();
    const double input = before->finishPeak().value();
    check(sample < -2 && input > 0.8,"intersample fixture");
    ProgrammeLimiter limiter;
    Block untouched = raw;
    limiter.process(untouched);
    check(!limiter.delay() && identical(raw,untouched),"disabled must be bit transparent");
    const auto output = run(raw,period,limiter);
    const double actual = peak(output);
    check(actual<=-1 && actual>-1.35 && limiter.minimumGain()<0.8,"intersample peak escaped");
    check(std::abs(input-20*std::log10(limiter.inputPeak()))<0.001,"input estimate");
    for (auto f : output) check(f.l==-2*f.r,"linked stereo");
    std::cout << "12kHz sample " << sample << " dBFS, true " << input << " -> " << actual
              << " dBTP, reduction " << -20*std::log10(limiter.minimumGain()) << " dB\n";
    for (unsigned chunk : {1,37,511,2048}) {
        ProgrammeLimiter fresh;
        check(identical(run(raw,chunk,fresh),output),"block boundary dependence");
    }
    // A pulse at a bucket boundary plus a hot adjacent pair at the end.
    Block pulse(rate/4);
    pulse[31] = {1.1f,-0.4f};
    pulse[pulse.size()-2] = pulse.back() = {0.88f,0.88f};
    ProgrammeLimiter hot;
    const auto safe = run(pulse,29,hot);
    check(std::abs(safe[31].l-0.86099f)<0.0001 && peak(safe)<=-1,"pulse or FIR tail escaped");
    std::cout << "pulse and tail " << peak(pulse) << " -> " << peak(safe) << " dBTP\n";
    // Dense alternating crests exercise changes of detector phase and gain.
    unsigned sequence = 7;
    Block edges(rate);
    for (auto& s : edges) {
        sequence = sequence*1664525u+1013904223u;
        s = {sequence & 0x80000000u ? .89125f : -.89125f, sequence & 0x40000000u ? .88f : -.88f};
    }
    ProgrammeLimiter dense;
    const auto limited = run(edges,239,dense);
    check(peak(limited)<=-1 && !silent(limited),"dense peaks escaped");
    std::cout << "dense " << peak(edges) << " -> " << peak(limited) << " dBTP\n";
}

void resetAndLatency() {
    ProgrammeLimiter limiter;
    limiter.enable(true);
    check(limiter.delay()==240,"5 ms at 48 kHz");
    Block signal(6000);
    signal[0] = {.25f,-.125f};
    signal[200] = {.125f,.125f};
    limiter.process(signal);
    check(silent(std::span(signal).first(240)) && signal[240].l==.25f &&
          signal[440].l==.125f && limiter.minimumGain()==1,"delay and unity");
    auto prime = [&] {
        Block sample(64,{.88f,.88f});
        limiter.process(sample);
        check(limiter.minimumGain()<1,"prime");
    };
    auto clean = [&] {
        Block next(512);
        limiter.process(next);
        check(silent(next) && limiter.inputPeak()==0 && limiter.minimumGain()==1,"stale delay or peak");
    };
    prime();
    Block mute(1,{.5f,.5f});
    limiter.process(mute,false);
    check(silent(mute),"hard mute");
    clean();
    prime();
    limiter.enable(false);
    clean();
    Block dry(5,{.1f,.2f});
    limiter.process(dry);
    check(dry.front().l==.1f && !limiter.delay(),"bypass latency");
    limiter.enable(true);
    clean();
    prime();
    limiter.reset();
    clean();
    prime();
    Block broken(1,{std::numeric_limits<float>::quiet_NaN(),0});
    limiter.process(broken);
    check(silent(broken),"invalid input");
    clean();
    Block release(6000);
    release.front() = {1,1};
    release[5400] = {.125f,.125f};
    limiter.process(release);
    check(release[5640].l==.125f,"release to unity");
    std::cout << "delay 240 frames (5 ms), mute/reset/recovery passed, limiter bytes "
              << sizeof(ProgrammeLimiter) << '\n';
}

void programme() {
    Matrix plan;
    plan.inputs=5;
    plan.outputs=4;
    plan.sends[0][1]={.25f,.125f};
    plan.sends[1][1]={.5f,.5f};
    plan.sends[0][2]={.33f,.66f};
    audition::Submix branch;
    branch.levels[0]={-6,0};
    branch.levels[1]={-6,-60};
    branch.levels[4]={-50,12};
    auto copy=plan;
    check(branch.apply(copy) && std::abs(copy.sends[0][1].l-.498816f)<1e-5 &&
          copy.sends[0][1].l==2*copy.sends[0][1].r && !copy.sends[1][1].l &&
          !copy.sends[4][1].l && copy.sends[0][2].l==.33f && plan.sends[0][1].l==.25f,
          "gain, pan and branch isolation");
    auto invalid=branch;
    invalid.levels[3].target=12.1;
    copy=plan;
    check(!invalid.apply(copy) && copy.sends[0][1].l==.25f,"reject entire malformed branch");
    invalid.levels[3].target=std::numeric_limits<double>::quiet_NaN();
    check(!invalid.apply(copy),"nonfinite fader");
    const std::atomic_bool stop{false};
    auto result=audition::render(plan,{},stop,audition::Submix{});
    check(result.problem==audition::Problem::none && !result.results()[2].latency &&
          identical(result.results()[1].samples,result.results()[2].samples),"follow with bypass");
    const auto bypass=audition::render(plan,{},stop,branch);
    branch.protect=true;
    const auto guarded=audition::render(plan,{},stop,branch);
    check(guarded.problem==audition::Problem::none && bypass.problem==audition::Problem::none &&
          guarded.results()[2].latency==240 &&
          identical(guarded.results()[2].samples,bypass.results()[2].samples),"align protected quiet programme");
    check(guarded.results()[2].programme->reduction==0 &&
          std::abs(guarded.results()[2].original-guarded.results()[1].original)>0.1,"independent before match");
    branch.levels[0].target=-60;
    check(audition::render(plan,{},stop,branch).problem==audition::Problem::silent,"muted programme unavailable");
    branch.levels[0]={-60,12};
    check(audition::render(plan,{},stop,branch).problem==audition::Problem::silent,"closed master remains closed");
    branch.levels[0]={-45,12};
    const auto loud=audition::render(plan,{},stop,branch);
    check(loud.problem==audition::Problem::none,"driven render");
    const auto& peaks=*loud.results()[2].programme;
    check(peaks.reduction>0 && peaks.output<=-1 && peaks.output<peaks.input,"verify before A/B trim");
    std::cout << "programme " << peaks.input << " -> " << peaks.output
              << " dBTP before match, reduction " << peaks.reduction << " dB\n";
}

void benchmark() {
    using Clock=std::chrono::steady_clock;
    const auto input=tone();
    for (unsigned r=0; r<5; ++r) {
        ProgrammeLimiter limiter;
        limiter.enable(true);
        std::array<double,500> times{};
        std::array<Frame,period> block{};
        double sum=0;
        for (unsigned i=0; i<550; ++i) {
            std::copy_n(input.begin()+(i%50)*period,period,block.begin());
            const auto start=Clock::now();
            limiter.process(block);
            const auto elapsed=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
            if (i>=50) times[i-50]=elapsed;
            sum+=block[130].l;
        }
        std::sort(times.begin(),times.end());
        std::cout << "p50/p95/p99/max us " << times[250] << ' ' << times[475] << ' ' << times[495]
                  << ' ' << times.back() << " checksum " << sum << '\n';
    }
    // Same five synthetic inputs and sends as Interview. Raise only the
    // independent programme faders to exercise real peak reduction.
    const std::atomic_bool stop{false};
    Matrix plan;
    plan.inputs=5;
    plan.outputs=4;
    constexpr int faders[] = {-4,-6,-6,-9,-14};
    audition::Submix branch;
    for (unsigned i=0; i<plan.inputs; ++i) {
        const auto level=std::pow(10.f,(faders[i]-6)/20.f);
        if (i!=3) plan.sends[i][1]={level,level};
        branch.levels[i]={double(faders[i]),12};
    }
    for (unsigned pair=0; pair<5; ++pair) {
        for (const bool enabled : {pair%2==1,pair%2==0}) {
            branch.protect=enabled;
            const auto start=Clock::now();
            const auto result=audition::render(plan,{},stop,branch);
            const auto ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            check(result.problem==audition::Problem::none,"benchmark match");
            const auto& stats=result.results()[2].programme.value();
            std::cout << "branch protect=" << enabled << " ms " << ms << " in " << stats.input
                      << " out " << stats.output << " reduction " << stats.reduction << '\n';
        }
    }
}
} // namespace

int main(int argc,char** argv) {
    try {
        std::cout << std::fixed << std::setprecision(6);
        if (argc==2 && std::string_view(argv[1])=="--bench") benchmark();
        else { protection(); resetAndLatency(); programme(); }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
