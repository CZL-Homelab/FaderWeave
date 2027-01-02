// SPDX-License-Identifier: AGPL-3.0-only
#include "session.hpp"
#include <bit>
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
    for (unsigned i = 0; i < maxInputs; ++i) {
        // Compressor gain reduction is live state, not an accumulated peak:
        // the newest snapshot replaces the previous reading.
        to.compressorGain[i] = from.compressorGain[i];
        to.compressorLive[i] = from.compressorLive[i];
    }
    // FX compressor readings are live state too: newest snapshot wins.
    to.fxCompressor = from.fxCompressor;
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

void Session::prepareStorage(const Matrix& matrix) {
    for (unsigned j=0; j<matrix.outputs; ++j) {
        if (matrix.alignment[j].frames>maxSyncFrames) throw std::invalid_argument("Output delay");
        if (matrix.alignment[j].frames && !syncStorage[j]) syncStorage[j]=std::make_unique<SyncBank>();
    }
    branchStorage.prepare(matrix);
}

void Session::attachAlignment() noexcept {
    for (unsigned j=0; j<pending.outputs; ++j)
        pending.alignment[j].storage = pending.alignment[j].frames ? syncStorage[j].get() : nullptr;
}

void Session::start(const Patch& patch, const Matrix& matrix, bool probe) {
    if (recorder.pending() || !matrix.inputs || matrix.inputs > maxInputs ||
        !matrix.outputs || matrix.outputs > maxOutputs || (!probe && !create)) throw std::logic_error("Audio session state");
    if (worker.joinable()) {
        // stop() sets quit before the worker exits, so a joinable worker
        // with quit set is already finishing: join it here (the same cost
        // poll() pays at a terminal phase) instead of refusing a
        // stop-then-start sequence that never polled in between. A
        // joinable worker without quit is a live run and must not be
        // waited on from the control thread.
        if (!quit.load()) throw std::logic_error("Audio session state");
        worker.join();
    }
    prepareStorage(matrix);
    backend = probe ? nullptr : create();
    if (!probe && !backend) throw std::runtime_error("Audio backend");
    quit = false;
    inspect(0);
    loadEpoch.store(0, std::memory_order_relaxed);
    recordable = 0;
    for (unsigned j = 0; j < matrix.outputs; ++j)
        if (probe || patch.outputs[j].kind == Kind::output) recordable |= 1u << j;
    {
        std::lock_guard lock(mutex);
        issuedPlanSerial = 0;
        pendingPlanSerial = 0;
        appliedPlanSerial = 0;
        planSerialExhausted = false;
        report = {Phase::opening};
        replacing = false;
        request = {};
        requestedMeter.reset();
        meterChanged = false;
        changed = false;
        controlPending.store(false,std::memory_order_relaxed);
        pending = matrix;
        attachAlignment();
        if (const auto serial = nextPlanSerial(issuedPlanSerial, planSerialExhausted)) {
            issuedPlanSerial = serial;
            pendingPlanSerial = serial;
        }
    }
    try {
        worker = std::thread(&Session::run, this, patch, probe);
    } catch (...) {
        backend.reset();
        issuedPlanSerial = pendingPlanSerial = appliedPlanSerial = 0;
        planSerialExhausted = false;
        report = {};
        throw;
    }
}
Matrix Session::effectivePlan() {
    std::lock_guard lock(mutex);
    return pending;
}

std::uint64_t Session::apply(const Matrix& matrix) {
    if (matrix.inputs>maxInputs || matrix.outputs>maxOutputs) throw std::invalid_argument("Channel count");
    prepareStorage(matrix);
    std::lock_guard lock(mutex);
    if (matrix.inputs != pending.inputs || matrix.outputs != pending.outputs) throw std::logic_error("Audio shape");
    pending.replace(matrix);
    attachAlignment();
    // FX compressor readings are keyed by the previous plan's DSP slots.
    // Never expose them while the newer pending plan is still unapplied.
    report.meters.fxCompressor = {};
    changed = true;
    controlPending.store(true,std::memory_order_release);
    // The Matrix path above is unchanged: a late or closing apply still
    // lands in pending as before (the next start replaces it). Only a
    // clearly live run issues a receipt; closing/failed/stopped/late
    // requests return 0 and leave the terminal receipt alone.
    if (!quit && (report.phase == Phase::opening || report.phase == Phase::running)) {
        if (const auto serial = nextPlanSerial(issuedPlanSerial, planSerialExhausted)) {
            issuedPlanSerial = serial;
            pendingPlanSerial = serial;
            return serial;
        }
        // Exhausted: fail closed for the rest of this run. Both receipts
        // are unknown (0); the Matrix above still took effect, but an old
        // unpublished applied serial must not be backfilled later.
        pendingPlanSerial = 0;
        appliedPlanSerial = 0;
        return 0;
    }
    return 0;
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
bool Session::replace(unsigned ticket, bool output, unsigned slot, const Device& candidate) {
    std::lock_guard lock(mutex);
    if (!ticket || quit || report.phase != Phase::running || replacing || report.swapTicket ||
        !supportsSwap() || recorder.pending() || slot >= (output ? pending.outputs : pending.inputs) ||
        candidate.kind != (output ? Kind::output : Kind::input)) return false;
    request = {ticket,slot,output,candidate,Clock::now()+6s};
    replacing = true;
    wake.notify_one();
    return true;
}

bool Session::startRecording(unsigned slot, std::unique_ptr<RecordSink> sink) {
    std::lock_guard lock(mutex);
    return report.phase == Phase::running && !replacing && slot < maxOutputs && (recordable & (1u << slot)) &&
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
        result.planAccepted = pendingPlanSerial;
        result.planApplied = appliedPlanSerial;
        report.swapTicket = 0;
        report.swapFault = Fault::none;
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
        issuedPlanSerial = pendingPlanSerial = appliedPlanSerial = 0;
        planSerialExhausted = false;
        requestedMeter.reset();
        backend.reset();
        syncStorage = {};
        branchStorage = {};
        pending.alignment = {};
    }
    return result;
}

// Only an opt-in backend runs this exchange. The owner can block in the OS
// without stalling the pump. There is one request, one candidate and bounded
// retirement storage, with no allocation or destruction of ports on the pump.
struct Session::PortChanges {
    using Side = Backend::Side;
    using Ports = std::array<Backend::PortPtr, maxInputs+maxOutputs>;
    Session& session;
    Backend::Exchange* service;
    Mixer& mixer;
    std::array<unsigned,maxOutputs> sizes{};
    std::array<Kind,maxInputs+maxOutputs> kinds{};
    unsigned assigned = 0, silent = 0, detached = 0, returning = 0;
    Ports failed{}; // Pump only, until the next successful try-lock.

    // Mailboxes protected by the session mutex.
    Ports retired{};
    bool collect = false, deferred = false, ready = false, finished = false;
    Request change{};
    Backend::PortPtr standby;
    std::exception_ptr exception;
    PortChanges(Session& owner, Backend::Exchange* api, Mixer& mix)
        : session(owner), service(api), mixer(mix) {}

    static unsigned port(bool output, unsigned index) { return (output ? maxInputs : 0)+index; }

    void opened(bool output, unsigned index, Kind kind, unsigned capacity) noexcept {
        const auto p=port(output,index);
        kinds[p]=kind;
        assigned |= 1u<<p;
        if (output) sizes[index]=capacity;
    }

    // Called by the pump with the control lock already held.
    void boundary(unsigned& swappedOutput) noexcept {
        if (!service) return;
        auto& status = session.report;
        const bool loss = detached!=0;
        if (loss) {
            // Report every loss even if the owner is still opening a new port
            // and has not picked up the previous batch. Serialize admission
            // and interruption of a take under the same control lock.
            const auto lostOutputs = session.recordable & (detached >> maxInputs);
            if (lostOutputs) {
                session.recordable &= ~lostOutputs;
                session.recorder.disconnect(lostOutputs);
            }
            if (status.unavailable != silent) {
                status.unavailable = silent;
                status.buffer = *std::max_element(sizes.begin(),sizes.end());
            }
            // A slow open may own the first batch. Let its pickup re-arm
            // the pump once, instead of retrying the lock on every block.
            if (collect) { deferred=true; return; }
            for (unsigned p=0; p<failed.size(); ++p) if (detached & (1u<<p))
                retired[p].swap(failed[p]);
            detached = 0;
            collect = true;
        }
        if (!ready || session.quit || status.phase!=Phase::running) {
            if (loss) session.wake.notify_one();
            return;
        }
        const auto i = change.slot;
        const bool output = change.output;
        if (Clock::now() >= change.expires) status.swapFault = Fault::stalled;
        else {
            if (output) {
                sizes[i] = standby->capacity;
                status.buffer = *std::max_element(sizes.begin(),sizes.end());
                session.recordable |= 1u<<i;
            }
            // A published or partly accumulated bus peak can include the
            // previous input. Start a fresh interval for the new binding.
            status.meters = {};
            status.updated = false;
            mixer.readMeters();
            standby = service->exchange(output ? Side::output : Side::input,i,std::move(standby));
            // The output cursor must skip queued application frames too.
            // Leave that work to the pump after releasing the control lock.
            if (output) swappedOutput=i;
            else mixer.replacePort(i,false);
            silent &= ~(1u<<port(output,i));
            status.unavailable = silent;
        }
        status.swapTicket = change.ticket;
        ready = session.replacing = false;
        // A reconnect can have no old port to release.
        if (loss || standby) session.wake.notify_one();
    }

    // Visit only assigned, connected ports in capture-then-render order.
    // Keep the exception handler outside the normal per-port loop. On loss
    // resume at the next bit, never repeat an earlier capture or write.
    void transfer(unsigned remaining, Feed& feed, unsigned& errorSlot, bool& errorOutput) {
        unsigned p=0;
        // Only a fatal port error has a slot. A later wait failure belongs
        // to the backend as a whole, never to the last successful output.
        const auto locate = [&] {
            errorOutput=p>=maxInputs;
            errorSlot=errorOutput ? p-maxInputs : p;
        };
        while (remaining) {
            try {
                do {
                    p=std::countr_zero(remaining);
                    remaining &= remaining-1;
                    if (p>=maxInputs) session.backend->write(p-maxInputs,feed);
                    else session.backend->read(p,feed);
                } while (remaining);
                return;
            } catch (Fault fault) {
                if (!service || (kinds[p]!=Kind::input && kinds[p]!=Kind::output &&
                    !(kinds[p]==Kind::app && fault==Fault::process))) { locate(); throw; }
            } catch (const Failure&) {
                if (!service || (kinds[p]!=Kind::input && kinds[p]!=Kind::output)) { locate(); throw; }
            } catch (...) { locate(); throw; }
            const bool output=p>=maxInputs;
            const auto slot=output ? p-maxInputs : p;
            failed[p] = service->exchange(output ? Side::output : Side::input,slot,{});
            detached |= 1u<<p;
            session.controlPending.store(true,std::memory_order_relaxed);
            if (output) sizes[slot]=0;
            // Keep AppReturn draining after the old process exits.
            if (kinds[p]==Kind::app) {
                returning |= 1u<<p;
                feed.discontinuity(slot);
            } else {
                silent |= 1u<<p;
                if (output) mixer.disconnectOutput(slot);
                else mixer.replacePort(slot,false);
            }
        }
    }

    // Run on the original stream owner, including every service release.
    void serve() {
        Ports disposal;
        for (;;) {
            Backend::PortPtr previous;
            bool open = false, dispose = false;
            {
                std::unique_lock lock(session.mutex);
                session.wake.wait(lock,[&] {
                    return finished || collect || (!ready && (standby || session.request.ticket));
                });
                if (finished) return;
                if (collect) {
                    disposal.swap(retired);
                    dispose = true;
                    collect = false;
                    if (deferred) {
                        deferred = false;
                        session.controlPending.store(true,std::memory_order_release);
                    }
                }
                if (!ready) {
                    previous.swap(standby);
                    if (session.request.ticket && !session.quit) {
                        change = std::move(session.request);
                        session.request = {};
                        open = true;
                    }
                    if (session.quit) session.request = {};
                }
            }
            previous.reset();
            if (dispose) disposal = {};
            if (!open) continue;
            Backend::PortPtr candidate;
            Fault fault = Fault::none;
            try {
                if (Clock::now()>=change.expires || session.quit) throw Fault::stalled;
                candidate = service->prepare(change.candidate);
                if (!candidate) throw Fault::stream;
            } catch (Fault f) { fault = f==Fault::none ? Fault::stream : f; }
              catch (const Failure& f) { fault = f.fault==Fault::none ? Fault::stream : f.fault; }
              catch (...) { fault = Fault::init; }
            std::lock_guard lock(session.mutex);
            if (session.quit || finished) continue;
            if (fault==Fault::none) {
                standby.swap(candidate);
                ready = true;
                session.controlPending.store(true,std::memory_order_release);
            } else {
                session.report.swapTicket = change.ticket;
                session.report.swapFault = fault;
                session.replacing = false;
            }
        }
    }

    template<class Pump>
    void run(Pump pump, bool& pumpFailed) {
        if (!service) return pump();
        std::thread io([&] {
            try { flushDenormals(); pump(); }
            catch (...) { exception = std::current_exception(); }
            {
                std::lock_guard lock(session.mutex);
                finished = true;
                // Serialize the first failure with an explicit stop. A stop
                // during driver cleanup must not hide an earlier fault.
                pumpFailed = exception && !session.quit;
                if (pumpFailed) session.report.phase = Phase::closing;
            }
            // The owner may be inside prepare(), outside the condition wait.
            // Interrupt the backend directly without signalling a user stop.
            if (pumpFailed) session.backend->cancel();
            session.wake.notify_one();
            service->leavePump();
        });
        try { serve(); }
        catch (...) { session.cancel(); io.join(); throw; }
        io.join();
        if (exception) std::rethrow_exception(exception);
    }
};

void Session::run(Patch patch, bool probe) noexcept {
    using Side = Backend::Side;
    Fault error = Fault::none, stage = Fault::init;
    std::uint32_t detail = 0;
    unsigned slot = 0;
    bool writing = false, pumpFailed = false;
    try {
        flushDenormals();
        auto mixer = std::make_unique<Mixer>(&branchStorage);
        Matrix next; // Reuse startup storage for later control updates.
        std::uint64_t initialSerial = 0;
        {
            std::lock_guard lock(mutex);
            next = pending;
            initialSerial = pendingPlanSerial;
        }
        mixer->apply(next);
        {
            // First block, before any render: a blocking lock is fine.
            std::lock_guard lock(mutex);
            if (!planSerialExhausted && initialSerial > appliedPlanSerial) appliedPlanSerial = initialSerial;
        }
        Probe source;
        std::unique_ptr<ProgrammeMeter> programme;
        Feed feed(*mixer, recorder);
        std::array<Frame,period> scratch;
        unsigned buffer = 0;
        const auto inputs = [&](auto action) {
            writing = false;
            for (slot = 0; slot < next.inputs; ++slot)
                if (patch.inputs[slot].kind != Kind::empty) action(patch.inputs[slot]);
        };
        const auto outputs = [&](auto action) {
            writing = true;
            for (slot = 0; slot < next.outputs; ++slot)
                if (patch.outputs[slot].kind != Kind::empty) action(patch.outputs[slot]);
        };
        const Closer closer{backend.get()}; // Release streams before reporting the outcome.
        PortChanges ports{*this,backend ? backend->exchangeService() : nullptr,*mixer};
        if (!probe) {
            backend->enter();
            const auto open = [&](const Device& device) {
                if (quit) throw Fault::none;
                stage = device.kind == Kind::app ? Fault::process : writing ? Fault::render : Fault::capture;
                const auto capacity = backend->open(writing ? Side::output : Side::input, slot, device);
                ports.opened(writing,slot,device.kind,capacity);
                buffer = std::max(buffer,capacity);
            };
            outputs(open);
            inputs(open);
            if (quit) throw Fault::none;
            stage = Fault::stream;
            const auto start = [&](const Device&) { backend->start(writing ? Side::output : Side::input, slot); };
            inputs(start);
            outputs(start);
            patch = {}; // The pump needs only kinds and assigned bits.
        }
        {
            std::lock_guard lock(mutex);
            if (report.phase == Phase::opening) report.phase = Phase::running;
            report.buffer = probe ? period : buffer;
        }
        const auto process = [&] {
            if (!probe) backend->ready();
            auto lastPublication = Clock::now();
            auto lastTick = lastPublication;
            WorkerLoad load;
            std::uint64_t unpublishedApplied = 0; // Applied, awaiting a try-lock.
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
                if (unpublishedApplied) {
                    // Publication deferred by a failed try-lock below; retry
                    // on the next block, still without blocking the pump.
                    if (std::unique_lock lock(mutex, std::try_to_lock); lock) {
                        if (!planSerialExhausted && unpublishedApplied > appliedPlanSerial) appliedPlanSerial = unpublishedApplied;
                        unpublishedApplied = 0;
                    }
                }
                const auto epoch = loadEpoch.load(std::memory_order_relaxed);
                const bool measure = (epoch & 1u) != 0;
                const auto began = measure ? Clock::now() : Clock::time_point{};
                bool update = false;
                unsigned swappedOutput = maxOutputs;
                std::uint64_t takenSerial = 0;
                if (controlPending.load(std::memory_order_acquire)) {
                    std::unique_lock lock(mutex, std::try_to_lock);
                    if (lock) {
                        controlPending.store(false,std::memory_order_relaxed);
                        ports.boundary(swappedOutput);
                    }
                    if (lock && changed) {
                        next = pending;
                        takenSerial = pendingPlanSerial;
                        pending.restart = {};
                        for (auto& alignment : pending.alignment) alignment.reset=false;
                        changed = false;
                        update = true;
                    }
                }
                mixer->inspect(diagnostic.load(std::memory_order_relaxed));
                auto remaining = ports.assigned & ~ports.silent;
                if (update || swappedOutput!=maxOutputs) {
                    // Put the already published return queue on the old timeline.
                    // Only reset paths skip those frames. Other outputs keep their
                    // own cursors, and no input is read twice in this block.
                    const auto early = remaining & ports.returning;
                    if (early) {
                        ports.transfer(early,feed,slot,writing);
                        remaining &= ~early;
                    }
                    if (swappedOutput!=maxOutputs) mixer->replacePort(swappedOutput,true);
                    if (update) {
                        mixer->apply(next);
                        unpublishedApplied = takenSerial;
                        if (std::unique_lock lock(mutex, std::try_to_lock); lock) {
                            if (!planSerialExhausted && takenSerial > appliedPlanSerial) appliedPlanSerial = takenSerial;
                            unpublishedApplied = 0;
                        }
                    }
                }
                if (probe) {
                    const auto take = recorder.ticket();
                    auto output = std::span(scratch);
                    source.tick(*mixer, next.inputs, next.outputs, take.slot, output, programme.get());
                    if (take.slot < next.outputs) recorder.push(take, take.slot, output);
                } else ports.transfer(remaining,feed,slot,writing);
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
                        auto meters = mixer->readMeters();
                        // A newer plan may be waiting for the pump. Its slots
                        // need not match the just-rendered plan's readings.
                        if (changed) meters.fxCompressor = {};
                        merge(report.meters, meters);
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
        };
        ports.run(process,pumpFailed);
    } catch (Fault failure) { error = failure; }
      catch (const Failure& failure) {
        detail = failure.detail;
        error = failure.fault == Fault::none ? stage : failure.fault;
    } catch (...) { error = Fault::init; }
    std::lock_guard lock(mutex);
    issuedPlanSerial = pendingPlanSerial = appliedPlanSerial = 0;
    planSerialExhausted = false;
    if (quit && !pumpFailed) error = Fault::none;
    recorder.stop(error == Fault::none ? RecordError::none : RecordError::interrupted);
    Status terminal{error == Fault::none ? Phase::stopped : Phase::failed, error};
    terminal.slot = slot;
    terminal.output = writing;
    terminal.detail = detail;
    // The pump may have committed the port before the host's next poll.
    // Preserve that one unread outcome for pollSwap(), which runs before
    // the terminal engine event. A pending open has no result ticket.
    if (report.swapTicket) {
        terminal.swapTicket = report.swapTicket;
        terminal.swapFault = report.swapFault;
        terminal.buffer = report.buffer;
    }
    report = terminal;
}
} // namespace fw
