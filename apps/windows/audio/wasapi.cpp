// SPDX-License-Identifier: AGPL-3.0-only
#include "devices.hpp"
#include "follow.hpp"
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <avrt.h>
#include <cstring>
#include <wrl/implements.h>
#include <memory>
#include <optional>
#include <stdexcept>

namespace fw {
namespace wasapi_detail {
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
    ULONGLONG lastWrite = 0, lastRead = 0;
    bool started = false, received = false;
    ~Stream() { close(); }
    void close() noexcept {
        if (started) client->Stop();
        started = false;
        render.Reset();
        capture.Reset();
        client.Reset();
    }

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

    template<class Sink>
    void read(Sink& feed, unsigned index, std::span<Frame> scratch) {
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
                feed.discontinuity(index);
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
                feed.capture(index, part);
            }
            require(capture->ReleaseBuffer(size));
        }
    }

    void write(Feed& feed, unsigned index, std::span<Frame> scratch) {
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
        feed.render(index, output);
        std::memcpy(data, output.data(), output.size_bytes());
        require(render->ReleaseBuffer(size, 0));
        lastWrite = GetTickCount64();
    }
};

Fault classify(HRESULT hr) {
    switch (hr) {
    case AUDCLNT_E_DEVICE_IN_USE: return Fault::busy;
    case E_ACCESSDENIED: return Fault::permission;
    case AUDCLNT_E_DEVICE_INVALIDATED: case AUDCLNT_E_RESOURCES_INVALIDATED:
    case AUDCLNT_E_SERVICE_NOT_RUNNING: case E_NOTFOUND: return Fault::device;
    case AUDCLNT_E_UNSUPPORTED_FORMAT: return Fault::format;
    default: return Fault::none; // Let the session name the stage.
    }
}

// Keep COM result codes inside this file.
template<class Action>
decltype(auto) guarded(Action action) {
    try { return action(); }
    catch (HRESULT hr) { throw Failure{classify(hr), static_cast<std::uint32_t>(hr)}; }
}

Catalog discoverApps() {
    Apartment com;
    return enumerateDevices();
}

void listenAgain(const Device& device, ReturnAudio& audio, void* stop) {
    Apartment com;
    Stream stream;
    stream.setup(nullptr,device,stop);
    if (audio.cancel || WaitForSingleObject(stop,0)!=WAIT_TIMEOUT) return;
    stream.start();
    audio.live = true;
    HANDLE events[]{stop,stream.event.get(),stream.process.get()};
    std::array<Frame,maxBlock> scratch{};
    while (!audio.cancel) {
        const auto result = WaitForMultipleObjects(3,events,FALSE,50);
        if (result == WAIT_TIMEOUT) continue;
        if (result != WAIT_OBJECT_0+1) break;
        try { stream.read(audio,0,scratch); }
        catch (Fault fault) { if (fault!=Fault::process) throw; break; }
    }
}

class Wasapi final : public Backend {
    Handle quit{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::optional<Apartment> com;
    ComPtr<IMMDeviceEnumerator> catalog;
    std::array<Stream, maxInputs> ins;
    std::array<Stream, maxOutputs> outs;
    std::array<Frame, maxBlock> scratch{};
    std::array<HANDLE, 1 + maxInputs + maxOutputs> wake{};
    DWORD count = 1;
    std::array<std::unique_ptr<AppReturn>,maxInputs> apps;
    unsigned appSources = 0;
    std::optional<Priority> priority;

    Stream& stream(Side side, unsigned slot) { return side == Side::output ? outs[slot] : ins[slot]; }
public:
    Wasapi() {
        if (!quit.get()) throw std::runtime_error("Audio stop event");
        wake[0] = quit.get();
    }
    void enter() override {
        guarded([&] {
            com.emplace();
            catalog = enumerator();
        });
    }
    unsigned open(Side side, unsigned slot, const Device& device) override {
        return guarded([&]() -> unsigned {
            auto& target = stream(side, slot);
            if (device.kind == Kind::app || device.kind == Kind::loopback) ++appSources;
            if (device.kind == Kind::app) apps[slot] = std::make_unique<AppReturn>(device,discoverApps,listenAgain,quit.get());
            target.setup(catalog.Get(), device, quit.get());
            wake[count++] = target.event.get();
            return target.capacity;
        });
    }
    void start(Side side, unsigned slot) override {
        if (side==Side::input && apps[slot]) apps[slot]->unsafe = appSources!=1;
        guarded([&] { stream(side, slot).start(); });
    }
    AppControl* application(unsigned i) noexcept override { return apps[i].get(); }
    void ready() override {
        catalog.Reset();
        priority.emplace();
    }
    void wait(unsigned milliseconds) override {
        if (WaitForMultipleObjects(count, wake.data(), FALSE, milliseconds) == WAIT_FAILED) throw Fault::stream;
    }
    void read(unsigned slot, Feed& feed) override {
        auto* app = apps[slot].get();
        if (app && app->gone) { app->audio.drain(slot,feed); return; }
        auto& input = ins[slot];
        try { guarded([&] { input.read(feed,slot,scratch); }); return; }
        catch (Fault fault) { if (!app || fault!=Fault::process) throw; }
        catch (const Failure&) {
            if (!app || WaitForSingleObject(input.process.get(),0)==WAIT_TIMEOUT) throw;
        }
        // Retire only the dead process. Never leave its signalled event in the wait set.
        for (DWORD k=1; k<count; ++k)
            if (wake[k]==input.event.get()) { wake[k]=wake[--count]; break; }
        input.close();
        input.process = Handle{};
        input.event = Handle{};
        feed.discontinuity(slot);
        app->gone = true;
    }
    void write(unsigned slot, Feed& feed) override { guarded([&] { outs[slot].write(feed, slot, scratch); }); }
    void close() noexcept override {
        // Release every interface on the worker before leaving its apartment.
        SetEvent(quit.get());
        priority.reset();
        for (auto& output : outs) output.close();
        for (auto& input : ins) input.close();
        catalog.Reset();
        com.reset();
    }
    void cancel() noexcept override { SetEvent(quit.get()); }
};
} // namespace wasapi_detail

std::unique_ptr<Backend> createWasapi() { return std::make_unique<wasapi_detail::Wasapi>(); }
} // namespace fw
