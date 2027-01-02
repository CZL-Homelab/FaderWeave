// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/audition.hpp"
#include "audio/interview.hpp"
#include "audio/sparse_matrix_shadow.hpp"
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
using namespace fw;
using namespace fw::audition;
using namespace std::chrono_literals;
using Block = std::array<Frame,period>;
constexpr unsigned first = 25, last = 55, blocks = 165;
using Banks = std::array<Block,3>; // Programme, phone, tablet

void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

Matrix interview() {
    Matrix mix;
    mix.inputs = 5;
    mix.outputs = 4;
    for (unsigned i=0; i<5; ++i)
        for (unsigned j=1; j<4; ++j) mix.sends[i][j] = {1.f,0.95f};
    fx::Draft dynamics;
    check(dynamics.append(L"compressor",0,0,std::array{-22.,3.,8.,130.,0.,4.}) &&
          dynamics.append(L"delay",1,0,std::array{23.,40.,24.}),"return chain");
    for (unsigned id : {3u,4u}) {
        Submix listener;
        listener.listener = id;
        check(listener.apply(mix) && mix.effects.attach(fx::bus,id-1,dynamics),"guest plan");
    }
    return mix;
}

enum class Wet { off, room, echo, early };
struct Rig {
    std::unique_ptr<Mixer> mixer = std::make_unique<Mixer>();
    Banks taps{};
    MusicDuck ducks[3];
    Ambience returns[3];
    bool enabled;
    Wet wet;
    explicit Rig(const Matrix& plan, DuckMode mode, Wet ambience=Wet::off)
        : ducks{MusicDuck(2,mode),MusicDuck(3,mode),MusicDuck(4,mode)}, enabled(mode!=DuckMode::off),
          wet(ambience) {
        auto trial=plan;
        if (wet!=Wet::off) for (unsigned slot=0;slot<3;++slot) {
            const auto id=slot+2;
            check(wet==Wet::early ? returns[slot].prepareEarly(plan,trial,id,EarlyRoom{{-12,-9,-9},slot==1})
                : wet==Wet::room ? returns[slot].prepare(plan,trial,id,Room{{-12,-9,-9},20,80,slot==1})
                                 : returns[slot].prepareEcho(plan,trial,id,Echo{{-12,-9,-9},73,137,45,45,slot==2}),
                  "wet allocation");
        }
        mixer->apply(trial);
    }

    Meters tick(unsigned n, unsigned guest, float drive, bool alone=false) {
        Block input{};
        for (unsigned i=0; i<5; ++i) {
            const bool burst = n>=first && n<last;
            // The guest is the ONLY variable. Both stereo channels of host,
            // peer and music continue identically through the release.
            const float level = i==guest ? (burst ? drive : 0.f) :
                                alone || i==3 ? 0.f : i==4 ? 0.125f : 0.042f;
            for (unsigned k=0; k<period; ++k) {
                const double phase = 2*std::numbers::pi*(n*period+k)*(217+83*i)/rate;
                const auto v = level*static_cast<float>(std::sin(phase));
                input[k] = {v, (i==guest ? -0.93f : 0.68f)*v};
            }
            mixer->capture(i,input);
        }
        for (unsigned index=0; index<3; ++index) {
            // Vary pull order to catch state shared by adjacent listeners.
            const auto slot = (index+n)%3;
            if (wet!=Wet::off) check(mixer->renderPreview(slot+1,taps[slot],enabled ? &ducks[slot] : nullptr,
                wet==Wet::room ? &returns[slot] : nullptr,wet==Wet::echo ? &returns[slot] : nullptr,
                wet==Wet::early ? &returns[slot] : nullptr),"wet sidechain path");
            else if (enabled) check(mixer->renderDucked(slot+1,taps[slot],ducks[slot]),"sidechain path");
            else mixer->render(slot+1,taps[slot]);
        }
        const auto levels = mixer->readMeters();
        check(!levels.resyncs,"unexpected FIFO reset");
        return levels;
    }
};

void pressure(unsigned guest, DuckMode mode, Wet wet) {
    const auto plan = interview();
    // Synthetic boundary: this pressure fixture builds only in-memory synthetic
    // matrices, taps and test threads. It opens no device, file, host or real
    // audio path. The shadow conversion below is a read-only configuration
    // check that must reject this plan without mutating it; it is never a
    // fallback for the real native Mixer path exercised by the pressure run.
    const auto before = plan;
    sparse_shadow::ShadowRequest shadowRequest;
    shadowRequest.matrix = &plan;
    const auto asymmetric = sparse_shadow::convertShadow(shadowRequest);
    check(!asymmetric.ok && asymmetric.error == sparse_shadow::ShadowError::asymmetric &&
          asymmetric.state.channels().empty(), "asymmetric native plan entered shadow");
    auto symmetric = plan;
    for (unsigned i=0; i<plan.inputs; ++i)
        for (unsigned j=0; j<plan.outputs; ++j)
            symmetric.sends[i][j].r = symmetric.sends[i][j].l;
    shadowRequest.matrix = &symmetric;
    const auto dsp = sparse_shadow::convertShadow(shadowRequest);
    check(!dsp.ok && dsp.error == sparse_shadow::ShadowError::dsp &&
          dsp.state.channels().empty(), "DSP native plan entered shadow");
    bool untouched = plan.inputs == before.inputs && plan.outputs == before.outputs &&
                     plan.modes == before.modes && plan.restart == before.restart;
    for (unsigned i=0; i<maxInputs; ++i) {
        for (unsigned j=0; j<maxOutputs; ++j)
            untouched = untouched && plan.sends[i][j].l == before.sends[i][j].l &&
                        plan.sends[i][j].r == before.sends[i][j].r;
        const auto& a = plan.processing[i], &b = before.processing[i];
        untouched = untouched && a.highPass == b.highPass && a.gate == b.gate &&
                    a.compressor == b.compressor && a.mono == b.mono && a.invert == b.invert &&
                    a.shape == b.shape;
    }
    for (unsigned j=0; j<maxOutputs; ++j)
        untouched = untouched && plan.alignment[j].frames == before.alignment[j].frames &&
                    plan.alignment[j].storage == before.alignment[j].storage &&
                    plan.alignment[j].reset == before.alignment[j].reset;
    for (unsigned i=0; i<=maxInputs; ++i)
        for (unsigned j=0; j<maxOutputs; ++j) {
            const auto a = plan.effects.rack(i,j), b = before.effects.rack(i,j);
            untouched = untouched && a.size() == b.size();
            for (std::size_t k=0; k<a.size(); ++k) {
                untouched = untouched && a[k].kind == b[k].kind && a[k].a == b[k].a &&
                            a[k].b == b[k].b && a[k].slot == b[k].slot &&
                            a[k].history == b[k].history;
                if (a[k].kind == fx::Kind::compressor && b[k].kind == fx::Kind::compressor)
                    untouched = untouched && std::memcmp(&a[k].comp,&b[k].comp,sizeof a[k].comp)==0;
                if (a[k].kind == fx::Kind::delay && b[k].kind == fx::Kind::delay)
                    untouched = untouched && std::memcmp(&a[k].echo,&b[k].echo,sizeof a[k].echo)==0;
            }
        }
    check(untouched, "shadow conversion mutated plan");
    Rig fixed(plan,mode,wet), hot(plan,mode,wet), alone(plan,mode,wet);
    const bool enabled=mode!=DuckMode::off;
    ProgrammeLimiter baseline, programme, soloProgramme;
    baseline.enable(enabled);
    programme.enable(enabled);
    soloProgramme.enable(enabled);
    bool limit=false, soloLimit=false, heard=false, peer=false, release=false, tail=false;
    for (unsigned n=0; n<blocks; ++n) {
        auto quiet = fixed.tick(n,guest,0);
        auto loud = hot.tick(n,guest,3.6f);
        const auto solo = alone.tick(n,guest,3.6f,true);
        // Exercise the optional true-peak stage only on programme copies.
        // It must also be driven by the guest alone in the enabled case.
        baseline.process(fixed.taps[0]);
        programme.process(hot.taps[0]);
        soloProgramme.process(alone.taps[0]);
        check(!quiet.limited[1],"fixed programme should not limit");
        limit |= loud.limited[1];
        soloLimit |= solo.limited[1];
        const auto differs = [&](unsigned bus) {
            return std::memcmp(fixed.taps[bus].data(),hot.taps[bus].data(),sizeof(Block))!=0;
        };
        check(!differs(guest),"self modulates stereo monitor");
        if (n>first && n<last) {
            heard |= differs(0);
            peer |= differs(3-guest);
        }
        // By now the burst has cleared the input FIFO. The programme still
        // has gain recovery and the peer still has compressor/echo history.
        if (n>=last+5) {
            release |= differs(0);
            tail |= differs(3-guest);
        }
        if (n>5) check(loud.outputs[guest+1].l>0.005f && loud.outputs[guest+1].r>0.005f,
                       "silent monitor is not isolation");
    }
    check(limit && soloLimit && heard && peer && release && tail,"weak nonlinear control");
    if (wet!=Wet::off) {
        check(alone.returns[guest].reading().peak==0 && alone.returns[0].reading().peak>0 &&
              alone.returns[3-guest].reading().peak>0 && fixed.returns[guest].reading().peak>0 &&
              fixed.returns[guest].reading().peak==hot.returns[guest].reading().peak,"wet self isolation");
    }
    if (enabled) {
        check(baseline.minimumGain()==1 && programme.minimumGain()<0.99f && soloProgramme.minimumGain()<0.99f,
              "no true-peak control pressure");
        std::cout << "Guest " << guest << " solo programme TP cut "
                  << -20*std::log10(soloProgramme.minimumGain()) << " dB, programme music cut "
                  << hot.ducks[0].reduction() << " dB\n";
        // The peer's 300 Hz tone sits on the lower shoulder of the 500 Hz band.
        check(hot.ducks[guest].reduction()==fixed.ducks[guest].reduction() &&
              hot.ducks[guest].reduction()>(mode==DuckMode::mid500 ? 0.1 : 1.),"own detector history changed");
        for (auto slot : {0u,3-guest})
            check(hot.ducks[slot].reduction()>10 && hot.ducks[slot].reduction()>fixed.ducks[slot].reduction(),
                  "no pressure on programme or peer sidechain");
    }
}

void untrustedReturn(Wet wet) {
    const auto plan=interview();
    Rig quiet(plan,DuckMode::mid500,wet), hot(plan,DuckMode::mid500,wet);
    bool control=false;
    for (unsigned n=0;n<blocks;++n) {
        quiet.tick(n,3,0);
        hot.tick(n,3,3.6f);
        control |= std::memcmp(quiet.taps[0].data(),hot.taps[0].data(),sizeof(Block))!=0;
        for (unsigned guest : {1u,2u})
            check(!std::memcmp(quiet.taps[guest].data(),hot.taps[guest].data(),sizeof(Block)) &&
                  hot.returns[guest].reading().peak==quiet.returns[guest].reading().peak,"OBS in guest mix");
    }
    check(control && hot.returns[0].reading().peak==quiet.returns[0].reading().peak,
          "OBS must reach programme dry only when explicitly opened");
}

// Pan the key left and the player right. If the detector also mixed any
// audio we could not recover the gain from the right sample alone.
void envelope() {
    auto mixer = std::make_unique<Mixer>();
    Matrix plan;
    plan.inputs=5;
    plan.outputs=4;
    plan.sends[0][1]={1,0};
    plan.sends[4][1]={0,1};
    mixer->apply(plan);
    MusicDuck duck(2);
    Block voice{}, player{}, output{};
    player.fill({0.25f,0.25f});
    constexpr double floor=0.251188643150958;
    double attack=0, release=0, prior=0;
    // The extra two input periods are the existing mixer FIFO.
    for (unsigned n=0; n<210; ++n) {
        if (n==32) {
            plan.sends[0][1]={};
            mixer->apply(plan);
        }
        voice.fill(n<10 ? Frame{} : n>=32 ? Frame{7.f,-7.f} : Frame{0.5f,-0.5f});
        mixer->capture(0,voice);
        mixer->capture(4,player);
        check(mixer->renderDucked(1,output,duck),"envelope render");
        const auto gain=output.back().r/0.25;
        if (n==11) check(gain==1,"attenuation before onset");
        if (n==12) attack=gain;
        if (n==31) check(std::abs(gain-floor)<0.00001,"depth");
        if (n>=32) for (const auto s : output) {
            check(s.l==0 && s.r>=prior && s.r<=0.25f,"mute leak or nonmonotonic release");
            prior=s.r;
        }
        if (n==49) release=gain;
    }
    check(std::abs(attack-(floor+(1-floor)*std::exp(-1.)))<0.00001 &&
          std::abs(release-(1-(1-floor)*std::exp(-1.)))<0.00001 &&
          prior>0.24995 && !mixer->readMeters().resyncs,"attack, release or recovery");
    std::cout << "Gain after 10 ms " << attack << ", after 180 ms release " << release
              << ", maximum cut " << duck.reduction() << " dB, recovered " << prior/0.25 << '\n';

    // A detector cannot follow a different listener or accept an open
    // self/unknown return, even if a caller forgot to isolate the plan.
    MusicDuck phone(3);
    plan.sends[1][2]={1,1};
    mixer->apply(plan);
    output.fill({1,1});
    check(!mixer->renderDucked(2,output,phone),"unisolated self accepted");
    for (auto s : output) check(s.l==0 && s.r==0,"refusal retained prior audio");
    plan.sends[1][2]={};
    plan.sends[3][2]={1,1};
    mixer->apply(plan);
    check(!mixer->renderDucked(2,output,phone) && !mixer->renderDucked(1,output,phone),"unsafe reuse");
    std::array<Frame,period+1> oversized{};
    check(!mixer->renderDucked(1,oversized,duck),"oversized detector input");
}

// A sub-block offset catches both an early detector and a bypassed delay.
// An independent, unaligned bus supplies the exact reference samples.
void alignedEnvelope(bool enabled) {
    auto mixer = std::make_unique<Mixer>();
    auto bank = std::make_unique<SyncBank>();
    Matrix plan;
    plan.inputs=5;
    plan.outputs=4;
    constexpr unsigned offset=period+73;
    plan.alignment[1]={offset,bank.get()};
    for (unsigned out : {0u,1u}) {
        plan.sends[0][out]={1,0};
        plan.sends[4][out]={0,1};
    }
    mixer->apply(plan);
    MusicDuck plain(1), aligned(2);
    Block voice{}, player{}, a{}, b{};
    std::array<Frame,offset> fifo{};
    unsigned pos=0;
    bool heard=false, recovered=false;
    player.fill({0.25f,0.25f});
    for (unsigned n=0; n<48; ++n) {
        if (n==20 || n==25) {
            plan.sends[0][1]=n==20 ? Frame{} : Frame{1,0};
            mixer->apply(plan);
        }
        voice.fill(n<8 || n>=25 ? Frame{} : Frame{0.5f,0.5f});
        mixer->capture(0,voice);
        mixer->capture(4,player);
        if (enabled) {
            check(mixer->renderDucked(0,a,plain) && mixer->renderDucked(1,b,aligned),"aligned render");
        } else {
            mixer->render(0,a);
            mixer->render(1,b);
        }
        for (unsigned k=0; k<period; ++k) {
            if (n<20) {
                check(b[k].l==fifo[pos].l && b[k].r==fifo[pos].r,"offset or envelope mismatch");
                fifo[pos]=a[k];
                pos=(pos+1)%offset;
                heard |= b[k].l>0 && (enabled ? b[k].r<0.2f : b[k].r==0.25f);
            } else {
                check(!b[k].l && b[k].r>0,"delayed key leaked or player lost");
                recovered |= b[k].r>0.19f;
            }
        }
    }
    check(heard && recovered && !mixer->readMeters().resyncs,"alignment, mute or release");
    if (enabled) {
        plan.alignment[1].storage=nullptr;
        mixer->apply(plan);
        check(!mixer->renderDucked(1,b,aligned),"broken alignment accepted in duck-only preview");
        for (const auto s : b) check(!s.l && !s.r,"invalid duck-only block was audible");
    }
}

void preview(DuckMode mode) {
    const std::atomic_bool active{false};
    auto mix=interview();
    for (unsigned listener : {3u,4u}) {
        Submix branch;
        branch.listener=listener;
        const unsigned out=listener-1, self=listener-2;
        const auto plain=render(mix,{},active,branch);
        branch.duck=mode;
        const auto clean=render(mix,{},active,branch);
        auto forced=mix;
        forced.sends[self][out]=forced.sends[3][out]={63.f,60.f};
        const auto risky=render(forced,{},active,branch);
        check(plain.problem==Problem::none && clean.problem==Problem::none &&
              risky.problem==Problem::none,"duck preview");
        const auto& tested=clean.results()[2];
        const auto& proof=*tested.programme;
        check(proof.duckHz==(mode==DuckMode::mid500 ? 500u : 0u) &&
              proof.voiceKeys==(listener==3 ? 5u : 3u) && proof.duckReduction>0 &&
              proof.duckReduction<=12 && tested.latency==0,"preview metadata");
        check(plain.results()[0].original==clean.results()[0].original &&
              plain.results()[1].original==clean.results()[1].original &&
              plain.results()[2].original!=tested.original,"B only");
        for (unsigned i=0;i<3;++i) {
            const auto& a=clean.results()[i];
            const auto& b=risky.results()[i];
            check(a.samples.size()==length && b.samples.size()==length &&
                  std::memcmp(a.samples.data(),b.samples.data(),length*sizeof(Frame))==0 &&
                  a.matched==b.matched && a.trim==b.trim && a.peak==b.peak,"preview mismatch");
        }
        branch.levels[4].target=-60;
        check(render(mix,{},active,branch).problem==Problem::noDuckPath,"missing player");
        branch.levels[4].target=0;
        for (unsigned i=0;i<3;++i) branch.levels[i].target=-60;
        auto blocked=render(forced,{},active,branch);
        check(blocked.problem==Problem::noDuckPath && blocked.bus().empty() &&
              !blocked.select(0),"missing key must not silently bypass");
    }
    Submix programme;
    programme.protect=true;
    programme.duck=mode;
    if (mode==DuckMode::mid500) {
        programme.room.emplace();
        programme.echo.emplace();
        programme.early.emplace();
    }
    auto combined=render(mix,{},active,programme);
    check(combined.problem==Problem::none && combined.results()[2].latency==240 &&
          combined.results()[2].programme->voiceKeys==7 && combined.results()[2].peak<=-1,"programme TP");

    // Alignment belongs to the output worker. Even a full matrix passed
    // directly to the comparison must not borrow or overwrite its history.
    auto storage=std::make_unique<SyncBank>();
    for (auto& ring : *storage) ring.fill({2.f,-2.f});
    mix.alignment[1]={17*(rate/1000),storage.get()};
    const auto aligned=render(mix,{},active,programme);
    for (const auto& ring : *storage)
        for (const auto frame : ring)
            check(frame.l==2.f && frame.r==-2.f,"preview wrote output delay history");
    check(aligned.problem==Problem::none,"alignment blocked programme preview");
    if (mode==DuckMode::mid500) {
        const auto& proof=*aligned.results()[2].programme;
        check(proof.room && proof.room->peak>0 && proof.echo && proof.echo->peak>0 &&
              proof.early && proof.early->peak>0 && proof.duckReduction>0,"missing aligned return proof");
    }
    for (unsigned i=0;i<3;++i) {
        const auto& a=combined.results()[i];
        const auto& b=aligned.results()[i];
        check(a.samples.size()==length && b.samples.size()==length && a.latency==b.latency &&
              !std::memcmp(a.samples.data(),b.samples.data(),length*sizeof(Frame)),"alignment reached preview");
    }
}

// Timed unit includes generation, three stereo destinations, two compressor
// and delay chains, per-block meter reads and changing programme pressure.
void benchmark() {
    using Clock=std::chrono::steady_clock;
    const auto plan=interview();
    std::cout << "round,duck,p50_us,p95_us,p99_us,max_us,over_10ms,checksum,controller_bytes\n";
    constexpr DuckMode modes[]{DuckMode::off,DuckMode::full,DuckMode::mid500};
    constexpr const char* labels[]{"off","on","mid500"};
    for (unsigned round=1; round<=5; ++round) {
        for (unsigned i=0; i<3; ++i) {
            const auto index=(round+i)%3;
            Rig fixture(plan,modes[index]);
            std::array<double,blocks> times{};
            double sum=0;
            unsigned missed=0;
            for (unsigned n=0;n<blocks;++n) {
                const auto start=Clock::now();
                fixture.tick(n,1,3.6f);
                times[n]=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
                if (times[n]>=10000) ++missed;
                for (auto& tap : fixture.taps) sum+=tap[n].r;
            }
            std::sort(times.begin(),times.end());
            std::cout << round << ',' << labels[index] << ',' << times[blocks/2] << ','
                      << times[blocks*95/100] << ',' << times[blocks*99/100] << ',' << times.back() << ','
                      << missed << ',' << sum << ',' << sizeof(MusicDuck) << '\n';
            std::this_thread::sleep_for(60ms);
        }
    }
}
} // namespace

int main(int argc,char** argv) {
    try {
        std::cout << std::fixed << std::setprecision(8);
        if (argc==2 && std::string_view(argv[1])=="--bench") {
            benchmark();
            return 0;
        }
        envelope();
        alignedEnvelope(false);
        alignedEnvelope(true);
        for (auto mode : {DuckMode::off,DuckMode::full,DuckMode::mid500}) {
            if (mode!=DuckMode::off) preview(mode);
            for (unsigned guest : {1u,2u})
                for (auto wet : {Wet::off,Wet::room,Wet::echo,Wet::early}) pressure(guest,mode,wet);
        }
        for (auto wet : {Wet::room,Wet::echo,Wet::early}) untrustedReturn(wet);
        std::cout << "Programme and peer changed, solo limiter and tails active, "
                  << blocks*period*24 << " self and " << blocks*period*6 << " OBS frames identical\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
