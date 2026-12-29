// SPDX-License-Identifier: AGPL-3.0-only
#include "ambience.hpp"
#include <new>

namespace fw::audition {
namespace {
constexpr unsigned columns = 4;
static_assert(maxOutputs >= 2*columns);
// These rows in columns 4..7 are unreachable from a 5x4 Interview request.
constexpr unsigned echoRow = fx::bus-1, earlyRow = fx::bus-2;
static_assert(earlyRow>=5 && sizeof(Ambience)<=4096);
static_assert(sizeof(Ambience)+sizeof(ShortConvolution)+sizeof(Reflection)*ShortConvolution::maxTaps<=48*1024);
bool open(Frame f) noexcept { return f.l>0 || f.r>0; }
bool validSends(const std::array<int,3>& sends) noexcept {
    return std::all_of(sends.begin(),sends.end(),[](int db){return db>=-60 && db<=0;});
}
} // namespace

bool Room::valid() const noexcept {
    return delayMs<=100 && decay<=80 && validSends(sends);
}

bool Echo::valid() const noexcept {
    return sameMs>=20 && sameMs<=500 && crossMs>=20 && crossMs<=500 &&
           sameFeedback<=45 && crossFeedback<=45 && validSends(sends);
}

bool Ambience::prepare(const Matrix& reference, Matrix& trial, unsigned listener, const Room& settings) noexcept {
    if (!settings.valid()) return false;
    fx::Draft chain;
    if (settings.delayMs && !chain.append(L"delay",0,0,std::array{double(settings.delayMs),0.,100.})) return false;
    return chain.append(L"reverb",settings.delayMs ? 1 : 0,0,std::array{double(settings.decay),55.,100.}) &&
           attach(reference,trial,listener,settings.sends,settings.pre,fx::bus,&chain);
}

bool Ambience::prepareEcho(const Matrix& reference, Matrix& trial, unsigned listener, const Echo& s) noexcept {
    if (!s.valid()) return false;
    // The same two lines as the insert. Add the dry path only in the mixer.
    fx::Draft chain;
    return chain.append(L"dualEcho",0,0,std::array{double(s.sameMs),double(s.crossMs),
                        double(s.sameFeedback),double(s.crossFeedback),100.}) &&
           attach(reference,trial,listener,s.sends,s.pre,echoRow,&chain);
}

bool Ambience::prepareEarly(const Matrix& reference, Matrix& trial, unsigned listener, const EarlyRoom& s) noexcept {
    invalidateResponse();
    if (destination || !validSends(s.sends)) return false;
    auto candidate=std::unique_ptr<ShortConvolution>(new (std::nothrow) ShortConvolution);
    if (!candidate || !candidate->load(earlyReflections()) ||
        !attach(reference,trial,listener,s.sends,s.pre,earlyRow,nullptr)) return false;
    convolution=std::move(candidate);
    return true;
}

void Ambience::invalidateResponse() noexcept {
    if (convolution) {
        convolution->invalidate();
        contributing=0;
        proof={};
    }
}

bool Ambience::attach(const Matrix& reference, Matrix& trial, unsigned listener, const std::array<int,3>& sends,
                      bool before, unsigned row, const fx::Draft* chain) noexcept {
    if (destination || !isolated(reference,listener) || !isolated(trial,listener)) return false;
    const auto out = listener-1;
    unsigned mask = 0;
    for (unsigned i=0; i<sends.size(); ++i) {
        const Frame original = reference.sends[i][out], after = trial.sends[i][out];
        if (sends[i]==-60 || !open(after)) continue;
        if (!open(original)) return false;
        // B changes only the linear send coefficient. Undo that change per
        // side, preserving the FIFO opening ramp, pan and upstream mutes.
        // Never attempt to undo a gate, delay or other insert.
        if (before && (!reference.effects.rack(i,out).empty() || !trial.effects.rack(i,out).empty()))
            return false;
        const float level = static_cast<float>(std::pow(10.,sends[i]/20.));
        const auto scale = [&](float a, float b) {
            if (!before) return level;
            if (!b) return a==0 ? 0.f : -1.f;
            return level*(a/b);
        };
        const Frame gain{scale(original.l,after.l),scale(original.r,after.r)};
        // The largest permitted fader difference is 72 dB.
        if (!(gain.l>=0 && gain.r>=0 && gain.l<=3982 && gain.r<=3982)) return false;
        scales[i] = gain;
        expected[i] = after;
        mask |= 1u<<i;
    }
    if (!mask || (chain && !trial.effects.attach(row,columns+out,*chain))) return false;
    const auto reserved = trial.effects.rack(row,columns+out);
    if (reserved.size()>nodes.size() || (!chain && !reserved.empty())) return false;
    size = static_cast<unsigned>(reserved.size());
    std::copy(reserved.begin(),reserved.end(),nodes.begin());
    destination = listener;
    delayFrames = trial.alignment[out].frames;
    pre = before;
    rackRow = row;
    proof.mask = mask;
    return true;
}

bool Ambience::begin(const Matrix& mix, unsigned output, std::size_t count, fx::Engine& engine) noexcept {
    if (!count || count>sum.size() || output>=columns || output+1!=destination ||
        !isolated(mix,destination)) return false;
    // A bad delay bank silences the dry tap. Its previous wet tail must
    // not escape either. A changed offset needs a fresh comparison.
    const auto& alignment = mix.alignment[output];
    if (alignment.frames!=delayFrames || !alignment.valid()) return false;
    const auto reserved = mix.effects.rack(rackRow,columns+output);
    if (reserved.size()!=size || (rackRow==earlyRow && (!convolution || !convolution->ready()))) return false;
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
                 (pre && !mix.effects.rack(i,output).empty())) return false;
    }
    std::fill_n(sum.begin(),count,Frame{});
    return true;
}

void Ambience::resetSource(unsigned i, fx::Engine& engine) noexcept {
    if (!(contributing & (1u<<i))) return;
    // A shared tail cannot be subtracted after the fact. Clear the whole
    // return before any fresh samples, including on a close/reopen in one tick.
    if (convolution) convolution->clearHistory();
    else engine.clear(rack());
    contributing &= ~(1u<<i);
    proof.truncated = true;
}

void Ambience::tap(unsigned i, std::span<const Frame> source) noexcept {
    if (!(proof.mask & (1u<<i))) return;
    contributing |= 1u<<i;
    for (std::size_t n=0; n<source.size(); ++n) sum[n].add(source[n],scales[i]);
}

bool Ambience::finish(fx::Engine& engine, std::span<Frame> output) noexcept {
    if (!contributing) return true;
    auto wet = std::span(sum).first(output.size());
    if (convolution) {
        if (!convolution->process(wet)) return false;
    } else engine.process(rack(),wet);
    for (std::size_t n=0; n<wet.size(); ++n) {
        proof.peak = std::max(proof.peak,std::max(std::abs(wet[n].l),std::abs(wet[n].r)));
        output[n].add(wet[n],{1,1});
    }
    return true;
}
} // namespace fw::audition
