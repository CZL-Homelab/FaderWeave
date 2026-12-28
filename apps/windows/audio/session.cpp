// SPDX-License-Identifier: AGPL-3.0-only
#include "devices.hpp"
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <avrt.h>
#include <cstring>
#include <wrl/implements.h>
#include <memory>
#include <stdexcept>
#include <xmmintrin.h>

namespace fw {
namespace session_detail {
using namespace Microsoft::WRL;
constexpr unsigned maxBlock = 2048;

struct Apartment {
    Apartment() { require(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
    ~Apartment() { CoUninitialize(); }
};

struct Priority {
    DWORD index = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
    ~Priority() { if (task) AvRevertMmThreadCharacteristics(task); }
};

class Activation final : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
        IActivateAudioInterfaceCompletionHandler, FtmBase> {
public:
    Handle ready{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    ComPtr<IAudioClient> client;
    HRESULT result = E_FAIL;
    AUDIOCLIENT_ACTIVATION_PARAMS config{};
    PROPVARIANT params{};

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) noexcept override {
        ComPtr<IUnknown> instance;
        HRESULT activation = E_FAIL;
        result = op->GetActivateResult(&activation, &instance);
        if (SUCCEEDED(result)) result = activation;
        if (SUCCEEDED(result)) result = instance ? instance.As(&client) : E_POINTER;
        SetEvent(ready.get());
        return S_OK;
    }
};

ComPtr<IAudioClient> processLoopback(DWORD pid, HANDLE quit) {
    auto callback = Make<Activation>();
    if (!callback || !callback->ready.get()) throw E_OUTOFMEMORY;
    callback->config.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    callback->config.ProcessLoopbackParams = {pid, PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE};
    callback->params.vt = VT_BLOB;
    callback->params.blob = {sizeof(callback->config), reinterpret_cast<BYTE*>(&callback->config)};
    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    require(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient),
        &callback->params, callback.Get(), &operation));
    HANDLE events[]{quit, callback->ready.get()};
    if (WaitForMultipleObjects(2, events, FALSE, 4500) != WAIT_OBJECT_0 + 1) throw Fault::process;
    require(callback->result);
    return callback->client;
}

struct Stream {
    Handle event, process;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    ComPtr<IAudioRenderClient> render;
    UINT32 capacity = 0;
    std::uint64_t frames = 0;
    ULONGLONG lastWrite = 0, lastRead = 0;
    bool started = false, received = false;
    ~Stream() { if (started) client->Stop(); }

    void setup(IMMDeviceEnumerator* catalog, const Device& source, HANDLE quit) {
        const bool app = source.kind == Kind::app;
        const bool loop = source.kind == Kind::loopback || app;
        if (app) {
            process = openApplication(source);
            client = processLoopback(source.pid, quit);
        } else {
            ComPtr<IMMDevice> device;
            ComPtr<IMMEndpoint> endpoint;
            EDataFlow flow{};
            require(catalog->GetDevice(source.endpoint.c_str(), &device));
            require(device.As(&endpoint));
            require(endpoint->GetDataFlow(&flow));
            if ((source.kind == Kind::input ? eCapture : eRender) != flow) throw Fault::device;
            require(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client));
        }
        event = Handle(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        if (!event.get()) throw E_OUTOFMEMORY;
        // Keep all three input classes in floating point. In particular,
        // requesting PCM16 on process loopback can quantize a silent mix.
        const WAVEFORMATEX format{
            WAVE_FORMAT_IEEE_FLOAT, 2, rate, rate * sizeof(Frame), sizeof(Frame), 32, 0
        };
        DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM;
        if (!app) flags |= AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (loop) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        if (source.kind == Kind::output) flags |= AUDCLNT_STREAMFLAGS_NOPERSIST;
        // Shared mode never takes exclusive device ownership. No default endpoint
        // fallback, no input gain changes, no per-session or master volume writes.
        require(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 300000, 0, &format, nullptr));
        require(client->SetEventHandle(event.get()));
        if (source.kind == Kind::output) {
            require(client->GetService(IID_PPV_ARGS(&render)));
            require(client->GetBufferSize(&capacity));
            if (!capacity || capacity > maxBlock) throw Fault::format;
            BYTE* data{};
            require(render->GetBuffer(capacity, &data));
            require(render->ReleaseBuffer(capacity, AUDCLNT_BUFFERFLAGS_SILENT));
        } else {
            require(client->GetService(IID_PPV_ARGS(&capture)));
        }
    }

    void start() {
        if (!client) return;
        if (process.get() && WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT) throw Fault::process;
        require(client->Start());
        started = true;
        lastWrite = GetTickCount64();
    }

    void read(Mixer& mixer, unsigned index, std::span<Frame> scratch) {
        if (!capture) return;
        if (process.get() && WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT) throw Fault::process;
        // Bound a bad driver's drain loop so other clocks and the stop event run.
        for (int packet = 0; packet < 12; ++packet) {
            UINT32 size = 0;
            require(capture->GetNextPacketSize(&size));
            if (!size) break;
            BYTE* data{};
            DWORD flags{};
            const auto hr = capture->GetBuffer(&data, &size, &flags, nullptr, nullptr);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) break;
            require(hr);
            // Loopback may stop producing packets in silence. A partially
            // primed FIFO must not replay the old tail on a later stream.
            const auto now = GetTickCount64();
            if (received && ((flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) || now - lastRead > 120))
                mixer.discontinuity(index);
            lastRead = now;
            received = true;
            if (size > Timeline::capacity) {
                capture->ReleaseBuffer(size);
                throw Fault::format;
            }
            for (UINT32 first = 0; first < size; first += maxBlock) {
                auto part = scratch.first(std::min<UINT32>(maxBlock, size - first));
                if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                    std::fill(part.begin(), part.end(), Frame{});
                } else {
                    std::memcpy(part.data(), data + sizeof(Frame) * first, part.size_bytes());
                }
                mixer.capture(index, part);
            }
            require(capture->ReleaseBuffer(size));
            frames += size;
        }
    }

    void write(Mixer& mixer, unsigned index, std::span<Frame> scratch, Recorder& recorder) {
        if (!render) return;
        UINT32 padding = 0;
        require(client->GetCurrentPadding(&padding));
        if (padding >= capacity) {
            if (GetTickCount64() - lastWrite > 2000) throw Fault::stalled;
            return;
        }
        const UINT32 size = capacity - padding;
        BYTE* data = nullptr;
        require(render->GetBuffer(size, &data));
        auto output = scratch.first(size);
        const auto take = recorder.ticket();
        mixer.render(index, output);
        recorder.push(take, index, output);
        std::memcpy(data, output.data(), output.size_bytes());
        require(render->ReleaseBuffer(size, 0));
        frames += size;
        lastWrite = GetTickCount64();
    }
};

Fault classify(HRESULT hr, Fault fallback) {
    switch (hr) {
    case AUDCLNT_E_DEVICE_IN_USE: return Fault::busy;
    case E_ACCESSDENIED: return Fault::permission;
    case AUDCLNT_E_DEVICE_INVALIDATED: case AUDCLNT_E_RESOURCES_INVALIDATED:
    case AUDCLNT_E_SERVICE_NOT_RUNNING: case E_NOTFOUND: return Fault::device;
    case AUDCLNT_E_UNSUPPORTED_FORMAT: return Fault::format;
    default: return fallback;
    }
}

void merge(Meters& to, const Meters& from) {
    for (unsigned i = 0; i < maxInputs; ++i) accumulate(to.inputs[i], from.inputs[i]);
    for (unsigned i = 0; i < maxOutputs; ++i) {
        accumulate(to.outputs[i], from.outputs[i]);
        to.limited[i] |= from.limited[i];
    }
    to.resyncs += from.resyncs;
}
} // namespace session_detail
using namespace session_detail;

Session::Session() {
    quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!quit) throw std::runtime_error("Audio stop event");
}
Session::~Session() {
    recorder.stop();
    SetEvent(quit);
    if (worker.joinable()) worker.join();
    CloseHandle(quit);
}

void Session::start(const Patch& patch, const Matrix& matrix, bool probe) {
    if (worker.joinable() || recorder.pending() || !matrix.inputs || matrix.inputs > maxInputs ||
        !matrix.outputs || matrix.outputs > maxOutputs) throw std::logic_error("Audio session state");
    ResetEvent(quit);
    recordable = 0;
    for (unsigned j = 0; j < matrix.outputs; ++j)
        if (probe || patch.outputs[j].kind == Kind::output) recordable |= 1u << j;
    report = {Phase::opening};
    changed = false;
    pending = matrix;
    worker = std::thread(&Session::run, this, patch, probe);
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
    SetEvent(quit);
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
    if (worker.joinable() && (result.phase == Phase::stopped || result.phase == Phase::failed)) worker.join();
    return result;
}

void Session::run(Patch patch, bool probe) noexcept {
    Fault error = Fault::none, stage = Fault::init;
    HRESULT detail = S_OK;
    unsigned slot = 0;
    bool writing = false;
    try {
        Apartment com;
        _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
        auto mixer = std::make_unique<Mixer>();
        Matrix setup;
        {
            std::lock_guard lock(mutex);
            setup = pending;
        }
        mixer->apply(setup);
        Probe source;
        std::array<Stream, maxInputs> ins;
        std::array<Stream, maxOutputs> outs;
        std::array<Frame, maxBlock> scratch{};
        std::array<HANDLE, 1 + maxInputs + maxOutputs> wake{quit};
        DWORD count = 1;
        unsigned buffer = 0;
        if (!probe) {
            const auto devices = enumerator();
            const auto attach = [&](Stream& stream, const Device& device) {
                if (device.kind == Kind::empty) return;
                if (WaitForSingleObject(quit, 0) == WAIT_OBJECT_0) throw Fault::none;
                stage = device.kind == Kind::app ? Fault::process : writing ? Fault::render : Fault::capture;
                stream.setup(devices.Get(), device, quit);
                wake[count++] = stream.event.get();
                buffer = std::max(buffer, stream.capacity);
            };
            writing = true;
            for (slot = 0; slot < setup.outputs; ++slot) attach(outs[slot], patch.outputs[slot]);
            writing = false;
            for (slot = 0; slot < setup.inputs; ++slot) attach(ins[slot], patch.inputs[slot]);
            if (WaitForSingleObject(quit, 0) == WAIT_OBJECT_0) throw Fault::none;
            stage = Fault::stream;
            for (slot = 0; slot < setup.inputs; ++slot) ins[slot].start();
            writing = true;
            for (slot = 0; slot < setup.outputs; ++slot) outs[slot].start();
        }
        {
            std::lock_guard lock(mutex);
            if (report.phase == Phase::opening) report.phase = Phase::running;
            report.buffer = probe ? period : buffer;
        }
        Priority priority;
        Matrix next; // Reuse fixed graph storage between control updates.
        auto lastPublication = GetTickCount64();
        for (;;) {
            const auto event = WaitForMultipleObjects(count, wake.data(), FALSE, probe ? 10 : 50);
            if (event == WAIT_OBJECT_0) break;
            if (event == WAIT_FAILED) throw Fault::stream;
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
                writing = false;
                for (slot = 0; slot < setup.inputs; ++slot) ins[slot].read(*mixer, slot, scratch);
                writing = true;
                for (slot = 0; slot < setup.outputs; ++slot) outs[slot].write(*mixer, slot, scratch, recorder);
            }
            const auto now = GetTickCount64();
            if (now - lastPublication >= 35) {
                std::unique_lock lock(mutex, std::try_to_lock);
                if (lock) {
                    merge(report.meters, mixer->readMeters());
                    report.captured = report.rendered = 0;
                    for (const auto& stream : ins) report.captured += stream.frames;
                    for (const auto& stream : outs) report.rendered += stream.frames;
                    report.updated = true;
                    lastPublication = now;
                }
            }
        }
    } catch (Fault failure) { error = failure; }
      catch (HRESULT hr) { detail = hr; error = classify(hr, stage); }
      catch (...) { error = Fault::init; }
    if (WaitForSingleObject(quit, 0) == WAIT_OBJECT_0) error = Fault::none;
    std::lock_guard lock(mutex);
    recorder.stop(error == Fault::none ? RecordError::none : RecordError::interrupted);
    report = {error == Fault::none ? Phase::stopped : Phase::failed, error};
    report.slot = slot;
    report.output = writing;
    report.detail = detail;
}
} // namespace fw
