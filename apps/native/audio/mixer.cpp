// SPDX-License-Identifier: AGPL-3.0-only
#include "mixer.hpp"
#include "ambience.hpp"
#include "programme.hpp"
#include <bit>
#include <cstring>
#include <numbers>
#if defined(_M_X64) || defined(__SSE2__)
#include <xmmintrin.h>
#endif

namespace fw {
namespace {
constexpr float ceiling = 0.89125094f; // -1 dBFS sample ceiling.
constexpr unsigned slew = rate / 200; // 5 ms for opening paths and gain changes.
constexpr bool open(Frame gain) noexcept { return gain.l > 0 || gain.r > 0; }
inline float clean(float x) noexcept {
    if (std::abs(x) <= 8) return x;
    return std::isfinite(x) ? std::clamp(x, -8.0f, 8.0f) : 0;
}
inline Frame clean(Frame s) noexcept { return {clean(s.l), clean(s.r)}; }
inline float ramp(float from, float to, float fraction) noexcept {
    return from + (to - from) * fraction;
}

#if defined(_M_X64) || defined(__SSE2__)
// Scan two stereo frames at a time up to (but excluding) the first pair
// needing sanitization or limiting. The scalar path handles both frames of
// that pair in their original order. The ring need not be SIMD-aligned.
template<bool copy>
std::size_t meterPairs(const Frame* src, std::size_t count, Frame& peak, Frame* dst=nullptr) noexcept {
    const auto sign=_mm_set1_ps(-0.0f);
    const auto limit=_mm_set1_ps(copy ? 8.0f : ceiling);
    auto maxima=_mm_setzero_ps();
    std::size_t n=0;
    for (;n+1<count;n+=2) {
        __m128 pair;
        std::memcpy(&pair,src+n,sizeof(pair));
        const auto magnitude=_mm_andnot_ps(sign,pair);
        // The ordered comparison rejects infinities and NaNs too.
        if (_mm_movemask_ps(_mm_cmple_ps(magnitude,limit))!=15) break;
        if constexpr (copy) std::memcpy(static_cast<void*>(dst+n),&pair,sizeof(pair));
        maxima=_mm_max_ps(maxima,magnitude);
    }
    const auto both=_mm_max_ps(maxima,_mm_movehl_ps(maxima,maxima));
    Frame stereo;
    std::memcpy(static_cast<void*>(&stereo),&both,sizeof(stereo));
    accumulate(peak,stereo);
    return n;
}
#endif

// One contiguous part of an integer-aligned, constant-gain send. Preserve
// input order per sample. Neither end of a ring segment needs SIMD alignment.
void addFrames(Frame* dst, const Frame* src, std::size_t count, Frame gain) noexcept {
    std::size_t k = 0;
#if defined(_M_X64) || defined(__SSE2__)
    const auto scale = _mm_set_ps(gain.r, gain.l, gain.r, gain.l);
    for (; k + 1 < count; k += 2) {
        __m128 a, b;
        std::memcpy(&a, src + k, sizeof(a));
        std::memcpy(&b, dst + k, sizeof(b));
        b = _mm_add_ps(b, _mm_mul_ps(a, scale));
        std::memcpy(static_cast<void*>(dst + k), &b, sizeof(b));
    }
#endif
    for (; k < count; ++k) dst[k].add(src[k], gain);
}
bool relocated(fx::Rack before, fx::Rack after) noexcept {
    // Retained racks can leave holes, so later addresses need not follow
    // the first node. This runs on plan changes, never per sample.
    return !after.empty() && !std::equal(before.begin(),before.end(),after.begin(),after.end(),
        [](const fx::Node& a,const fx::Node& b){ return a.slot==b.slot; });
}
} // namespace

Gate Gate::fromSettings(double thresholdDb, double attackMs, double holdMs,
                        double releaseMs, double dampingDb) noexcept {
    const auto level = [](double db) { return static_cast<float>(std::pow(10.0, db / 20.0)); };
    const auto coefficient = [](double ms) {
        return ms == 0 ? 1.0 : -std::expm1(-1000.0 / (rate * ms));
    };
    return {level(thresholdDb), level(dampingDb), coefficient(attackMs), coefficient(releaseMs),
            static_cast<unsigned>(std::lround(holdMs * rate / 1000.0)), true};
}

void Channel::configure(Processing next) noexcept {
    const bool remap = switches.mono != next.mono || switches.invert != next.invert;
    const bool gateChanged = switches.gate != next.gate;
    const bool gateEnabled = !switches.gate && next.gate;
    const bool detectorShape = switches.shape.usePeak != next.shape.usePeak;
    if (remap || switches.highPass != next.highPass) previous = high = {};
    if (remap) detector = 0;
    // A new gate run or a switch to the smoothed detector must not reopen
    // from the hidden detector history of a previous run. The gate keeps
    // its own smoothed state, so a compressor that stays active across the
    // edit can keep its running detector.
    else if (!next.compressor && (gateEnabled || detectorShape)) detector = 0;
    if (remap || gateChanged || detectorShape) gateDetector = 0;
    // A live gate shape edit keeps its running envelope and hold. A gate
    // bypass or remap starts again from the new closed level.
    if (remap || gateChanged) {
        envelope = next.shape.damping;
        hold = 0;
    }
    // A mono/invert remap restarts the detector path; do not carry an old
    // compressor envelope onto the remapped signal.
    if (remap || switches.compressor != next.compressor) gain = 1;
    switches = next;
}

bool Channel::sameState(const Channel& other) const noexcept {
    // Both channels always have the same configuration. Ignore inactive
    // envelope state that configure() will reset before the next use.
    return previous.l==other.previous.l && previous.r==other.previous.r &&
           high.l==other.high.l && high.r==other.high.r &&
           detector==other.detector && (!switches.compressor || gain==other.gain) &&
           (!switches.gate ||
            (gateDetector==other.gateDetector && envelope==other.envelope && hold==other.hold));
}

Frame Channel::process(Frame s, CapturePeaks* peaks) noexcept {
    s = clean(s);
    if (peaks) accumulate(peaks->raw,s);
    if (switches.mono) s.fold();
    if (switches.invert) s = {-s.l, -s.r};
    if (switches.highPass) {
        // One-pole DC and rumble cut with a corner near 80 Hz.
        high = { 0.989636f * (high.l + s.l - previous.l),
                 0.989636f * (high.r + s.r - previous.r) };
        previous = s;
        s = high;
    }
    if (peaks) accumulate(peaks->preGate,s);
    if (!switches.compressor && !switches.gate) {
        detector = 0;
        gateDetector = 0;
        return s;
    }
    const float peak = std::max(std::abs(s.l), std::abs(s.r));
    detector += (peak - detector) * (peak > detector ? 0.01036f : 0.00026f);
    if (switches.gate) {
        gateDetector += (peak - gateDetector) * (peak > gateDetector ? 0.01036f : 0.00026f);
        const auto& shape = switches.shape;
        const bool above = (shape.usePeak ? peak : gateDetector) > shape.threshold;
        if (!above && hold > shape.hold) hold = shape.hold;
        const bool pass = above || hold != 0;
        if (above) hold = shape.hold;
        else if (hold) --hold;
        const double target = pass ? 1.0 : shape.damping;
        envelope += (target - envelope) * (pass ? shape.attack : shape.release);
        s.l *= static_cast<float>(envelope);
        s.r *= static_cast<float>(envelope);
    }
    if (switches.compressor) {
        // Stereo-linked 3:1 compression above -18 dBFS, no make-up gain.
        constexpr float threshold = 0.12589254f;
        const float wanted = detector <= threshold ? 1.0f : std::pow(threshold / detector, 2.0f / 3.0f);
        gain += (wanted - gain) * (wanted < gain ? 0.00416f : 0.00021f);
        s.l *= gain;
        s.r *= gain;
    }
    return s;
}

void Timeline::read(Cursor& cursor, std::span<Frame> destination, Frame& current, Frame wanted,
                    unsigned& resyncs) const noexcept {
    if (destination.empty()) return;
    const double need = static_cast<double>(destination.size());
    // A device with long periods delivers that much at once. A shorter reserve
    // would be mistaken for a backlog and detuned. Allow for a resampled device
    // whose blocks differ by a frame.
    const double reserve = std::max<double>(target, need - 8);
    auto available = static_cast<double>(head) - cursor.at;
    // Do not replay a backlog after an output stalls or a device clock resets.
    if (available > need + reserve * 3 || available >= capacity - 1) {
        available = std::min<double>(reserve + need, capacity - 1);
        cursor.at = static_cast<double>(head) - available;
        cursor.primed = true;
        current = {};
        ++resyncs;
    }
    if (!cursor.primed) {
        if (available < need + reserve) return;
        cursor.primed = true;
    }
    // Correct small clock differences gradually. Do not chase the variation
    // caused by two devices waking on opposite sides of a packet boundary.
    const double delta = available - (need + reserve);
    const double excess = std::copysign(std::max(0.0, std::abs(delta) - period * 0.6), delta);
    const double step = 1.0 + std::clamp(excess / (rate * 2.0), -0.004, 0.004);
    const bool changing = current.l != wanted.l || current.r != wanted.r;
    // Synchronized, integer-aligned clocks need no interpolation. Keep the
    // lookahead frame required by the normal underrun check, even at 1:1.
    if (!changing && step == 1.0 && available > need && cursor.at == std::floor(cursor.at)) {
        const auto offset = static_cast<std::uint64_t>(cursor.at) % capacity;
        const auto first = std::min<std::size_t>(destination.size(), capacity - offset);
        addFrames(destination.data(), data.data() + offset, first, wanted);
        if (first < destination.size())
            addFrames(destination.data() + first, data.data(), destination.size() - first, wanted);
        cursor.at += need;
        return;
    }
    const auto length = static_cast<float>(std::min<std::size_t>(slew, destination.size()));
    const auto first = current;
    unsigned count = 0;
    for (auto& sample : destination) {
        auto n = static_cast<std::uint64_t>(cursor.at);
        if (n + 1 >= head) {
            // A silent loopback stream can legitimately stop producing packets.
            // Re-prime from fresh frames when it resumes.
            cursor.skip(head);
            current = {};
            ++resyncs;
            return;
        }
        const Frame a = data[n % capacity], b = data[(n + 1) % capacity];
        const float fraction = static_cast<float>(cursor.at - static_cast<double>(n));
        if (changing) {
            const float weight = std::min(1.0f, static_cast<float>(++count) / length);
            current = { ramp(first.l, wanted.l, weight), ramp(first.r, wanted.r, weight) };
        }
        sample.add({ ramp(a.l, b.l, fraction), ramp(a.r, b.r, fraction) }, current);
        cursor.at += step;
    }
    current = wanted;
}

void Matrix::replace(const Matrix& next) noexcept {
    auto updated = next.effects;
    updated.retainSlots(effects);
    modes = next.modes;
    std::array<bool, maxOutputs> busStructural{};
    for (unsigned j=0; j<outputs; ++j) {
        const auto before = effects.rack(fx::bus, j), after = updated.rack(fx::bus, j);
        busStructural[j] = fx::structural(before, after);
        if (busStructural[j]) restart.localBus[j] = 0;
        else restart.localBus[j] |= fx::localBypassChanges(before, after);
        restart.localBus[j] |= next.restart.localBus[j];
        const bool reset = alignment[j].reset || alignment[j].frames != next.alignment[j].frames;
        alignment[j] = next.alignment[j];
        alignment[j].reset |= reset;
    }
    for (unsigned i = 0; i < inputs; ++i) {
        processing[i] = next.processing[i];
        for (unsigned j = 0; j < outputs; ++j) {
            auto& flag = restart[i][j];
            const auto before = effects.rack(i, j), after = updated.rack(i, j);
            const bool structural = fx::structural(before, after);
            const auto local = fx::localBypassChanges(before, after);
            // A branch may close and reopen in two UI updates within a
            // single packet. Keep that privacy boundary separate from a
            // local wet/bypass boundary until consumed.
            flag.hard = flag.hard || next.restart[i][j].hard ||
                !open(next.sends[i][j]) || busStructural[j] || structural;
            flag.local |= local | next.restart[i][j].local;
            sends[i][j] = next.sends[i][j];
        }
    }
    effects = updated;
}

void InputBranches::prepare(const Matrix& matrix) {
    // Only the controller creates slots. Writes are to new slots only,
    // before handing the plan to the pump under the session mutex.
    for (unsigned i=0; i<matrix.inputs; ++i) {
        if (!matrix.processing[i].highPass) continue;
        unsigned connected=0;
        for (unsigned j=0; j<matrix.outputs; ++j)
            if (open(matrix.sends[i][j])) ++connected;
        for (unsigned n=1; n<connected; ++n) {
            auto& slot=histories[i][n-1];
            if (!slot) slot=std::make_unique<InputBranch>();
        }
    }
}

// All timelines have the same capture clock. Continuing sends keep both
// their cursor and their filter. Sends crossing the same boundary share
// one fresh filter. An output clock never advances another output's state.
void Mixer::separate(unsigned input, const Matrix& next, unsigned fresh) noexcept {
    auto& active=activeBranches[input];
    fresh &= ~missingOutputs;
    unsigned continuing=0;
    for (unsigned j=0;j<next.outputs;++j) {
        const unsigned bit=1u<<j;
        if (!((fresh|missingOutputs) & bit) && open(next.sends[input][j])) continuing|=bit;
        else paths[input][j].branch=nullptr;
    }
    unsigned primary=continuing;
    for (auto bits=active;bits;bits&=bits-1) {
        const auto index=std::countr_zero(bits);
        auto& branch=*branches->get(input,index);
        branch.destinations &= continuing;
        if (!branch.destinations) active &= ~(1u<<index);
        else {
            primary &= ~branch.destinations;
            branch.filter.configure(next.processing[input]);
        }
    }
    auto& filter=filters[input];
    if (!fresh || !filter.hasAudio()) return;
    // A continuing primary and the fresh group each own at least one
    // send. Thus one of the first connected-1 slots must be free. A
    // standalone renderer without storage can still cut the source.
    const auto index=std::countr_zero(~active);
    auto* slot=primary && branches ? branches->get(input,index) : nullptr;
    if (!slot) {
        filter.clearAudio();
        for (auto bits=active;bits;bits&=bits-1)
            branches->get(input,std::countr_zero(bits))->sharedAt=0;
        return;
    }
    auto& branch=*slot;
    active|=1u<<index;
    branch.filter=filter;
    branch.filter.clearAudio();
    branch.queue.head=sources[input].end();
    branch.destinations=fresh;
    branch.sharedAt=0;
    for (auto bits=fresh;bits;bits&=bits-1)
        paths[input][std::countr_zero(bits)].branch=&branch.queue;
}

void Mixer::captureBranches(unsigned input, std::span<const Frame> frames) noexcept {
    auto& active=activeBranches[input];
    for (auto bits=active;bits;bits&=bits-1) {
        const auto index=std::countr_zero(bits);
        auto& branch=*branches->get(input,index);
        for (auto sample:frames) branch.queue.put(branch.filter.process(sample));
        // Wait for an entire ring of identical samples. This also covers a
        // slow destination or a fractional cursor reading the previous frame.
        if (branch.sharedAt) {
            if (branch.queue.end()<branch.sharedAt) continue;
            for (auto mask=branch.destinations;mask;mask&=mask-1)
                paths[input][std::countr_zero(mask)].branch=nullptr;
            branch.destinations=0;
            active &= ~(1u<<index);
        } else if (branch.filter.sameState(filters[input])) {
            branch.sharedAt=branch.queue.end()+Timeline::capacity;
        }
    }
}

void Mixer::apply(const Matrix& next) noexcept {
    // A plan change clears only the readings whose rack is changed, reset or
    // relocated. Unaffected routes keep their live readings for the next
    // publication; renders repopulate replaced and newly active slots.
    if (next.inputs != mix.inputs || next.outputs != mix.outputs)
        meters.fxCompressor.fill({});
    std::array<bool, maxOutputs> resetBus{};
    std::array<bool, maxOutputs> finalBusLocal{};
    for (unsigned j = 0; j < next.outputs; ++j) {
        const auto before = mix.effects.rack(fx::bus, j), after = next.effects.rack(fx::bus, j);
        resetBus[j] = fx::structural(before, after);
        if (resetBus[j]) {
            effects.clear(before);
            clearFxCompressor(before);
            clearFxCompressor(after);
        }
        const auto local = fx::localBypassChanges(before, after);
        finalBusLocal[j] = !resetBus[j] && local != 0;
        const auto pending = resetBus[j] ? 0 : (local | next.restart.localBus[j]);
        if (pending) clearLocal(before, after, pending);
        if (relocated(before, after) || mix.modes[j] != next.modes[j]) {
            effects.clear(after);
            clearFxCompressor(after);
        }
    }
    auto clearBus = resetBus;
    for (unsigned i = 0; i < next.inputs; ++i) {
        filters[i].configure(next.processing[i]);
        unsigned fresh=0;
        for (unsigned j = 0; j < next.outputs; ++j) {
            auto& path = paths[i][j];
            const auto before = mix.effects.rack(i, j), after = next.effects.rack(i, j);
            const bool wasOpen = open(mix.sends[i][j]);
            if (next.alignment[j].reset || next.alignment[j].frames != mix.alignment[j].frames)
                path.clearDelay();
            const bool structural = fx::structural(before, after);
            const auto local = fx::localBypassChanges(before, after);
            const bool localOnly = !structural && local != 0;
            const bool hard = next.restart[i][j].hard;
            const bool legacyRestart = next.restart[i][j].local != 0 ||
                next.restart.localBus[j] != 0;
            // A local wet/bypass change must not cut the route path or reset
            // neighboring processors. Coalesced route restarts still flush.
            const bool ignoreRestart = localOnly || (finalBusLocal[j] && !structural);
            if (hard || !open(next.sends[i][j]) || !wasOpen || resetBus[j] || structural ||
                (legacyRestart && !ignoreRestart)) {
                path.gain = {};
                path.cursor.skip(sources[i].end());
                path.clearDelay();
                if (open(next.sends[i][j])) fresh|=1u<<j;
                if (fx::rewired(before, after)) {
                    effects.clear(before);
                    clearFxCompressor(before);
                }
                effects.clear(after);
                clearFxCompressor(after);
                // Do not keep flushing a shared return just because some
                // unrelated send on this bus was already closed.
                if (wasOpen) clearBus[j] = true;
            } else if (localOnly || next.restart[i][j].local != 0) {
                clearLocal(before, after, local | next.restart[i][j].local);
            } else if (relocated(before, after)) {
                effects.clear(after);
                clearFxCompressor(after);
            }
        }
        if (fresh || activeBranches[i]) separate(i,next,fresh);
    }
    for (unsigned j = 0; j < next.outputs; ++j)
        if (clearBus[j]) {
            effects.clear(next.effects.rack(fx::bus, j));
            clearFxCompressor(next.effects.rack(fx::bus, j));
        }
    mix = next;
}

void Mixer::discontinuity(unsigned input) noexcept {
    replacePort(input,false);
    ++meters.resyncs;
}

void Mixer::disconnectOutput(unsigned bus) noexcept {
    missingOutputs |= 1u<<bus;
    resetOutput(bus);
}

void Mixer::resetOutput(unsigned bus) noexcept {
    for (unsigned i=0; i<mix.inputs; ++i) {
        auto& path = paths[i][bus];
        path.cursor.skip(sources[i].end());
        path.gain = {};
        path.clearDelay();
        effects.clear(mix.effects.rack(i,bus));
        clearFxCompressor(mix.effects.rack(i,bus));
        if (open(mix.sends[i][bus])) separate(i,mix,1u<<bus);
    }
    effects.clear(mix.effects.rack(fx::bus,bus));
    clearFxCompressor(mix.effects.rack(fx::bus,bus));
    meters.outputs[bus] = {};
    meters.limited[bus] = false;
    limiter[bus] = 1;
}

void Mixer::replacePort(unsigned input, bool output) noexcept {
    if (output) {
        missingOutputs &= ~(1u<<input);
        resetOutput(input);
        return;
    }
    resetInput(input,true);
}

unsigned Mixer::tailFrames(unsigned input) const noexcept {
    unsigned tail=0;
    for (unsigned j=0;j<mix.outputs;++j) {
        if (!open(mix.sends[input][j])) continue;
        unsigned frames=0;
        for (const auto& node:mix.effects.rack(input,j)) {
            if (node.history==fx::maxDelays) continue;
            // Bound feedback decay for a finite source, including cascades.
            // Feedforward delays need at most a second per history slot.
            const bool feedback=(node.kind==fx::Kind::delay && node.echo.feedback>0) ||
                (node.kind==fx::Kind::dualEcho && (node.dual.sameFeedback>0 || node.dual.crossFeedback>0)) ||
                node.kind==fx::Kind::reverb || node.kind==fx::Kind::flanger;
            frames+=feedback ? 60*rate : rate;
        }
        tail=std::max(tail,frames);
    }
    return std::min(60*rate,tail);
}

void Mixer::recordFxCompressor(fx::Rack rack) noexcept {
    for (const auto& n : rack)
        if (n.kind == fx::Kind::compressor && n.slot < fx::maxNodes)
            meters.fxCompressor[n.slot] = effects.compressorReading(n.slot);
}

void Mixer::clearFxCompressor(fx::Rack rack) noexcept {
    for (const auto& n : rack)
        if (n.slot < fx::maxNodes) meters.fxCompressor[n.slot] = {};
}

void Mixer::clearLocal(fx::Rack before, fx::Rack after, std::uint16_t mask) noexcept {
    const auto count = std::min(before.size(), after.size());
    for (std::size_t k = 0; k < count && k < 16; ++k) {
        if (!(mask & (std::uint16_t{1} << k))) continue;
        const auto oldNode = std::span<const fx::Node>(&before[k], 1);
        const auto newNode = std::span<const fx::Node>(&after[k], 1);
        effects.clear(oldNode);
        clearFxCompressor(oldNode);
        effects.clear(newNode);
        clearFxCompressor(newNode);
    }
}

void Mixer::resetInput(unsigned input, bool clearBus) noexcept {
    meters.inputs[input] = {};
    // A reset clears the compressor reading with the rest of the channel
    // history, so a rebind or scene switch never reports a stale value.
    meters.compressorGain[input] = {};
    meters.compressorLive[input] = false;
    if ((meters.capture.selection & 15u)==input+1) meters.capture={meters.capture.selection};
    filters[input] = {};
    filters[input].configure(mix.processing[input]);
    for (auto bits=activeBranches[input];bits;bits&=bits-1)
        branches->get(input,std::countr_zero(bits))->destinations=0;
    activeBranches[input]=0;
    for (unsigned j = 0; j < mix.outputs; ++j) {
        auto& path = paths[input][j];
        path.branch=nullptr;
        path.gain = {};
        path.cursor.skip(sources[input].end());
        path.clearDelay();
        effects.clear(mix.effects.rack(input, j));
        clearFxCompressor(mix.effects.rack(input, j));
        if (clearBus && open(mix.sends[input][j])) {
            effects.clear(mix.effects.rack(fx::bus, j));
            clearFxCompressor(mix.effects.rack(fx::bus, j));
        }
    }
}

void Mixer::capture(unsigned input, std::span<const Frame> frames) noexcept {
    auto& filter = filters[input];
    const auto push = [&](Frame value) {
        accumulate(meters.inputs[input], value);
        sources[input].put(value);
    };
    auto& peaks = meters.capture;
    if ((peaks.selection & 15u)==input+1) {
        peaks.packet |= !frames.empty();
        for (auto frame : frames) {
            const auto value = filter.process(frame,&peaks);
            accumulate(peaks.processed,value);
            push(value);
        }
    } else if (filter.passthrough()) {
#if defined(_M_X64) || defined(__SSE2__)
        auto& fifo=sources[input];
        auto remaining=frames;
        while (!remaining.empty()) {
            const auto offset=fifo.head%Timeline::capacity;
            const auto count=std::min<std::size_t>(remaining.size(),Timeline::capacity-offset);
            const auto n=meterPairs<true>(remaining.data(),count,meters.inputs[input],fifo.data.data()+offset);
            fifo.head+=n;
            for (std::size_t k=n;k<count;++k) push(clean(remaining[k]));
            remaining=remaining.subspan(count);
        }
#else
        for (auto frame : frames) push(clean(frame));
#endif
    } else {
        for (auto frame : frames) push(filter.process(frame));
    }
    if (!frames.empty()) {
        // Record the read-only gain reduction of the block just processed:
        // the compressor's actual gain, never a peak estimate. An off or
        // silent input reports unavailable instead of a number.
        const bool on = filter.compressorEnabled();
        meters.compressorGain[input] = on ? filter.compressorGain() : 1.0f;
        meters.compressorLive[input] = on;
    }
    if (activeBranches[input]) captureBranches(input,frames);
}

void Mixer::Path::delay(const Alignment& setting, unsigned input, std::span<Frame> part) noexcept {
    const auto length = setting.frames;
    auto& history = (*setting.storage)[input];
    for (auto& sample : part) {
        // A reset changes two counters. No stale frame is read before a full
        // warm-up, and no buffer-sized clear can run on the render thread.
        const auto incoming=sample;
        if (filled<length) { sample={}; ++filled; }
        else sample=history[cursorSync];
        history[cursorSync]=incoming;
        if (++cursorSync==length) cursorSync=0;
    }
}

void Mixer::render(unsigned output, std::span<Frame> frames) noexcept {
    renderBlock<false>(output,frames,nullptr);
}

bool Mixer::renderDucked(unsigned output, std::span<Frame> frames, audition::MusicDuck& controller) noexcept {
    return renderPreview(output,frames,&controller,nullptr);
}

bool Mixer::renderPreview(unsigned output, std::span<Frame> frames, audition::MusicDuck* controller,
                          audition::Ambience* room, audition::Ambience* echo, audition::Ambience* early) noexcept {
    // Validate each kind in its reserved slot, then visit only active returns
    // inside the input loop. This state never enters the live render.
    std::array active{room,echo,early};
    unsigned count=0;
    bool ready=controller ? controller->begin(mix,output,frames.size()) : room || echo || early;
    for (unsigned i=0;ready && i<active.size();++i) {
        auto* wet=active[i];
        if (!wet) continue;
        ready=wet->rackRow==fx::bus-i && wet->begin(mix,output,frames.size(),effects);
        active[count++]=wet;
    }
    if (ready) {
        Preview controls{controller,std::span(active).first(count)};
        renderBlock<true>(output,frames,&controls);
        if (controls.valid) return true;
    }
    // A failed pass cannot resume with a stale impulse response or dry fallback.
    for (auto* wet : {room,echo,early}) if (wet) wet->invalidateResponse();
    std::fill(frames.begin(),frames.end(),Frame{});
    return false;
}

template<bool preview>
void Mixer::renderBlock(unsigned output, std::span<Frame> frames, Preview* controls) noexcept {
    std::fill(frames.begin(), frames.end(), Frame{});
    if (frames.empty() || (missingOutputs & (1u<<output))) return;
    const auto bus = mix.effects.rack(fx::bus, output);
    const auto& alignment = mix.alignment[output];
    // A broken delay bank invalidates the whole destination, including
    // wet history downstream of the delay. Resume only from fresh input.
    if (!alignment.valid()) {
        replacePort(output, true);
        ++meters.resyncs;
        if constexpr (preview) controls->valid = false;
        return;
    }
    bool connected = false;
    for (unsigned i = 0; i < mix.inputs; ++i) {
        auto& path = paths[i][output];
        auto wanted = mix.sends[i][output];
        if (open(wanted)) {
            connected = true;
            const auto send = mix.effects.rack(i, output);
            const auto& source = path.branch ? *path.branch : sources[i];
            if constexpr (!preview) {
                if (send.empty() && bus.empty() && !alignment.frames) {
                    source.read(path.cursor, frames, path.gain, wanted, meters.resyncs);
                    continue;
                }
            }
            // Read once at this output's clock and gain. Never add the dry
            // signal around a rack, including on underrun or invalid blocks.
            if (frames.size() > scratch.size()) {
                path.cursor.skip(sources[i].end());
                path.gain = {};
                path.clearDelay();
                effects.clear(send);
                effects.clear(bus);
                clearFxCompressor(send);
                clearFxCompressor(bus);
                ++meters.resyncs;
                continue;
            }
            auto part = std::span(scratch).first(frames.size());
            std::fill(part.begin(), part.end(), Frame{});
            const unsigned prior = meters.resyncs;
            const bool primed = preview && path.cursor.primed;
            source.read(path.cursor, part, path.gain, wanted, meters.resyncs);
            if constexpr (preview) {
                if (!primed || prior!=meters.resyncs)
                    for (auto* wet : controls->returns) wet->resetSource(i,effects);
            }
            if (prior != meters.resyncs) {
                path.clearDelay();
                effects.clear(send);
                effects.clear(bus);
                clearFxCompressor(send);
                clearFxCompressor(bus);
            }
            if (!path.cursor.primed) continue;
            if (!send.empty()) {
                effects.process(send, part);
                if constexpr (!preview) recordFxCompressor(send);
            }
            if (alignment.frames) path.delay(alignment,i,part);
            // Voice sends precede the player. The detector, wet return
            // and dry signal share the same post-insert, aligned samples.
            if constexpr (preview) {
                if (controls->controller) controls->controller->process(i,part);
                for (auto* wet : controls->returns) wet->tap(i,part);
            }
            for (std::size_t k = 0; k < part.size(); ++k) frames[k].add(part[k], {1, 1});
        }
    }
    if constexpr (preview) {
        for (auto* wet : controls->returns) if (!wet->finish(effects,frames)) {
            controls->valid=false;
            return;
        }
    }
    float& gain = limiter[output];
    // An empty bus is already silent. A recovering limiter must still advance.
    if (!connected && gain == 1) return;
    auto mode = mix.modes[output];
    if (!bus.empty()) {
        if (mode == BusMode::mono) for (auto& s : frames) s.fold();
        if (mode == BusMode::swap) for (auto& s : frames) std::swap(s.l, s.r);
        effects.process(bus, frames);
        if constexpr (!preview) recordFxCompressor(bus);
        mode = BusMode::stereo;
    }
    // At unity gain the limiter cannot change an in-range stereo sample.
    // Meter that prefix once, then resume the full limiter at the first peak.
    if (gain == 1 && mode == BusMode::stereo) {
        auto& peak = meters.outputs[output];
#if defined(_M_X64) || defined(__SSE2__)
        frames=frames.subspan(meterPairs<false>(frames.data(),frames.size(),peak));
#endif
        std::size_t prefix = 0;
        for (const auto s : frames) {
            if (std::max(std::abs(s.l), std::abs(s.r)) > ceiling) break;
            accumulate(peak, s);
            ++prefix;
        }
        frames = frames.subspan(prefix);
    }
    for (auto& s : frames) {
        if (mode == BusMode::mono) s.fold();
        else if (mode == BusMode::swap) std::swap(s.l, s.r);
        const float peak = std::max(std::abs(s.l), std::abs(s.r));
        const float wanted = peak > ceiling ? ceiling / peak : 1;
        gain = std::min(wanted, gain + (1 - gain) * 0.000208f);
        meters.limited[output] |= wanted < 1;
        s = { s.l * gain, s.r * gain };
        accumulate(meters.outputs[output], s);
    }
}

void Probe::feed(Mixer& mixer, unsigned inputs, std::span<Frame,period> block) noexcept {
    for (unsigned i = 0; i < inputs; ++i) {
        const double step = (213 + 83 * i) * 2 * std::numbers::pi / rate;
        for (unsigned n = 0; n < period; ++n) {
            const double t = static_cast<double>(clock + n) / rate;
            const float v = static_cast<float>(std::sin(phase[i]) * (0.12 + 0.10 * std::sin((3 + i) * t + 2 * i)));
            block[n] = {v, v * 0.8f};
            phase[i] += step;
            if (phase[i] >= 2 * std::numbers::pi) phase[i] -= 2 * std::numbers::pi;
        }
        mixer.capture(i, block);
    }
    clock += period;
}

void Probe::tick(Mixer& mixer, unsigned inputs, unsigned outputs, unsigned selected,
                 std::span<Frame> tap, ProgrammeMeter* programme) noexcept {
    const auto at = clock;
    std::array<Frame,period> block;
    feed(mixer,inputs,block);
    for (unsigned j = 0; j < outputs; ++j) {
        const auto rendered = j == selected && tap.size() == period ? tap : std::span<Frame>(block);
        mixer.render(j, rendered);
        if (programme && j == ProgrammeMeter::bus) programme->consume(rendered, at);
    }
}
} // namespace fw
