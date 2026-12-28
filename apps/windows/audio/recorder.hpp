// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/mixer.hpp"
#include <windows.h>
#include <atomic>
#include <memory>
#include <thread>

namespace fw {

enum class RecordPhase { idle, selecting, opening, recording, finishing, saved, cancelled, failed };
enum class RecordError { none, unavailable, exists, destination, write, overflow, limit, interrupted, empty };
struct RecordStatus {
    RecordPhase phase = RecordPhase::idle;
    RecordError reason = RecordError::none;
    unsigned frames = 0; // Stereophonic frames successfully appended, at fw::rate.
};

// All sink calls, including destruction of an open file, belong to the writer.
// A failed append can leave partial bytes. Seal trims to the last complete batch.
class RecordSink {
    friend class Recorder;
    const std::atomic<bool>* abort = nullptr;
protected:
    bool interrupted() const noexcept { return abort && abort->load(); }
public:
    virtual ~RecordSink() = default;
    virtual RecordError open() noexcept = 0;
    virtual bool append(std::span<const std::uint8_t> bytes) noexcept = 0;
    virtual bool seal(std::span<const std::uint8_t> header, unsigned fileBytes) noexcept = 0;
};

struct RecordChoice {
    std::unique_ptr<RecordSink> sink;
    RecordError error = RecordError::none; // No sink and no error means user cancellation.
};

// Run on the foreground STA outside WebView callbacks. Revalidate the run and
// output after the modal dialog returns. Never pass a file path across the bridge.
RecordChoice reviewRecording(HWND owner, unsigned slot, bool probe, bool zh) noexcept;

class Recorder {
    struct Queue;
    std::unique_ptr<Queue> queue;
    std::thread writer;
    std::atomic<RecordPhase> phase{RecordPhase::idle};
    std::atomic<RecordError> error{RecordError::none};
    std::atomic<unsigned> written{0};
    std::atomic<bool> abort{false};
    ULONGLONG cancelAt = 0;
    // One non-reusable take token, a slot and the open/copy flags. Closing
    // invalidates the token but lets an in-flight copy publish its last block.
    std::atomic<std::uint64_t> gate{0};
    std::uint64_t serial = 0;
    void write(std::unique_ptr<RecordSink> sink, std::uint64_t token) noexcept;
    void fail(RecordError reason) noexcept;
    void interrupt() noexcept;
    const unsigned limit;
public:
    static constexpr unsigned capacity = 65536;
    static constexpr unsigned maxFrames = (UINT32_MAX - 44u) / 6u;
    explicit Recorder(unsigned frameLimit = maxFrames);
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    // Owner thread only. A take always needs a new, locally reviewed sink.
    bool start(unsigned slot, std::unique_ptr<RecordSink> sink) noexcept;
    RecordStatus poll() noexcept;
    // Stop is non-blocking on both the owner and audio threads.
    void stop(RecordError reason = RecordError::none) noexcept;
    bool pending() const noexcept { return writer.joinable(); }

    // Single audio producer. Take a ticket before rendering and publish after
    // the final limiter. A stale ticket cannot write to a subsequent take.
    struct Ticket { std::uint64_t token = 0; unsigned slot = maxOutputs; };
    Ticket ticket() const noexcept;
    void push(Ticket take, unsigned slot, std::span<const Frame> block) noexcept;
};

} // namespace fw
