// SPDX-License-Identifier: AGPL-3.0-only
#include "recorder.hpp"
#include <cstring>

namespace fw {
namespace {
using namespace std::chrono_literals;
using Bytes = std::uint8_t;
constexpr std::uint64_t slotMask = 7, ready = 8, copying = 16;
// Recorded audio must not linger in freed memory. Volatile writes cannot be elided.
template<class T>
void wipe(T& storage) noexcept {
    static_assert(std::is_trivially_copyable_v<T>);
    auto* bytes = reinterpret_cast<volatile unsigned char*>(&storage);
    for (std::size_t i = 0; i < sizeof(T); ++i) bytes[i] = 0;
}
constexpr unsigned frameBytes = 6;
constexpr unsigned batch = 2048;
static_assert(maxOutputs <= slotMask + 1 && rate == 48000);
static_assert(std::atomic<std::uint64_t>::is_always_lock_free &&
              std::atomic<unsigned>::is_always_lock_free && std::atomic<RecordError>::is_always_lock_free);

// PCM24 stereo. The canonical 44-byte header contains no filenames, aliases,
// device identifiers, wall clock, author or other identifying metadata.
std::array<Bytes, 44> wav(unsigned frames) noexcept {
    std::array<Bytes, 44> h{};
    auto word = [&](int at, unsigned number) {
        for (int i = 0; i < 4; ++i) h[at + i] = static_cast<Bytes>(number >> (8 * i));
    };
    std::memcpy(h.data(), "RIFF", 4);
    word(4, 36 + frames * frameBytes);
    std::memcpy(h.data() + 8, "WAVEfmt ", 8);
    word(16, 16);
    h[20] = 1; // PCM
    h[22] = 2;
    word(24, rate);
    word(28, rate * frameBytes);
    h[32] = frameBytes;
    h[34] = 24;
    std::memcpy(h.data() + 36, "data", 4);
    word(40, frames * frameBytes);
    return h;
}

void pack(Bytes* out, float sample) noexcept {
    const float sane = std::isfinite(sample) ? std::clamp(sample, -1.f, 1.f) : 0.f;
    const auto value = static_cast<unsigned>(std::min(8388607L, std::lround(sane * 8388608.f)));
    out[0] = static_cast<Bytes>(value);
    out[1] = static_cast<Bytes>(value >> 8);
    out[2] = static_cast<Bytes>(value >> 16);
}
} // namespace

struct Recorder::Queue {
    std::atomic<unsigned> produced{0};
    std::array<Frame, capacity> data{};
    std::atomic<unsigned> consumed{0};
    ~Queue() { wipe(data); }
};

Recorder::Recorder(unsigned frameLimit) : limit(std::min(frameLimit, maxFrames)) {}
Recorder::~Recorder() {
    stop();
    if (writer.joinable()) {
        // Give a healthy disk time to drain. Ask the platform to cancel a hung
        // synchronous request before joining. Never detach a writer that still
        // owns the queue or a file handle.
        std::unique_lock lock(exitMutex);
        while (!exit.wait_for(lock, abort.load() ? 1s : 5s, [&] { return finished; })) interrupt();
        lock.unlock();
        writer.join();
    }
}

void Recorder::interrupt() noexcept {
    // Cancellation is best effort. A driver can ignore it or be inside close.
    // Do not start another append or flush after the shutdown deadline.
    fail(RecordError::interrupted);
    abort = true;
    if (cancel) cancel(writer.native_handle());
}

bool Recorder::start(unsigned slot, std::unique_ptr<RecordSink> sink) noexcept {
    if (!sink || slot >= maxOutputs || writer.joinable() || serial == (UINT64_MAX >> 5)) return false;
    const auto token = (++serial << 5) | slot;
    try {
        queue = std::make_unique<Queue>();
        cancelAt = {};
        cancel = sink->canceller();
        finished = false;
        abort = false;
        sink->abort = &abort;
        written = 0;
        error = RecordError::none;
        phase = RecordPhase::opening;
        gate = token;
        writer = std::thread(&Recorder::write, this, std::move(sink), token);
        return true;
    } catch (...) {
        gate = 0;
        queue.reset();
        written = 0;
        error = RecordError::unavailable;
        phase = RecordPhase::failed;
        return false;
    }
}

RecordStatus Recorder::poll() noexcept {
    auto state = phase.load();
    if ((state == RecordPhase::saved || state == RecordPhase::cancelled || state == RecordPhase::failed) &&
        writer.joinable()) writer.join();
    if ((state == RecordPhase::opening || state == RecordPhase::recording) && gate.load() <= copying) {
        state = RecordPhase::finishing;
        const auto now = Clock::now();
        if (cancelAt == Clock::time_point{}) cancelAt = now + 5s;
        else if (now >= cancelAt) {
            interrupt();
            cancelAt = now + 1s;
        }
    }
    return {state, error.load(), written.load()};
}

void Recorder::fail(RecordError reason) noexcept {
    auto first = RecordError::none;
    error.compare_exchange_strong(first, reason);
}

void Recorder::stop(RecordError reason) noexcept {
    if (gate.load() <= copying) return;
    if (reason != RecordError::none) fail(reason);
    gate.fetch_and(copying);
}

void Recorder::disconnect(unsigned lostOutputs) noexcept {
    // The destination is known before the writer grants its first ticket.
    const auto token = gate.load(std::memory_order_acquire);
    if (token > copying && (lostOutputs & (1u << (token & slotMask))))
        stop(RecordError::interrupted);
}

Recorder::Ticket Recorder::ticket() const noexcept {
    const auto token = gate.load(std::memory_order_acquire);
    return token & ready ? Ticket{token, static_cast<unsigned>(token & slotMask)} : Ticket{};
}

void Recorder::push(Ticket take, unsigned slot, std::span<const Frame> block) noexcept {
    auto token = take.token;
    if (!(token & ready) || (token & slotMask) != slot || block.empty()) return;
    // A stop/restart during render invalidates the entire block, including
    // when the next take uses exactly the same output.
    if (!gate.compare_exchange_strong(token, token | copying)) return;
    auto& q = *queue;
    const auto head = q.produced.load(std::memory_order_relaxed);
    const auto tail = q.consumed.load(std::memory_order_acquire);
    if (block.size() > limit - head || block.size() > capacity - (head - tail)) {
        fail(block.size() > limit - head ? RecordError::limit : RecordError::overflow);
        gate.store(0, std::memory_order_release);
        return;
    }
    const auto count = static_cast<unsigned>(block.size());
    const auto first = std::min(count, capacity - head % capacity);
    std::memcpy(q.data.data() + head % capacity, block.data(), first * sizeof(Frame));
    if (first < count) std::memcpy(q.data.data(), block.data() + first, (count - first) * sizeof(Frame));
    q.produced.store(head + count, std::memory_order_release);
    gate.fetch_and(~copying, std::memory_order_release);
}

void Recorder::write(std::unique_ptr<RecordSink> sink, std::uint64_t token) noexcept {
    auto& q = *queue;
    unsigned frames = 0;
    std::array<Bytes, batch * frameBytes> bytes{};
    const bool cancelled = gate.load() != token;
    const auto opened = cancelled ? RecordError::none : sink->open();
    if (opened != RecordError::none) { fail(opened); stop(); }
    if (!cancelled && opened == RecordError::none) {
        if (abort || !sink->append(wav(0))) { fail(RecordError::write); stop(); }
        if (gate.compare_exchange_strong(token, token | ready)) phase = RecordPhase::recording;
        for (;;) {
            // Observe closure first, then the published head. A final claimed
            // block may still be in flight even after the user pressed stop.
            const auto active = gate.load(std::memory_order_acquire);
            const auto available = q.produced.load(std::memory_order_acquire) - frames;
            if (!available) {
                if (!active) break;
                std::this_thread::sleep_for(4ms);
                continue;
            }
            const auto count = std::min(available, batch);
            for (unsigned i = 0; i < count; ++i) {
                const auto sample = q.data[(frames + i) % capacity];
                pack(bytes.data() + frameBytes * i, sample.l);
                pack(bytes.data() + frameBytes * i + 3, sample.r);
            }
            if (abort || !sink->append(std::span(bytes).first(count * frameBytes))) {
                fail(RecordError::write);
                stop();
                break;
            }
            frames += count;
            q.consumed.store(frames, std::memory_order_release);
            written.store(frames);
        }
        if (abort || !sink->seal(wav(frames), 44 + frames * frameBytes)) fail(RecordError::write);
        if (!frames) fail(RecordError::empty);
    }
    // A write error may have closed the queue while push() still owned it.
    while (gate.load(std::memory_order_acquire) & copying) std::this_thread::sleep_for(1ms);
    sink.reset();
    queue.reset();
    wipe(bytes);
    phase = error.load() != RecordError::none ? RecordPhase::failed :
        cancelled ? RecordPhase::cancelled : RecordPhase::saved;
    std::lock_guard lock(exitMutex);
    finished = true;
    exit.notify_all();
}
} // namespace fw
