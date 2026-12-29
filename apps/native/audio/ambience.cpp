// SPDX-License-Identifier: AGPL-3.0-only
#include "ambience.hpp"

namespace fw::audition {
namespace {
constexpr unsigned columns = 4;
static_assert(maxOutputs >= 2*columns);
bool open(Frame f) noexcept { return f.l>0 || f.r>0; }
} // namespace

bool Room::valid() const noexcept {
    return delayMs<=100 && decay<=80 &&
        std::all_of(sends.begin(),sends.end(),[](int db){return db>=-60 && db<=0;});
}

bool Ambience::prepare(const Matrix& reference, Matrix& trial, unsigned listener, const Room& settings) noexcept {
    if (destination || !settings.valid() || !isolated(reference,listener) || !isolated(trial,listener)) return false;
    const auto out = listener-1;
    unsigned mask = 0;
    for (unsigned i=0; i<settings.sends.size(); ++i) {
        const Frame before = reference.sends[i][out], after = trial.sends[i][out];
        if (settings.sends[i]==-60 || !open(after)) continue;
        if (!open(before)) return false;
        // B changes only the linear send coefficient. Undo that change per
        // side, preserving the FIFO opening ramp, pan and upstream mutes.
        // Never attempt to undo a gate, delay or other insert.
        if (settings.pre && (!reference.effects.rack(i,out).empty() || !trial.effects.rack(i,out).empty()))
            return false;
        const float level = static_cast<float>(std::pow(10.,settings.sends[i]/20.));
        const auto scale = [&](float a, float b) {
            if (!settings.pre) return level;
            if (!b) return a==0 ? 0.f : -1.f;
            return level*(a/b);
        };
        const Frame gain{scale(before.l,after.l),scale(before.r,after.r)};
        // The largest permitted fader difference is 72 dB.
        if (!(gain.l>=0 && gain.r>=0 && gain.l<=3982 && gain.r<=3982)) return false;
        scales[i] = gain;
        expected[i] = after;
        mask |= 1u<<i;
    }
    if (!mask) return false;

    fx::Draft chain;
    if (settings.delayMs && !chain.append(L"delay",0,0,std::array{double(settings.delayMs),0.,100.})) return false;
    if (!chain.append(L"reverb",settings.delayMs ? 1 : 0,0,std::array{double(settings.decay),55.,100.}) ||
        !trial.effects.attach(fx::bus,columns+out,chain)) return false;
    const auto reserved = trial.effects.rack(fx::bus,columns+out);
    size = static_cast<unsigned>(reserved.size());
    std::copy(reserved.begin(),reserved.end(),nodes.begin());
    destination = listener;
    proof = {settings,mask};
    return true;
}

bool Ambience::begin(const Matrix& mix, unsigned output, std::size_t count, fx::Engine& engine) noexcept {
    if (!count || count>sum.size() || output>=columns || output+1!=destination ||
        !isolated(mix,destination)) return false;
    const auto reserved = mix.effects.rack(fx::bus,columns+output);
    if (reserved.size()!=size) return false;
    for (unsigned n=0; n<size; ++n)
        if (reserved[n].slot!=nodes[n].slot || reserved[n].history!=nodes[n].history ||
            reserved[n].kind!=nodes[n].kind) return false;
    if (owner && owner!=&engine) return false;
    if (!owner) {
        engine.clear(rack());
        owner = &engine;
    }
    for (unsigned i=0; i<expected.size(); ++i) {
        if (!(proof.mask & (1u<<i))) continue;
        const auto f = mix.sends[i][output];
        if (!open(f)) resetSource(i,engine);
        else if (f.l!=expected[i].l || f.r!=expected[i].r ||
                 (proof.settings.pre && !mix.effects.rack(i,output).empty())) return false;
    }
    std::fill_n(sum.begin(),count,Frame{});
    return true;
}

void Ambience::resetSource(unsigned i, fx::Engine& engine) noexcept {
    if (!(contributing & (1u<<i))) return;
    // A shared tail cannot be subtracted after the fact. Clear the whole
    // room before any fresh samples, including on a close/reopen in one tick.
    engine.clear(rack());
    contributing &= ~(1u<<i);
    proof.truncated = true;
}

void Ambience::tap(unsigned i, std::span<const Frame> source) noexcept {
    if (!(proof.mask & (1u<<i))) return;
    contributing |= 1u<<i;
    for (std::size_t n=0; n<source.size(); ++n) sum[n].add(source[n],scales[i]);
}

void Ambience::finish(fx::Engine& engine, std::span<Frame> output) noexcept {
    if (!contributing) return;
    auto wet = std::span(sum).first(output.size());
    engine.process(rack(),wet);
    for (std::size_t n=0; n<wet.size(); ++n) {
        proof.peak = std::max(proof.peak,std::max(std::abs(wet[n].l),std::abs(wet[n].r)));
        output[n].add(wet[n],{1,1});
    }
}
} // namespace fw::audition
