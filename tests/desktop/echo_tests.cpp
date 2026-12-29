// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/audition.hpp"
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
using namespace fw;
using namespace fw::audition;
constexpr unsigned output=1, ms=rate/1000;
constexpr double tolerance=1e-6;
using Block=std::array<Frame,period>;

void check(bool ok,const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

Matrix interview() {
    Matrix plan;
    plan.inputs=5;
    plan.outputs=4;
    for (unsigned i=0;i<5;++i) plan.sends[i][output]={0.5f,0.5f};
    return plan;
}

struct Response {
    std::vector<Frame> samples;
    float peak=0;
};

// Unit impulse, -6.02 dB linear send and no limiter activity. Offset the
// pulse within the period so both the delay and FIFO have to wrap.
Response impulse(Frame pulse, const std::optional<Echo>& settings, bool reverb=false,
                 double target=0, unsigned source=0) {
    constexpr unsigned start=4, offset=173, origin=start*period+offset+Timeline::target;
    const auto a=interview();
    auto b=a;
    Submix branch;
    branch.levels[source].target=target;
    check(branch.apply(b),"B fader");
    Ambience room, echo;
    if (reverb) check(room.prepare(a,b,2,Room{{-12,-60,-60},20,50,true}),"room send");
    if (settings) check(echo.prepareEcho(a,b,2,*settings),"echo send");
    auto mixer=std::make_unique<Mixer>();
    mixer->apply(b);
    Response result;
    result.samples.reserve(length+period);
    for (unsigned n=0;n*period<origin+length;++n) {
        Block block{};
        for (unsigned i=0;i<5;++i) {
            block[offset]=i==source && n==start ? pulse : Frame{};
            mixer->capture(i,block);
        }
        if (settings || reverb)
            check(mixer->renderPreview(output,block,nullptr,reverb ? &room : nullptr,settings ? &echo : nullptr),
                  "wet preview");
        else mixer->render(output,block);
        for (unsigned k=0;k<period;++k) {
            if (n*period+k>=origin) result.samples.push_back(block[k]);
            else check(!block[k].l && !block[k].r,"signal before impulse");
        }
    }
    result.peak=echo.reading().peak;
    const auto meters=mixer->readMeters();
    check(!meters.resyncs && !meters.limited[output] && !echo.reading().truncated,"invalid impulse run");
    return result;
}

double level(double db) { return std::pow(10.,db/20.); }

void taps(bool right,const Echo& settings) {
    const auto result=impulse(right ? Frame{0,1} : Frame{1,0},settings);
    const auto& samples=result.samples;
    const auto same=settings.sameMs*ms, cross=settings.crossMs*ms;
    const auto first=level(-9)*0.5, second=level(-15)*0.5;
    double error=0;
    for (unsigned n=0;n<length;++n) {
        const auto [l,r]=samples[n];
        const double own=n==0 ? 0.5 : n%same ? 0 : first*std::pow(settings.sameFeedback/100.,n/same-1);
        const double other=n==0 || n%cross ? 0 : second*std::pow(settings.crossFeedback/100.,n/cross-1);
        check(std::isfinite(l) && std::isfinite(r),"unstable tap");
        error=std::max({error,std::abs((right ? r : l)-own),std::abs((right ? l : r)-other)});
    }
    check(error<tolerance && std::abs(result.peak-first)<tolerance,"dry copy, wrong tap, feedback or channel");
    if (!right) std::cout << "Same/cross frames " << same << '/' << cross << ", first peaks "
        << samples[same].l << '/' << samples[cross].r << ", repeat peaks " << samples[2*same].l
        << '/' << samples[2*cross].r << ", max error " << error << '\n';
}

void parallel() {
    Echo settings{{0,-60,-60},120,210,30,15,false};
    const Frame stereo{1,-0.6f};
    const auto dry=impulse(stereo,{},false,-12);
    const auto room=impulse(stereo,{},true,-12);
    const auto post=impulse(stereo,settings,false,-12);
    const auto both=impulse(stereo,settings,true,-12);
    settings.pre=true;
    const auto pre=impulse(stereo,settings,false,-12);
    double error=0;
    for (unsigned n=0;n<length;++n) {
        const auto d=dry.samples[n], r=room.samples[n], e=post.samples[n], b=both.samples[n];
        const auto checkSide=[&](double direct,double reverb,double echo,double combined) {
            error=std::max(error,std::abs(combined-(reverb+echo-direct)));
            if (!n) check(reverb==direct && echo==direct && combined==direct,"duplicate dry");
        };
        checkSide(d.l,r.l,e.l,b.l);
        checkSide(d.r,r.r,e.r,b.r);
    }
    check(error<tolerance && both.peak==post.peak && std::abs(20*std::log10(post.peak/pre.peak)+12)<0.0001,
          "parallel returns or pre/post");
    check(room.samples[2383].l!=0 && both.samples[2383].l==room.samples[2383].l && post.samples[2383].l==0,
          "room path absent");
    std::cout << "Combined sum max error " << error << ", pre/post peaks " << pre.peak << '/' << post.peak << '\n';
    for (unsigned source : {1u,3u,4u}) check(impulse(stereo,settings,false,0,source).peak==0,
                                              "disabled voice, OBS or player in echo");
}

void insertParity() {
    // The original preview used two delay nodes, one swap and one mixer.
    // Compare both feedback lines over multiple wraps of the packed slot.
    fx::Draft prior, packed;
    fx::Plan inserts;
    check(prior.append(L"delay",0,0,std::array{120.,30.,100.}) &&
          prior.append(L"delay",0,0,std::array{210.,15.,100.}) &&
          prior.append(L"swap",2,0,{}) && prior.append(L"mix",1,3,std::array{-9.,-15.}) &&
          packed.append(L"dualEcho",0,0,std::array{120.,210.,30.,15.,100.}) &&
          inserts.attach(0,0,prior) && inserts.attach(1,0,packed),"echo reference");
    auto engine=std::make_unique<fx::Engine>();
    Block a,b;
    for (unsigned n=0;n<225;++n) {
        for (unsigned k=0;k<period;++k)
            a[k]={float((n*173+k)%19)/32,-float((n+k*11)%37)/64};
        b=a;
        engine->process(inserts.rack(0,0),a);
        engine->process(inserts.rack(1,0),b);
        for (unsigned k=0;k<period;++k)
            check(std::abs(a[k].l-b[k].l)<tolerance && std::abs(a[k].r-b[k].r)<tolerance,
                  "packed echo differs from parallel reference");
    }
}

void safety() {
    const std::atomic_bool running{false};
    auto a=interview();
    Submix branch;
    branch.room.emplace();
    branch.echo.emplace();
    auto refuse=[&]{
        auto cmp=render(a,{},running,branch);
        check(cmp.problem==Problem::noEchoPath && cmp.bus().empty() && !cmp.select(2),"echo silently bypassed");
    };
    auto& echo=*branch.echo;
    echo.sends.fill(-60);
    refuse();
    echo.sends={0,-60,-60};
    branch.levels[0].target=-60;
    refuse();
    branch.levels[0]={};
    fx::Draft delay;
    check(delay.append(L"delay",0,0,std::array{20.,10.,30.}) && a.effects.attach(0,output,delay),"voice insert");
    echo.pre=true;
    refuse();
    echo.pre=false;
    check(render(a,{},running,branch).problem==Problem::none,"safe post-insert");
    // Six existing histories leave enough space for either return alone.
    for (unsigned i=0;i<5;++i) check(a.effects.attach(i,0,delay),"history budget");
    refuse();
    branch.room.reset();
    check(render(a,{},running,branch).problem==Problem::none,"failed recovery");
    check(a.effects.attach(1,output,delay),"seventh slot");
    check(render(a,{},running,branch).problem==Problem::none,"two taps need only one slot");
    check(a.effects.attach(2,output,delay),"eighth slot");
    refuse();

    auto clean=interview();
    auto trial=clean;
    Ambience state;
    check(state.prepareEcho(clean,trial,2,Echo{}),"echo");
    auto mixer=std::make_unique<Mixer>();
    mixer->apply(trial);
    Block block{};
    check(!mixer->renderPreview(output,block,nullptr,&state,&state) &&
          !mixer->renderPreview(0,block,nullptr,nullptr,&state),"wrong listener or duplicate state");
}

void worstFeedback() {
    // Coherent stereo DC drives both loops at their joint upper bound.
    // Keep enough headroom for the direct signal in the final sum.
    const auto bound=(level(-9)+level(-15))/(1-0.45);
    check(bound<0.969,"gain budget");
    const auto a=interview();
    auto b=a;
    Ambience echo;
    check(echo.prepareEcho(a,b,2,Echo{{0,-60,-60},20,20,45,45}),"maximum feedback");
    auto mixer=std::make_unique<Mixer>();
    mixer->apply(b);
    double peak=0;
    for (unsigned n=0;n<100;++n) {
        Block input{}, block{};
        if (n<50) input.fill({0.5f,0.5f});
        mixer->capture(0,input);
        for (unsigned i=1;i<5;++i) mixer->capture(i,block);
        check(mixer->renderPreview(output,block,nullptr,nullptr,&echo),"DC render");
        for (const auto s : block) {
            check(s.l==s.r && s.l>=0 && s.l<0.5f,"unstable feedback");
            if (n==99) check(s.l<1e-7f,"feedback did not decay");
        }
        peak=echo.reading().peak/0.25;
        check(peak<=bound+tolerance,"loop sum bound");
    }
    check(std::abs(peak-bound)<tolerance && !mixer->readMeters().limited[output],"feedback maximum");
    std::cout << "Echo-only absolute gain bound " << bound << ", measured " << peak << '\n';
}
} // namespace

int main() {
    try {
        std::cout << std::fixed << std::setprecision(9);
        for (bool right : {false,true})
            for (const auto& echo : {Echo{{0,-60,-60},120,210,30,15},Echo{{0,-60,-60},500,20,0,45},
                                     Echo{{0,-60,-60},20,20,45,45},Echo{{0,-60,-60},37,79,0,0}})
                taps(right,echo);
        parallel();
        insertParity();
        safety();
        worstFeedback();
        std::cout << "Stereo taps, independent feedback and wet-only summation passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
