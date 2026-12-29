// SPDX-License-Identifier: AGPL-3.0-only
#include "audition.hpp"
#include "programme.hpp"
#include <limits>
#include <memory>

namespace fw::audition {
namespace {
constexpr unsigned preroll = 50; // 500 ms, shared by all three deterministic renders.

Problem measure(Clip& clip, bool adjusted, const std::atomic_bool& cancelled) {
    auto meter = std::make_unique<ProgrammeMeter>(1);
    const auto frames = std::span<const Frame>(clip.samples);
    for (std::size_t at = 0; at < frames.size(); at += period) {
        if (cancelled.load(std::memory_order_relaxed)) return Problem::cancelled;
        meter->consume(frames.subspan(at,period),at);
    }
    const auto& reading = meter->reading();
    if (reading.incomplete) return Problem::invalid;
    const auto peak = meter->finishPeak();
    if (!reading.integrated || !peak) return Problem::silent;
    (adjusted ? clip.matched : clip.original) = *reading.integrated;
    clip.peak = *peak;
    return Problem::none;
}

Problem synthesize(const Matrix& mix, unsigned output, Clip& clip, const std::atomic_bool& cancelled,
                   MusicDuck* duck = nullptr, Ambience* room = nullptr, Ambience* echo = nullptr,
                   Ambience* early = nullptr) {
    // A private generator, mixer, history and limiter per pass. The same seed
    // and frame range recreate the same excerpt even while Studio is edited.
    if (cancelled) return Problem::cancelled;
    auto mixer = std::make_unique<Mixer>();
    Probe source;
    mixer->apply(mix);
    std::array<Frame,period> block{};
    clip.samples.reserve(length + clip.latency);
    for (unsigned i = 0; i < preroll + length / period; ++i) {
        if (cancelled.load(std::memory_order_relaxed)) return Problem::cancelled;
        source.feed(*mixer,mix.inputs,block);
        if (duck || room || echo || early) {
            if (i==preroll) {
                if (duck) duck->beginMeasurement();
                if (room) room->beginMeasurement();
                if (echo) echo->beginMeasurement();
                if (early) early->beginMeasurement();
            }
            if (!mixer->renderPreview(output,block,duck,room,echo,early))
                return early ? Problem::noEarlyPath : Problem::invalid;
        } else mixer->render(output,block);
        if (i >= preroll) clip.samples.insert(clip.samples.end(),block.begin(),block.end());
    }
    return mixer->readMeters().resyncs ? Problem::invalid : Problem::none;
}

Problem protect(Clip& trial, const std::atomic_bool& cancelled) {
    ProgrammeLimiter limiter;
    limiter.enable(true);
    // Feed the locked excerpt, then drain the delay with zeros. match() removes
    // exactly the delay prefix before it measures or compares any samples.
    trial.samples.resize(length + limiter.delay());
    auto frames = std::span(trial.samples);
    while (!frames.empty()) {
        if (cancelled.load(std::memory_order_relaxed)) return Problem::cancelled;
        auto part = frames.first(std::min<std::size_t>(period,frames.size()));
        limiter.process(part);
        frames = frames.subspan(part.size());
    }
    if (limiter.inputPeak() <= 0) return Problem::silent;
    trial.programme->input = 20 * std::log10(double(limiter.inputPeak()));
    trial.programme->reduction = -20 * std::log10(double(limiter.minimumGain()));
    return Problem::none;
}
} // namespace

unsigned Submix::excluded() const noexcept {
    return excludedInputs(listener);
}

bool Submix::isolate(Matrix& copy) const noexcept {
    if (copy.inputs != levels.size() || copy.outputs != 4 || !listener || listener > copy.outputs ||
        (protect && listener != ProgrammeMeter::bus+1)) return false;
    const unsigned mask = excluded();
    for (unsigned i = 0; i < copy.inputs; ++i)
        if (mask & (1u<<i)) copy.sends[i][listener-1] = {};
    return true;
}

bool Submix::apply(Matrix& copy) const noexcept {
    const auto valid = [](double db) { return db >= -60 && db <= 12; };
    for (const auto& fader : levels)
        if (!valid(fader.master) || !valid(fader.target)) return false;
    if (!isolate(copy)) return false;
    for (unsigned i = 0; i < copy.inputs; ++i) {
        const auto [master,target] = levels[i];
        auto& send = copy.sends[i][listener-1];
        if (master <= -60 || target <= -60) send = {};
        else if (master != target) {
            const float ratio = static_cast<float>(std::pow(10.,(target-master)/20));
            send = {std::min(63.1f,send.l*ratio),std::min(63.1f,send.r*ratio)};
        }
    }
    return true;
}

bool Comparison::select(unsigned index) noexcept {
    if (problem != Problem::none || index >= clips.size()) return false;
    selected = index;
    return true;
}

std::span<const Frame> Comparison::bus() const noexcept {
    if (problem != Problem::none) return {};
    return clips[selected].samples;
}

Comparison match(Clips clips, const std::atomic_bool& cancelled) {
    if (cancelled) return Comparison(Problem::cancelled);
    // Drop each declared pipeline delay and take the common valid interval.
    // Current inserts have zero fixed latency. Preserve intentional delays.
    std::size_t common = length;
    for (const auto& clip : clips) {
        if (clip.latency > rate || clip.samples.size() > length + rate) return Comparison(Problem::invalid);
        if (clip.samples.size() <= clip.latency) return Comparison(Problem::shortClip);
        common = std::min(common,clip.samples.size() - clip.latency);
    }
    common -= common % (rate / 10);
    if (common < 4 * (rate / 10)) return Comparison(Problem::shortClip);

    double target = std::numeric_limits<double>::infinity();
    for (auto& clip : clips) {
        clip.samples.erase(clip.samples.begin(),clip.samples.begin()+clip.latency);
        clip.samples.resize(common);
        const auto error = measure(clip,false,cancelled);
        if (error != Problem::none) return Comparison(error);
        if (clip.programme) {
            clip.programme->output = clip.peak;
            if (!clip.latency) clip.programme->input = clip.peak;
            // An A/B trim must never hide a failed true-peak check.
            else if (clip.peak > ceiling) return Comparison(Problem::mismatch);
        }
        // Attenuate only. The hottest crest can lower the target for everyone.
        const double safe = clip.original + std::min(0.,ceiling - 0.1 - clip.peak);
        target = std::min(target,safe);
    }
    double low = std::numeric_limits<double>::infinity(), high = -low;
    for (auto& clip : clips) {
        clip.trim = target - clip.original;
        if (clip.trim == 0) {
            // The unmodified reference has already been measured, including its FIR tail.
            clip.matched = clip.original;
        } else {
            const auto gain = static_cast<float>(std::pow(10.,clip.trim / 20));
            for (auto& frame : clip.samples) {
                frame.l *= gain;
                frame.r *= gain;
            }
            // Gating can change after attenuation. Never report a predicted match.
            const auto error = measure(clip,true,cancelled);
            if (error != Problem::none) return Comparison(error);
        }
        if (clip.peak > ceiling || clip.trim > 0) return Comparison(Problem::mismatch);
        // Only an envelope leaves the native bus. Switching never scans PCM on the UI thread.
        const auto stride = common / clip.envelope.size();
        for (std::size_t i = 0; i < clip.envelope.size(); ++i) {
            Frame peak{};
            for (auto frame : std::span(clip.samples).subspan(i*stride,stride)) accumulate(peak,frame);
            clip.envelope[i] = static_cast<unsigned>(std::round(1000 * std::max(peak.l,peak.r)));
        }
        low = std::min(low,clip.matched);
        high = std::max(high,clip.matched);
    }
    if (high - low > tolerance) return Comparison(Problem::mismatch);
    return Comparison(std::move(clips));
}

Comparison render(const Matrix& snapshot, const fx::Draft& candidate, const std::atomic_bool& cancelled,
                  const std::optional<Submix>& submix) {
    if (snapshot.inputs != 5 || snapshot.outputs != 4) return Comparison(Problem::invalid);
    if (cancelled) return Comparison(Problem::cancelled);
    // Isolate BEFORE rendering any side, including Dry and A. Neither the
    // reference, its limiter, nor the loudness target can depend on self.
    Matrix reference = snapshot;
    // Output delay rings belong to the session worker. Keep all three
    // offline passes upstream even if a caller provides an aligned matrix.
    reference.alignment = {};
    if (submix && !submix->isolate(reference)) return Comparison(Problem::invalid);
    const unsigned output = submix ? submix->listener-1 : ProgrammeMeter::bus;
    Clips clips;
    Matrix dryPlan = reference;
    dryPlan.effects = {};
    if (!dryPlan.effects.copySends(reference.effects,output)) return Comparison(Problem::invalid);
    // Reject a missing music or voice path before allocating any PCM.
    Matrix alternate = submix ? reference : dryPlan;
    std::optional<MusicDuck> duck;
    std::optional<Ambience> room, echo, early;
    if (submix) {
        if (!submix->apply(alternate)) return Comparison(Problem::invalid);
        auto& stats = clips[2].programme.emplace();
        stats.listener = submix->listener;
        stats.excluded = submix->excluded();
        if (submix->protect) clips[2].latency = ProgrammeLimiter::latency;
        if (submix->duck!=DuckMode::off) {
            stats.voiceKeys = MusicDuck::voices(alternate,submix->listener);
            if (!stats.voiceKeys) return Comparison(Problem::noDuckPath);
            if (submix->duck==DuckMode::mid500) stats.duckHz = VoiceBand::hz;
            duck.emplace(submix->listener,submix->duck);
        }
        if (submix->room && !room.emplace().prepare(reference,alternate,submix->listener,*submix->room))
            return Comparison(Problem::noRoomPath);
        if (submix->echo && !echo.emplace().prepareEcho(reference,alternate,submix->listener,*submix->echo))
            return Comparison(Problem::noEchoPath);
        if (submix->early && !early.emplace().prepareEarly(reference,alternate,submix->listener,*submix->early))
            return Comparison(Problem::noEarlyPath);
    } else if (!alternate.effects.attach(fx::bus,output,candidate)) return Comparison(Problem::invalid);
    const auto dry = synthesize(dryPlan,output,clips[0],cancelled);
    if (dry != Problem::none) return Comparison(dry);
    if (reference.effects.rack(fx::bus,output).empty()) {
        // Without bus effects the current and dry renders are identical.
        clips[1].samples = clips[0].samples;
    } else {
        const auto current = synthesize(reference,output,clips[1],cancelled);
        if (current != Problem::none) return Comparison(current);
    }
    const auto trial = synthesize(alternate,output,clips[2],cancelled,duck ? &*duck : nullptr,
                                  room ? &*room : nullptr,echo ? &*echo : nullptr,early ? &*early : nullptr);
    if (trial != Problem::none) return Comparison(trial);
    if (duck) clips[2].programme->duckReduction = duck->reduction();
    if (room) clips[2].programme->room = WetResult<Room>{room->reading(),*submix->room};
    if (echo) clips[2].programme->echo = WetResult<Echo>{echo->reading(),*submix->echo};
    if (early) clips[2].programme->early = WetResult<EarlyRoom>{early->reading(),*submix->early};
    if (submix && submix->protect) {
        const auto error = protect(clips[2],cancelled);
        if (error != Problem::none) return Comparison(error);
    }
    return match(std::move(clips),cancelled);
}
} // namespace fw::audition
