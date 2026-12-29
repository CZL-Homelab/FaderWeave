// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/audition.hpp"
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
using namespace fw;
using namespace fw::audition;
using Block = std::array<Frame,period>;
using Clock = std::chrono::steady_clock;
constexpr unsigned out = 1;
static_assert(sizeof(Ambience)<=4096);
const std::atomic_bool running{false};
void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

Matrix interview() {
    Matrix plan;
    plan.inputs=5;
    plan.outputs=4;
    for (auto& send : plan.sends) send[out]={1,1};
    return plan;
}

struct Response {
    unsigned left=rate, right=rate, last=0;
    double early=0, late=0;
    float peak=0;
};

// Warm the FIFO, inject a stereo-axis unit impulse, then remove only the
// normal FIFO offset. The sample limiter acts on the direct impulse.
Response impulse(bool right, Room settings, double target=0, unsigned source=0) {
    auto mix=std::make_unique<Mixer>();
    const auto reference=interview();
    auto plan=reference;
    Submix branch;
    branch.levels[source].target=target;
    Ambience room;
    check(branch.apply(plan) && room.prepare(reference,plan,2,settings),"impulse plan");
    mix->apply(plan);
    constexpr unsigned start=5, origin=start*period+Timeline::target;
    Response result;
    for (unsigned n=0; n<start+2+rate/period; ++n) {
        Block block{};
        for (unsigned i=0; i<5; ++i) {
            block[0]=i==source && n==start ? (right ? Frame{0,1} : Frame{1,0}) : Frame{};
            mix->capture(i,block);
        }
        check(mix->renderPreview(out,block,nullptr,&room),"impulse render");
        for (unsigned k=0; k<period; ++k) {
            const auto [l,r]=block[k];
            const unsigned pos=n*period+k;
            if (pos<=origin) {
                const auto direct=pos==origin ? std::min(0.89125094f,plan.sends[source][out].l) : 0.f;
                check((right ? r : l)==direct && (right ? l : r)==0 && room.reading().peak==0,
                      "premature return or duplicate dry signal");
                continue;
            }
            const auto t=pos-origin;
            if (l!=0 && result.left==rate) result.left=t;
            if (r!=0 && result.right==rate) result.right=t;
            if (std::max(std::abs(l),std::abs(r))>=0.0001f) result.last=t;
            const double energy=double(l)*l+double(r)*r;
            if (t<rate/5) result.early+=energy;
            if (t>=rate/5 && t<rate/2) result.late+=energy;
        }
    }
    result.peak=room.reading().peak;
    check(!mix->readMeters().resyncs && !room.reading().truncated,"unexpected history reset");
    return result;
}

void responses() {
    Room settings{{0,-60,-60},20,50,false};
    unsigned lastLeft=0, lastRight=0;
    for (unsigned decay : {0u,50u,80u}) {
        settings.decay=decay;
        const auto left=impulse(false,settings), right=impulse(true,settings);
        check(left.left==960+1423 && left.right==960+1867 &&
              right.right==960+1601 && right.left==960+2111,"wrong pre-delay or stereo taps");
        check(left.peak==0.5f && right.peak==0.5f && left.last<rate-1 && right.last<rate-1 &&
              left.late>0 && right.late>0,"return gain or tail");
        std::cout << "Decay " << decay << " L/R last >= -80 dBFS frames " << left.last << '/'
                  << right.last << ", L/R late/early energy dB " << 10*std::log10(left.late/left.early)
                  << '/' << 10*std::log10(right.late/right.early) << '\n';
        check(left.last>lastLeft && right.last>lastRight,"decay must lengthen both tails");
        lastLeft=left.last;
        lastRight=right.last;
        if (decay==0) check(left.last<rate/4 && right.last<rate/4,"short tail");
        if (decay==80) check(left.last>rate/3 && right.last>rate/3,"long tail");
    }
    settings.delayMs=0;
    const auto flat=impulse(false,settings);
    settings.delayMs=100;
    const auto post=impulse(false,settings,-12);
    settings.pre=true;
    const auto pre=impulse(false,settings,-12);
    check(flat.left==1423 && post.left==4800+1423 && pre.left==post.left &&
          std::abs(20*std::log10(post.peak/pre.peak)+12)<0.0001 && pre.peak==flat.peak,
          "pre/post fader or zero-delay rack");
    std::cout << "B -12 dB, pre/post wet peaks " << pre.peak << '/' << post.peak << '\n';
    settings.sends={-60,-6,-30};
    check(impulse(false,settings).peak==0 && impulse(true,settings,0,3).peak==0 &&
          impulse(false,settings,0,4).peak==0,"send off, OBS or music in room");
    const auto b=impulse(false,settings,0,1), c=impulse(false,settings,0,2);
    check(std::abs(20*std::log10(b.peak/c.peak)-24)<0.0001,"independent send levels");
}

enum class Return { room, echo, early };
enum class Cut { mute, queued, discontinuity, inputSwap, outputSwap, underrun };

void hardMute(bool pre, Cut scenario, Return kind) {
    const bool echoOnly=kind==Return::echo, early=kind==Return::early;
    auto plan=interview();
    fx::Draft echo;
    check(echo.append(L"delay",0,0,std::array{41.,50.,30.}) &&
          plan.effects.attach(fx::bus,out,echo),"shared downstream echo");
    auto mix=std::make_unique<Mixer>();
    Ambience room;
    auto trial=plan;
    check(early ? room.prepareEarly(plan,trial,2,EarlyRoom{{0,-6,-60},pre})
        : echoOnly ? room.prepareEcho(plan,trial,2,Echo{{0,-6,-60},62,180,45,45,pre})
                   : room.prepare(plan,trial,2,Room{{0,-6,-60},17,80,pre}),"mute plan");
    mix->apply(trial);
    bool heard=false;
    const unsigned cut=early ? 10 : 18;
    for (unsigned n=0;n<90;++n) {
        if (n==cut) {
            auto closed=trial;
            closed.sends[0][out]={};
            if (scenario==Cut::mute) mix->apply(closed);
            else if (scenario==Cut::queued) {
                auto queued=trial;
                queued.replace(closed);
                queued.replace(trial);
                mix->apply(queued);
            } else if (scenario==Cut::discontinuity) mix->discontinuity(0);
            else if (scenario==Cut::inputSwap) mix->replacePort(0,false);
            else if (scenario==Cut::outputSwap) mix->replacePort(out,true);
        }
        if (n==24 && scenario==Cut::mute) mix->apply(trial);
        Block block{};
        for (unsigned i=0;i<5;++i) {
            block[0]=i==0 && n==4 ? Frame{0.4f,-0.1f} : Frame{};
            if (scenario==Cut::underrun && !i && n>=cut-2 && n<=cut) continue;
            mix->capture(i,block);
        }
        check(mix->renderPreview(out,block,nullptr,echoOnly || early ? nullptr : &room,
                                 echoOnly ? &room : nullptr,early ? &room : nullptr),
              "mute render");
        for (const auto s : block) {
            if (n>=cut) check(!s.l && !s.r,"wet tail survived source mute or restart");
            else if (n>(early ? 7u : 11u) && (s.l || s.r)) heard=true;
        }
    }
    check(heard && room.reading().peak>0 && room.reading().truncated,"missing shared-tail notice");
    const auto resyncs=mix->readMeters().resyncs;
    check((resyncs!=0)==(scenario==Cut::underrun || scenario==Cut::discontinuity),"unexpected resync");
}

// Low-level preview accepts a synthetic aligned bus. The high-level comparison
// must separately strip all session-owned rings before it makes its private copy.
void alignedReturns() {
    constexpr unsigned offset=period+73;
    auto bank=std::make_unique<SyncBank>();
    auto mixer=std::make_unique<Mixer>();
    Matrix plan;
    plan.inputs=5;
    plan.outputs=4;
    plan.alignment[1]={offset,bank.get()};
    fx::Draft swap,invert;
    check(swap.append(L"swap",0,0,{}) && invert.append(L"invert",0,0,{}),"order inserts");
    for (unsigned j : {0u,1u}) {
        plan.sends[0][j]={1,1};
        check(plan.effects.attach(0,j,swap) && plan.effects.attach(fx::bus,j,invert),"order racks");
    }
    auto trial=plan;
    Ambience room[2],echo[2],early[2];
    for (unsigned j : {0u,1u}) {
        check(room[j].prepare(plan,trial,j+1,Room{{0,-60,-60},10,50}) &&
              echo[j].prepareEcho(plan,trial,j+1,Echo{{0,-60,-60},20,22,0,0}) &&
              early[j].prepareEarly(plan,trial,j+1,EarlyRoom{{0,-60,-60}}),"order plan");
    }
    mixer->apply(trial);
    Block output[2]{};
    std::array<Frame,offset> fifo{};
    unsigned pos=0;
    const auto render=[&](unsigned j) {
        return mixer->renderPreview(j,output[j],nullptr,&room[j],&echo[j],&early[j]);
    };
    constexpr unsigned pulse=4*period+31+Timeline::target;
    unsigned arrivals=0;
    for (unsigned n=0;n<32;++n) {
        Block voice{};
        if (n==4) voice[31]={0.25f,0};
        mixer->capture(0,voice);
        check(render(n%2) && render(1-n%2),"wet pull order");
        for (unsigned i=0;i<period;++i) {
            const auto a=output[0][i],b=output[1][i];
            check(b.l==fifo[pos].l && b.r==fifo[pos].r,"dry/wet alignment mismatch");
            fifo[pos]=a;
            pos=(pos+1)%offset;
            const unsigned t=n*period+i;
            // The send swaps left to right. The bus inverts the entire sum.
            const auto at=[&](unsigned delay,float left,float right) {
                if (t!=pulse+delay) return;
                check(std::abs(a.l-left)<1e-6f && std::abs(a.r-right)<1e-6f,"wrong wet tap order");
                ++arrivals;
            };
            at(0,0,-0.25f);
            at(960,0,-0.25f*std::pow(10.f,-9.f/20));
            at(1056,-0.25f*std::pow(10.f,-15.f/20),0);
            at(1601,0,-0.075f);
            at(480+1601,0,-0.125f);
        }
    }
    check(arrivals==5 && !mixer->readMeters().resyncs,"missing wet impulse");
    trial.alignment[1].storage=nullptr;
    mixer->apply(trial);
    output[1].fill({1,1});
    check(!render(1) && !early[1].reading().mask,"invalid alignment accepted");
    for (auto frame : output[1]) check(!frame.l && !frame.r,"output survived invalid bank");
    std::cout << "Wet order and isolation matched " << 32*period << " stereo frames at offset " << offset << '\n';
}

void safety() {
    Submix branch;
    branch.room.emplace();
    const auto refuse=[&](const Matrix& plan){
        auto cmp=render(plan,{},running,branch);
        check(cmp.problem==Problem::noRoomPath && !cmp.select(2) && cmp.bus().empty(),"silent fallback");
    };
    const auto clean=interview();
    for (auto& f : branch.levels) f.target=-60;
    refuse(clean);
    branch.levels={};
    branch.room->sends={-60,-60,-60};
    refuse(clean);
    branch.room->sends={-12,-60,-60};
    branch.levels[0].master=-60;
    refuse(clean);
    branch.levels[0]={};
    auto plan=clean;
    fx::Draft chain;
    check(chain.append(L"delay",0,0,std::array{20.,10.,30.}),"chain");
    check(plan.effects.attach(0,out,chain),"insert");
    branch.room->pre=true;
    refuse(plan);
    branch.room->pre=false;
    check(render(plan,{},running,branch).problem==Problem::none,"post-insert");
    auto silent=clean;
    fx::Draft stop;
    check(stop.append(L"gain",0,0,std::array{-60.}) && silent.effects.attach(0,out,stop),"closed insert");
    const auto result=render(silent,{},running,branch);
    check(result.problem==Problem::none && result.results()[2].programme->room->peak==0,
          "wet branch bypassed a muted insert");
    for (unsigned i=0; i<fx::maxDelays-1; ++i)
        check(plan.effects.attach(i,0,chain),"fill delay slots");
    refuse(plan);
    auto mix=std::make_unique<Mixer>();
    plan=clean;
    plan.sends[0][2]={1,1};
    Ambience room;
    check(room.prepare(plan,plan,3,Room{}),"guest plan");
    Block block{};
    mix->apply(plan);
    std::array<Frame,period+1> tooLarge{};
    check(!mix->renderPreview(2,tooLarge,nullptr,&room) && mix->renderPreview(2,block,nullptr,&room),
          "wrong room block limit");
    auto other=std::make_unique<Mixer>();
    other->apply(plan);
    check(!other->renderPreview(2,block,nullptr,&room),"room followed another engine");
    const auto reject=[&](unsigned output){
        block.fill({1,1});
        mix->apply(plan);
        check(!mix->renderPreview(output,block,nullptr,&room),"unsafe render");
        for (auto s : block) check(!s.l && !s.r,"refusal leaked audio");
    };
    reject(1);
    plan.sends[0][2]={0.2f,0.3f};
    reject(2);
    plan.sends[0][2]={1,1};
    plan.sends[1][2]={1,1};
    reject(2);
    plan.sends[1][2]={};
    plan.sends[3][2]={1,1};
    reject(2);
    plan.sends[3][2]={};
    plan.effects={};
    reject(2);
}

void compare(bool echo, bool early=false) {
    auto source=interview();
    for (unsigned i=0;i<5;++i) for (unsigned j : {2u,3u}) source.sends[i][j]={0.4f,0.3f};
    for (unsigned id : {3u,4u}) {
        Submix branch;
        branch.listener=id;
        branch.duck=id==3 ? DuckMode::mid500 : DuckMode::full;
        branch.levels[0].target=-6;
        const auto before=render(source,{},running,branch);
        branch.room=Room{{-9,-12,-15},20,50,id==3};
        if (echo) branch.echo=Echo{{-12,-18,-9},97,213,45,35,id==4};
        if (early) branch.early=EarlyRoom{{-15,-9,-12},id==3};
        const auto after=render(source,{},running,branch);
        auto unsafe=source;
        unsafe.sends[id-2][id-1]=unsafe.sends[3][id-1]={63,63};
        const auto forced=render(unsafe,{},running,branch);
        check(before.problem==Problem::none && after.problem==Problem::none &&
              forced.problem==Problem::none,"blocked guest render");
        for (unsigned i=0;i<3;++i) {
            const auto& a=before.results()[i];
            const auto& b=after.results()[i];
            const auto& c=forced.results()[i];
            check((a.original==b.original)==(i!=2) && b.latency==0,"B only, no wet latency compensation");
            check(b.samples.size()==length && c.samples.size()==length && b.peak<=ceiling &&
                  std::memcmp(b.samples.data(),c.samples.data(),length*sizeof(Frame))==0,
                  "forced send affected a matched preview");
        }
        const auto& dry=*before.results()[2].programme;
        const auto& wet=*after.results()[2].programme;
        check(!dry.early && (early ? wet.early && wet.early->peak>0 && wet.early->mask==(id==3 ? 5u : 3u)
                                   : !wet.early),"IR listener proof");
        check(!dry.echo && (echo ? wet.echo && wet.echo->peak>0 && wet.echo->mask==(id==3 ? 5u : 3u)
                                 : !wet.echo),"echo listener proof");
        check(!dry.room && wet.room && wet.room->mask==(id==3 ? 5u : 3u) && wet.room->peak>0 &&
              dry.duckReduction==wet.duckReduction && wet.duckReduction>0,"wet return drove detector");
    }
    Submix programme;
    programme.protect=true;
    programme.duck=DuckMode::mid500;
    programme.room.emplace();
    if (echo) programme.echo.emplace();
    if (early) programme.early.emplace();
    auto combined=render(source,{},running,programme);
    const auto& clip=combined.results()[2];
    check(combined.problem==Problem::none && clip.latency==240 && clip.peak<=ceiling &&
          clip.programme->room->mask==7 && clip.programme->room->peak>0,"room with true-peak guard");
    if (echo) check(clip.programme->echo->mask==7 && clip.programme->echo->peak>0,"combined echo");
    if (early) check(clip.programme->early->mask==7 && clip.programme->early->peak>0,"combined IR");
    std::cout << "A2 echo " << echo << " IR " << early << " preview peak dBTP " << clip.peak << ", latency " << clip.latency
              << " frames, forced guest/OBS matched stereo frames " << 6*length << '\n';
}

void benchmark() {
    using namespace std::chrono_literals;
    constexpr unsigned blocks=180;
    constexpr const char* labels[]={"bypass","post","pre","echoPost","echoPre","both","early","hybrid","all"};
    std::cout << "round,room,p50_us,p95_us,p99_us,max_us,over_10ms,checksum,room_bytes,mixer_bytes\n";
    for (unsigned round=1;round<=5;++round) for (unsigned index=0;index<std::size(labels);++index) {
        const auto mode=(round+index)%std::size(labels);
        const auto source=interview();
        auto trial=source;
        auto mix=std::make_unique<Mixer>();
        Probe probe;
        MusicDuck duck(2,DuckMode::mid500);
        Ambience room, echo, early;
        Submix branch;
        branch.levels[0].target=-9;
        check(branch.apply(trial),"bench trial");
        const bool withRoom=mode==1 || mode==2 || mode==5 || mode>=7;
        const bool withEcho=(mode>=3 && mode<=5) || mode==8;
        const bool withEarly=mode>=6;
        if (withRoom) check(room.prepare(source,trial,2,Room{{-15,-12,-9},20,50,mode==2}),"bench room");
        if (withEcho) check(echo.prepareEcho(source,trial,2,Echo{{-12,-12,-12},120,210,30,15,mode==4}),"bench echo");
        if (withEarly) check(early.prepareEarly(source,trial,2,EarlyRoom{{-15,-12,-9},false}),"bench IR");
        mix->apply(trial);
        std::array<double,blocks> times{};
        double checksum=0;
        unsigned missed=0;
        Block block{};
        for (unsigned n=0;n<blocks;++n) {
            const auto start=Clock::now();
            probe.feed(*mix,5,block);
            check(mix->renderPreview(out,block,&duck,withRoom ? &room : nullptr,
                                     withEcho ? &echo : nullptr,withEarly ? &early : nullptr),
                  "bench render");
            check(!mix->readMeters().resyncs,"bench resync");
            times[n]=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
            if (times[n]>=10000) ++missed;
            checksum+=block[n].r;
        }
        std::sort(times.begin(),times.end());
        std::cout << round << ',' << labels[mode] << ',' << times[blocks/2] << ',' << times[blocks*95/100]
                  << ',' << times[blocks*99/100] << ',' << times.back() << ',' << missed << ',' << checksum
                  << ',' << sizeof(Ambience) << ',' << sizeof(Mixer) << '\n';
        std::this_thread::sleep_for(60ms);
    }
}
} // namespace

int main(int argc,char** argv) {
    try {
        std::cout << std::fixed << std::setprecision(7);
        if (argc==2 && std::string_view(argv[1])=="--bench") {
            benchmark();
            return 0;
        }
        responses();
        safety();
        alignedReturns();
        for (auto kind : {Return::room,Return::echo,Return::early})
            for (bool pre : {false,true})
                for (auto cut : {Cut::mute,Cut::queued,Cut::discontinuity,Cut::inputSwap,Cut::outputSwap,Cut::underrun})
                    hardMute(pre,cut,kind);
        for (bool echo : {false,true}) compare(echo);
        compare(true,true);
        std::cout << "Wet impulse, timing, faders, mute and routing checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
