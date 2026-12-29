// SPDX-License-Identifier: AGPL-3.0-only
#include "session.hpp"
#include <chrono>
#include <new>
#include <stdexcept>
#if defined(_M_X64) || defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace fw {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr unsigned maxBlock = 2048;
static_assert(period <= maxBlock);

// Decaying filters and echoes must not slow the worker with denormal numbers.
void flushDenormals() noexcept {
#if defined(_M_X64) || defined(__SSE__)
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
#elif defined(__aarch64__)
    std::uint64_t control;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(control));
    control |= std::uint64_t{1} << 24;
    __asm__ __volatile__("msr fpcr, %0" : : "r"(control));
#endif
}

struct Closer {
    Backend* backend;
    ~Closer() { if (backend) backend->close(); }
};

void merge(Meters& to, const Meters& from) {
    for (unsigned i = 0; i < maxInputs; ++i) accumulate(to.inputs[i], from.inputs[i]);
    for (unsigned i = 0; i < maxOutputs; ++i) {
        accumulate(to.outputs[i], from.outputs[i]);
        to.limited[i] |= from.limited[i];
    }
    auto& peaks=to.capture;
    if (peaks.selection!=from.capture.selection) peaks={from.capture.selection};
    if (from.capture.packet) {
        peaks.packet=true;
        accumulate(peaks.raw,from.capture.raw);
        accumulate(peaks.preGate,from.capture.preGate);
        accumulate(peaks.processed,from.capture.processed);
    }
    to.resyncs += from.resyncs;
}
} // namespace

Session::~Session() {
    recorder.stop();
    cancel();
    if (worker.joinable()) worker.join();
}

void Session::cancel() noexcept {
    {
        // Pair with the silent test's wait so a stop cannot fall between its check and sleep.
        std::lock_guard lock(mutex);
        quit = true;
        if (backend) backend->cancel();
    }
    wake.notify_all();
}

void Session::prepareAlignment(const Matrix& matrix) {
    for (unsigned j=0; j<matrix.outputs; ++j) {
        if (matrix.alignment[j].frames>maxSyncFrames) throw std::invalid_argument("Output delay");
        if (matrix.alignment[j].frames && !syncStorage[j]) syncStorage[j]=std::make_unique<SyncBank>();
    }
}

void Session::attachAlignment() noexcept {
    for (unsigned j=0; j<pending.outputs; ++j)
        pending.alignment[j].storage = pending.alignment[j].frames ? syncStorage[j].get() : nullptr;
}

void Session::start(const Patch& patch, const Matrix& matrix, bool probe) {
    if (worker.joinable() || recorder.pending() || !matrix.inputs || matrix.inputs > maxInputs ||
        !matrix.outputs || matrix.outputs > maxOutputs || (!probe && !create)) throw std::logic_error("Audio session state");
    prepareAlignment(matrix);
    backend = probe ? nullptr : create();
    if (!probe && !backend) throw std::runtime_error("Audio backend");
    quit = false;
    inspect(0);
    loadEpoch.store(0, std::memory_order_relaxed);
    recordable = 0;
    for (unsigned j = 0; j < matrix.outputs; ++j)
        if (probe || patch.outputs[j].kind == Kind::output) recordable |= 1u << j;
    report = {Phase::opening};
    requestedMeter.reset();
    meterChanged = false;
    changed = false;
    pending = matrix;
    attachAlignment();
    try {
        worker = std::thread(&Session::run, this, patch, probe);
    } catch (...) {
        backend.reset();
        report = {};
        throw;
    }
}
void Session::apply(const Matrix& matrix) {
    if (matrix.outputs>maxOutputs) throw std::invalid_argument("Output count");
    prepareAlignment(matrix);
    std::lock_guard lock(mutex);
    if (matrix.inputs != pending.inputs || matrix.outputs != pending.outputs) throw std::logic_error("Audio shape");
    pending.replace(matrix);
    attachAlignment();
    changed = true;
}
std::optional<Matrix> Session::rehearsalPlan() {
    // Snapshot gated sends, including temporary closures, from the effective
    // plan. Never borrow storage, delay lines or history from the live worker.
    std::lock_guard lock(mutex);
    if (backend || quit || report.phase != Phase::running || pending.inputs != 5 || pending.outputs != 4)
        return {};
    Matrix copy;
    copy.inputs = pending.inputs;
    copy.outputs = pending.outputs;
    copy.sends = pending.sends;
    copy.processing = pending.processing;
    copy.modes = pending.modes;
    copy.effects = pending.effects;
    return copy;
}
bool Session::measureProgramme(unsigned epoch) {
    // Allocate only on a local control request. A zero epoch disables the tap.
    std::unique_ptr<ProgrammeMeter> meter(epoch ? new(std::nothrow) ProgrammeMeter(epoch) : nullptr);
    std::lock_guard lock(mutex);
    if (backend || report.phase != Phase::running || pending.inputs != 5 || pending.outputs != 4)
        return false;
    requestedMeter = std::move(meter);
    meterChanged = true;
    report.programme = {};
    if (epoch && !requestedMeter) {
        // Keep the mix running even if this optional diagnostic cannot start.
        report.programme.epoch = epoch;
        report.programme.incomplete = true;
    }
    return true;
}
bool Session::startRecording(unsigned slot, std::unique_ptr<RecordSink> sink) {
    std::lock_guard lock(mutex);
    return report.phase == Phase::running && slot < maxOutputs && (recordable & (1u << slot)) &&
        recorder.start(slot, std::move(sink));
}
void Session::stop() {
    recorder.stop();
    cancel();
    std::lock_guard lock(mutex);
    if (report.phase == Phase::opening || report.phase == Phase::running) report.phase = Phase::closing;
}
void Session::measureLoad(bool enabled) noexcept {
    // Single writer on the host thread. A quick hide/show must discard the
    // interval straddling the gap, including any data waiting in report.
    const auto epoch = loadEpoch.load(std::memory_order_relaxed);
    if (bool(epoch & 1u) != enabled) loadEpoch.store(epoch + 1u, std::memory_order_relaxed);
}
Status Session::poll() {
    Status result;
    decltype(syncStorage) retired;
    {
        std::lock_guard lock(mutex);
        // changed clears only between render blocks when the worker has
        // taken the replacement. It never reads retired history thereafter.
        if (!changed) for (unsigned j=0; j<pending.outputs; ++j)
            if (!pending.alignment[j].frames && syncStorage[j]) retired[j]=std::move(syncStorage[j]);
        result = report;
        report.updated = false;
        report.meters = {};
    }
    if (result.meters.capture.selection != diagnostic.load(std::memory_order_relaxed)) result.meters.capture={};
    if (result.meters.load.epoch != loadEpoch.load(std::memory_order_relaxed)) result.meters.load = {};
    if (worker.joinable() && (result.phase == Phase::stopped || result.phase == Phase::failed)) {
        worker.join();
        // close() releases streams on the worker. Drop the owner-side buffers
        // and wake handles now too, even if Studio stays idle until exit.
        std::lock_guard lock(mutex);
        requestedMeter.reset();
        backend.reset();
        syncStorage = {};
        pending.alignment = {};
    }
    return result;
}

void Session::run(Patch patch, bool probe) noexcept {
    using Side = Backend::Side;
    Fault error = Fault::none, stage = Fault::init;
    std::uint32_t detail = 0;
    unsigned slot = 0;
    bool writing = false;
    try {
        flushDenormals();
        auto mixer = std::make_unique<Mixer>();
        Matrix setup;
        {
            std::lock_guard lock(mutex);
            setup = pending;
        }
        mixer->apply(setup);
        Probe source;
        std::unique_ptr<ProgrammeMeter> programme;
        Feed feed(*mixer, recorder);
        std::array<Frame, maxBlock> scratch{};
        unsigned buffer = 0;
        const auto inputs = [&](auto action) {
            writing = false;
            for (slot = 0; slot < setup.inputs; ++slot)
                if (patch.inputs[slot].kind != Kind::empty) action(patch.inputs[slot]);
        };
        const auto outputs = [&](auto action) {
            writing = true;
            for (slot = 0; slot < setup.outputs; ++slot)
                if (patch.outputs[slot].kind != Kind::empty) action(patch.outputs[slot]);
        };
        const Closer closer{backend.get()}; // Release streams before reporting the outcome.
        if (!probe) {
            backend->enter();
            const auto open = [&](const Device& device) {
                if (quit) throw Fault::none;
                stage = device.kind == Kind::app ? Fault::process : writing ? Fault::render : Fault::capture;
                buffer = std::max(buffer, backend->open(writing ? Side::output : Side::input, slot, device));
            };
            outputs(open);
            inputs(open);
            if (quit) throw Fault::none;
            stage = Fault::stream;
            const auto start = [&](const Device&) { backend->start(writing ? Side::output : Side::input, slot); };
            inputs(start);
            outputs(start);
        }
        {
            std::lock_guard lock(mutex);
            if (report.phase == Phase::opening) report.phase = Phase::running;
            report.buffer = probe ? period : buffer;
        }
        if (!probe) backend->ready();
        Matrix next; // Reuse fixed graph storage between control updates.
        auto lastPublication = Clock::now();
        auto lastTick = lastPublication;
        WorkerLoad load;
        for (;;) {
            if (probe) {
                std::unique_lock lock(mutex);
                wake.wait_for(lock, 10ms, [&] { return quit.load(); });
                if (meterChanged) {
                    meterChanged = false;
                    auto nextMeter = std::move(requestedMeter);
                    lock.unlock();
                    programme = std::move(nextMeter);
                }
            } else backend->wait(50);
            if (quit) break;
            const auto epoch = loadEpoch.load(std::memory_order_relaxed);
            const bool measure = (epoch & 1u) != 0;
            const auto began = measure ? Clock::now() : Clock::time_point{};
            bool update = false;
            {
                std::unique_lock lock(mutex, std::try_to_lock);
                if (lock && changed) {
                    next = pending;
                    pending.restart = {};
                    for (auto& alignment : pending.alignment) alignment.reset=false;
                    changed = false;
                    update = true;
                }
            }
            if (update) mixer->apply(next);
            mixer->inspect(diagnostic.load(std::memory_order_relaxed));
            if (probe) {
                const auto take = recorder.ticket();
                auto output = std::span(scratch).first(period);
                source.tick(*mixer, setup.inputs, setup.outputs, take.slot, output, programme.get());
                if (take.slot < setup.outputs) recorder.push(take, take.slot, output);
            } else {
                inputs([&](const Device&) { backend->read(slot, feed); });
                outputs([&](const Device&) { backend->write(slot, feed); });
            }
            const auto now = Clock::now();
            if (measure) {
                if (epoch == load.epoch) load.add(epoch, now - began, now - lastTick);
                else load = {{}, {}, epoch}; // Wait for a complete cycle.
                lastTick = now;
            }
            if (now - lastPublication >= 35ms) {
                std::unique_lock lock(mutex, std::try_to_lock);
                if (lock) {
                    const unsigned priorResyncs = report.meters.resyncs;
                    merge(report.meters, mixer->readMeters());
                    if (programme && !meterChanged) {
                        if (report.meters.resyncs != priorResyncs) programme->gap();
                        report.programme = programme->reading();
                    }
                    report.captured = feed.captured;
                    report.rendered = feed.rendered;
                    if (measure) {
                        report.meters.load.add(epoch, load.busy, load.elapsed);
                        load.busy = load.elapsed = {};
                    }
                    report.updated = true;
                    lastPublication = now;
                }
            }
        }
    } catch (Fault failure) { error = failure; }
      catch (const Failure& failure) {
        detail = failure.detail;
        error = failure.fault == Fault::none ? stage : failure.fault;
    } catch (...) { error = Fault::init; }
    if (quit) error = Fault::none;
    std::lock_guard lock(mutex);
    recorder.stop(error == Fault::none ? RecordError::none : RecordError::interrupted);
    report = {error == Fault::none ? Phase::stopped : Phase::failed, error};
    report.slot = slot;
    report.output = writing;
    report.detail = detail;
}
} // namespace fw
