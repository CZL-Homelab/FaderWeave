// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/interview.hpp"
#include <complex>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <memory>

namespace {
using namespace fw;
using namespace fw::audition;
using Block = std::array<Frame,period>;
using Phasor = std::complex<double>;
constexpr unsigned bins[] = {50,350,500,750,8000};
constexpr double pi = std::numbers::pi;
constexpr unsigned cycle = rate/50;
static_assert(cycle==2*period && sizeof(MusicDuck)<=2560);

void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

struct Signal {
    std::array<Frame,cycle> voice{}, music{};
    unsigned tone;
    Signal(unsigned key, bool oneSided=false, unsigned only=0) : tone(only) {
        for (unsigned n=0;n<cycle;++n) {
            const double t=2*pi*n/rate;
            if (key) voice[n]={float(.45*std::sin(t*key)),oneSided ? 0.f : float(.45*std::cos(t*key))};
            for (unsigned hz : bins) {
                if (only && only!=hz) continue;
                music[n].l+=float(.055*std::sin(t*hz+.26));
                music[n].r+=float(.045*std::cos(t*hz-.43));
            }
        }
    }
};

struct Measurement {
    std::array<Phasor,std::size(bins)> amplitude{};
    std::array<Phasor,4> harmonics{};
    double energy = 0;
    static constexpr unsigned count = 20*period;
    void add(double sample,unsigned frame,unsigned tone) {
        energy+=sample*sample/count;
        for (unsigned j=0; j<std::size(bins); ++j) {
            const double a=2*pi*bins[j]*frame/rate;
            amplitude[j] += (2*sample/count)*Phasor(std::cos(a),-std::sin(a));
        }
        if (tone) for (unsigned h=2; h<=5 && tone*h<rate/2; ++h) {
            const double a=2*pi*tone*h*frame/rate;
            harmonics[h-2] += (2*sample/count)*Phasor(std::cos(a),-std::sin(a));
        }
    }
    double residual() const {
        double extra=energy;
        for (auto z:amplitude) extra-=std::norm(z)/2;
        check(energy>1e-6,"empty measurement");
        return 10*std::log10(std::max(1e-16,extra/energy));
    }
};
using Pair = std::array<Measurement,2>;

Pair measure(DuckMode mode, const Signal& source) {
    const bool silentPlayer=std::all_of(source.music.begin(),source.music.end(),
        [](Frame f){return f.l==0 && f.r==0;});
    // Independent, linked stereo channels. The probe FIFO delays both inputs
    // by exactly one coherent cycle. Remove the normal voice send once, then
    // project the remaining player onto each known sine and cosine.
    auto mixer=std::make_unique<Mixer>();
    Matrix plan;
    plan.inputs=5;
    plan.outputs=4;
    plan.sends[0][1]=plan.sends[4][1]={1,1};
    mixer->apply(plan);
    MusicDuck duck(2,mode);
    Block output{};
    Pair pair{};
    constexpr unsigned warm=100;
    for (unsigned n=0;n<warm+Measurement::count/period;++n) {
        const auto pos=n*period%cycle;
        const auto key=std::span(source.voice).subspan(pos,period);
        const auto music=std::span(source.music).subspan(pos,period);
        mixer->capture(0,key);
        mixer->capture(4,music);
        if (mode==DuckMode::off) mixer->render(1,output);
        else check(mixer->renderDucked(1,output,duck),"rejected spectral fixture");
        if (n<warm) continue;
        for (unsigned i=0;i<period;++i) {
            if (mode==DuckMode::off || (key[i].l==0 && key[i].r==0 && !duck.reduction()) ||
                silentPlayer) {
                const Frame ref{key[i].l+music[i].l,key[i].r+music[i].r};
                check(!std::memcmp(&ref,&output[i],sizeof(Frame)),"nontransparent bypass");
            }
            pair[0].add(double(output[i].l)-key[i].l,pos+i,source.tone);
            pair[1].add(double(output[i].r)-key[i].r,pos+i,source.tone);
        }
    }
    auto levels=mixer->readMeters();
    check(!levels.resyncs && !levels.limited[1],"limiter or FIFO invalidated measurement");
    return pair;
}

void spectrum() {
    const Signal stimulus(500);
    const auto dry=measure(DuckMode::off,stimulus);
    const auto full=measure(DuckMode::full,stimulus);
    const auto band=measure(DuckMode::mid500,stimulus);
    const auto one=measure(DuckMode::mid500,Signal(500,true));
    std::cout<<"channel,hz,full_dB,full_degrees,band_dB,band_degrees\n";
    for (unsigned ch=0; ch<2; ++ch) {
        for (unsigned j=0; j<std::size(bins); ++j) {
            const auto ref=dry[ch].amplitude[j];
            const auto broad=full[ch].amplitude[j]/ref, focused=band[ch].amplitude[j]/ref;
            const auto db=20*std::log10(std::abs(focused)), angle=std::arg(focused)*180/pi;
            const auto broadDb=20*std::log10(std::abs(broad));
            std::cout<<ch<<','<<bins[j]<<','<<broadDb<<','<<std::arg(broad)*180/pi<<','<<db<<','<<angle<<'\n';
            check(std::abs(broadDb+12)<.01 && std::abs(std::arg(broad))<.0001,"unexpected full-band response");
            if (bins[j]==500) check(std::abs(db+12)<.02 && std::abs(angle)<.05,"centre cut");
            else if (bins[j]==50 || bins[j]==8000) check(std::abs(db)<.1 && std::abs(angle)<6,"far-band change");
            else check(db<-2 && db>-7 && std::abs(angle)<40,"shoulder response");
            const auto diff=focused/(band[1-ch].amplitude[j]/dry[1-ch].amplitude[j]);
            check(std::abs(diff-Phasor(1,0))<.00001,"stereo mismatch");
        }
        std::cout<<"Residual dBr dry/full/band/left-only key "<<dry[ch].residual()<<' '
                 <<full[ch].residual()<<' '<<band[ch].residual()<<' '<<one[ch].residual()<<'\n';
        check(band[ch].residual()<-90 && one[ch].residual()<-45,"unexpected modulation products");
    }
    for (unsigned key : {0u,50u,8000u}) {
        const auto far=measure(DuckMode::mid500,Signal(key));
        double maxChange=0;
        for (unsigned ch=0; ch<2; ++ch)
            for (unsigned j=0; j<std::size(bins); ++j)
                maxChange=std::max(maxChange,std::abs(20*std::log10(std::abs(far[ch].amplitude[j]/dry[ch].amplitude[j]))));
        std::cout<<"Key "<<key<<" Hz, max change dB "<<maxChange<<'\n';
        check(maxChange<.05,"out-of-band key drove EQ");
    }
}

void distortion() {
    Signal silent(500);
    silent.music={};
    measure(DuckMode::mid500,silent);
    // A single-sided sinusoidal key exercises gain modulation near its
    // zero crossings. Measure both channels, including the unkeyed side.
    for (unsigned j : {0u,2u,4u}) {
        const auto tone=bins[j];
        for (auto mode : {DuckMode::off,DuckMode::full,DuckMode::mid500}) {
            const auto result=measure(mode,Signal(500,true,tone));
            double worst=-160, other=-160;
            for (const auto& channel:result) {
                double distortion=0;
                for (auto h:channel.harmonics) distortion+=std::norm(h);
                const double fundamental=std::norm(channel.amplitude[j]);
                check(fundamental>1e-6,"missing fundamental");
                worst=std::max(worst,10*std::log10(std::max(1e-16,distortion/fundamental)));
                other=std::max(other,10*std::log10(std::max(1e-16,2*channel.energy/fundamental-1)));
            }
            check(worst<-45 && other<-40,"excess single-tone distortion or sidebands");
            std::cout<<"Single "<<tone<<" mode "<<int(mode)<<" THD dBc "<<worst<<" remainder dBc "<<other<<'\n';
        }
    }
}

void muteRecovery() {
    auto mixer=std::make_unique<Mixer>();
    Matrix mix;
    mix.inputs=5;
    mix.outputs=4;
    mix.sends[0][2]={1,0};
    mix.sends[2][2]={1,0}; // Keep a second, silent key open across mute.
    mix.sends[4][2]={0,1};
    mixer->apply(mix);
    MusicDuck duck(3,DuckMode::mid500);
    Block key{}, quiet{}, music{}, output{};
    for (unsigned k=0;k<period;++k) {
        key[k].l=float(.72*std::cos(2*pi*500*k/rate+.4));
        music[k].r=float(.2*std::cos(2*pi*500*k/rate));
    }
    double start=1, previous=0, recovered=0, error=0;
    for (unsigned n=0;n<180;++n) {
        if (n==40 || n==45) {
            mix.sends[0][2]=n==40 ? Frame{} : Frame{1,0};
            mixer->apply(mix);
        }
        mixer->capture(0,n<45 ? key : quiet);
        mixer->capture(2,quiet);
        mixer->capture(4,music);
        check(mixer->renderDucked(2,output,duck),"mute test");
        const double gain=output.back().r/music.back().r;
        if (n==39) {
            start=gain;
            check(start<.35,"weak pressure before mute");
        }
        if (n>=40) {
            for (auto s : output) check(s.l==0,"key bled through mute");
            const double expected=1-(1-start)*std::exp(-double(n-39)/18);
            error=std::max(error,std::abs(gain-expected));
            check(gain>=previous-1e-6,"key history revived on reopen");
            if (!recovered && gain>=std::pow(10.,-.1/20)) recovered=(n-39)*10;
            previous=gain;
        }
    }
    std::cout<<"Mute recovery within 0.1 dB at "<<recovered<<" ms, max gain error "<<error<<'\n';
    check(error<.00001 && recovered>=700 && recovered<=800,"recovery fit");

    // Clear the player filter on hard mute. Reopening onto zeros cannot
    // revive its IIR tail, even with the other trigger fully driven.
    for (unsigned n=0;n<9;++n) {
        if (n<2) {
            mix.sends[4][2]=n==0 ? Frame{} : Frame{0,1};
            mixer->apply(mix);
        }
        mixer->capture(0,quiet);
        mixer->capture(2,key);
        mixer->capture(4,quiet);
        check(mixer->renderDucked(2,output,duck),"muted player");
        for (auto s: output) check(s.r==0,"player tail after hard mute");
    }
    check(!mixer->readMeters().resyncs,"recovery FIFO");
}
} // namespace

int main() {
    try {
        std::cout<<std::fixed<<std::setprecision(8);
        spectrum();
        distortion();
        muteRecovery();
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
