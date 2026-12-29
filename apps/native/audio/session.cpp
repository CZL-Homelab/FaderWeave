// SPDX-License-Identifier: AGPL-3.0-only
#include "session.hpp"
#include <chrono>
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

void Session::start(const Patch& patch, const Matrix& matrix, bool probe) {
    if (worker.joinable() || recorder.pending() || !matrix.inputs || matrix.inputs > maxInputs ||
        !matrix.outputs || matrix.outputs > maxOutputs || (!probe && !create)) throw std::logic_error("Audio session state");
    backend = probe ? nullptr : create();
    if (!probe && !backend) throw std::runtime_error("Audio backend");
    quit = false;
    recordable = 0;
    for (unsigned j = 0; j < matrix.outputs; ++j)
        if (probe || patch.outputs[j].kind == Kind::output) recordable |= 1u << j;
    report = {Phase::opening};
    changed = false;
    pending = matrix;
    try {
        worker = std::thread(&Session::run, this, patch, probe);
    } catch (...) {
        backend.reset();
        report = {};
        throw;
    }
}
void Session::apply(const Matrix& matrix) {
    std::lock_guard lock(mutex);
    if (matrix.inputs != pending.inputs || matrix.outputs != pending.outputs) throw std::logic_error("Audio shape");
    pending.replace(matrix);
    changed = true;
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
Status Session::poll() {
    Status result;
    {
        std::lock_guard lock(mutex);
        result = report;
        report.updated = false;
        report.meters = {};
    }
    if (worker.joinable() && (result.phase == Phase::stopped || result.phase == Phase::failed)) {
        worker.join();
        // close() releases streams on the worker. Drop the owner-side buffers
        // and wake handles now too, even if Studio stays idle until exit.
        std::lock_guard lock(mutex);
        backend.reset();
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
        for (;;) {
            if (probe) {
                std::unique_lock lock(mutex);
                wake.wait_for(lock, 10ms, [&] { return quit.load(); });
            } else backend->wait(50);
            if (quit) break;
            bool update = false;
            {
                std::unique_lock lock(mutex, std::try_to_lock);
                if (lock && changed) {
                    next = pending;
                    pending.restart = {};
                    changed = false;
                    update = true;
                }
            }
            if (update) mixer->apply(next);
            if (probe) {
                const auto take = recorder.ticket();
                auto output = std::span(scratch).first(period);
                source.tick(*mixer, setup.inputs, setup.outputs, take.slot, output);
                if (take.slot < setup.outputs) recorder.push(take, take.slot, output);
            } else {
                inputs([&](const Device&) { backend->read(slot, feed); });
                outputs([&](const Device&) { backend->write(slot, feed); });
            }
            const auto now = Clock::now();
            if (now - lastPublication >= 35ms) {
                std::unique_lock lock(mutex, std::try_to_lock);
                if (lock) {
                    merge(report.meters, mixer->readMeters());
                    report.captured = feed.captured;
                    report.rendered = feed.rendered;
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
