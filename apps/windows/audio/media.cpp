// SPDX-License-Identifier: AGPL-3.0-only
#include "media_io.hpp"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <bit>
#include <cstring>

namespace fw::media {
namespace detail {
struct Apartment {
    Apartment() { require(CoInitializeEx(nullptr,COINIT_MULTITHREADED)); }
    ~Apartment() { CoUninitialize(); }
};
// Keep the mixer launchable when the Windows media components are absent.
struct Module {
    HMODULE handle;
    explicit Module(const wchar_t* name) : handle(LoadLibraryExW(name,nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        if (!handle) throw Fault::init;
    }
    Module(const Module&)=delete;
    ~Module() { FreeLibrary(handle); }
    template<class F> F resolve(const char* name) const {
        auto entry=GetProcAddress(handle,name);
        if (!entry) throw Fault::init;
        return std::bit_cast<F>(entry);
    }
};
struct Foundation {
    Module platform{L"mfplat.dll"}, reader{L"mfreadwrite.dll"};
    decltype(&MFShutdown) shutdown=platform.resolve<decltype(shutdown)>("MFShutdown");
    Foundation() {
        require(platform.resolve<decltype(&MFStartup)>("MFStartup")(MF_VERSION,MFSTARTUP_LITE));
    }
    ~Foundation() { shutdown(); }
};
struct Locked {
    IMFMediaBuffer& buffer;
    DWORD bytes{};
    BYTE* data{};
    explicit Locked(IMFMediaBuffer& value): buffer(value) { require(buffer.Lock(&data,nullptr,&bytes)); }
    ~Locked() { buffer.Unlock(); }
};

// Never pass a location to the source resolver. Only a seekable byte stream
// with a recognized audio signature enters the Windows codecs.
ComPtr<IMFSourceReader> open(IStream& stream, const Foundation& mf) {
    std::array<BYTE,12> header{};
    ULONG count=0;
    require(stream.Read(header.data(),static_cast<ULONG>(header.size()),&count));
    if (count!=header.size()) throw Fault::format;
    const auto* bytes=header.data();
    const wchar_t* mime=nullptr;
    if (!std::memcmp(bytes,"RIFF",4) && !std::memcmp(bytes+8,"WAVE",4)) mime=L"audio/wav";
    else if (!std::memcmp(bytes,"fLaC",4)) mime=L"audio/flac";
    else {
        // An ID3 tag alone is not an audio format. Skip its bounded, syncsafe
        // size and require a valid MPEG Layer III frame header after it.
        if (!std::memcmp(bytes,"ID3",3)) {
            if (bytes[3]<2 || bytes[3]>4) throw Fault::format;
            unsigned length=0;
            for (int i=6;i<10;++i) {
                if (bytes[i]&0x80) throw Fault::format;
                length=length*128+bytes[i];
            }
            LARGE_INTEGER offset{};
            offset.QuadPart=10ull+length+(bytes[3]==4 && (bytes[5]&0x10) ? 10 : 0);
            require(stream.Seek(offset,STREAM_SEEK_SET,nullptr));
            require(stream.Read(header.data(),static_cast<ULONG>(header.size()),&count));
            if (count!=header.size()) throw Fault::format;
        }
        if (bytes[0]!=255 || (bytes[1]&0xe6)!=0xe2 || (bytes[1]&0x18)==8 ||
            (bytes[2]&0xf0)==0xf0 || (bytes[2]&0x0c)==0x0c) throw Fault::format;
        mime=L"audio/mpeg";
    }
    require(stream.Seek({},STREAM_SEEK_SET,nullptr));
    ComPtr<IMFByteStream> source;
    require(mf.platform.resolve<decltype(&MFCreateMFByteStreamOnStream)>(
        "MFCreateMFByteStreamOnStream")(&stream,&source));
    ComPtr<IMFAttributes> attributes;
    require(source.As(&attributes));
    require(attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE,mime));
    ComPtr<IMFSourceReader> reader;
    require(mf.reader.resolve<decltype(&MFCreateSourceReaderFromByteStream)>(
        "MFCreateSourceReaderFromByteStream")(source.Get(),nullptr,&reader));
    constexpr auto audio=static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    require(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS),FALSE));
    require(reader->SetStreamSelection(audio,TRUE));
    ComPtr<IMFMediaType> output;
    require(mf.platform.resolve<decltype(&MFCreateMediaType)>("MFCreateMediaType")(&output));
    require(output->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio));
    require(output->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_Float));
    require(output->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2));
    require(output->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,rate));
    require(output->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,32));
    require(output->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,sizeof(Frame)));
    require(output->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,rate*sizeof(Frame)));
    require(reader->SetCurrentMediaType(audio,nullptr,output.Get()));
    ComPtr<IMFMediaType> actual;
    require(reader->GetCurrentMediaType(audio,&actual));
    GUID subtype{};
    require(actual->GetGUID(MF_MT_SUBTYPE,&subtype));
    if (subtype!=MFAudioFormat_Float || MFGetAttributeUINT32(actual.Get(),MF_MT_AUDIO_NUM_CHANNELS,0)!=2 ||
        MFGetAttributeUINT32(actual.Get(),MF_MT_AUDIO_SAMPLES_PER_SECOND,0)!=rate ||
        MFGetAttributeUINT32(actual.Get(),MF_MT_AUDIO_BLOCK_ALIGNMENT,0)!=sizeof(Frame)) throw Fault::format;
    return reader;
}
} // namespace detail

void Player::begin() noexcept {
    auto expected=MediaState::loading;
    state.compare_exchange_strong(expected,MediaState::playing);
}

bool Player::enqueue(std::span<const Frame> block) noexcept {
    while (!block.empty()) {
        state.wait(MediaState::paused);
        if (state==MediaState::stopping) return false;
        const auto end=last.load(std::memory_order_relaxed);
        const auto free=capacity-static_cast<unsigned>(end-first.load(std::memory_order_acquire));
        if (!free) {
            // Decoder backpressure only. No notifications on the audio thread.
            Sleep(20);
            continue;
        }
        const auto offset=static_cast<unsigned>(end%capacity);
        const auto size=std::min({free,capacity-offset,static_cast<unsigned>(block.size())});
        std::copy_n(block.data(),size,queue.data()+offset);
        last.store(end+size,std::memory_order_release);
        if (end+size-first.load(std::memory_order_acquire)>=period*8) begin();
        block=block.subspan(size);
    }
    return true;
}

void Player::produce(std::wstring location, bool remote) noexcept {
    try {
        detail::Apartment apartment;
        if (state!=MediaState::loading) throw Fault::stream;
        auto stream=remote ? download(location,state) : local(location);
        if (state!=MediaState::loading) throw Fault::stream;
        detail::Foundation foundation;
        auto reader=detail::open(*stream.Get(),foundation);
        unsigned empty=0;
        std::uint64_t total=0;
        while (state!=MediaState::stopping) {
            DWORD flags{};
            ComPtr<IMFSample> sample;
            require(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),0,nullptr,&flags,nullptr,&sample));
            if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED |
                         MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED)) throw Fault::format;
            if (sample) {
                ComPtr<IMFMediaBuffer> buffer;
                require(sample->ConvertToContiguousBuffer(&buffer));
                detail::Locked lock(*buffer.Get());
                if (!lock.data || !lock.bytes || lock.bytes%sizeof(Frame) || lock.bytes>1024*1024) throw Fault::format;
                std::array<Frame,1024> segment;
                const auto frames=static_cast<unsigned>(lock.bytes/sizeof(Frame));
                for (unsigned pos=0; pos<frames;) {
                    const auto n=std::min(1024u,frames-pos);
                    std::memcpy(segment.data(),lock.data+pos*sizeof(Frame),n*sizeof(Frame));
                    for (unsigned k=0;k<n;++k) {
                        auto& frame=segment[k];
                        if (!std::isfinite(frame.l) || !std::isfinite(frame.r)) throw Fault::format;
                        frame.l=std::clamp(frame.l,-1.f,1.f);
                        frame.r=std::clamp(frame.r,-1.f,1.f);
                    }
                    if (!enqueue({segment.data(),n})) break;
                    pos+=n;
                }
                total+=frames;
                empty=0;
            } else if (++empty>64) throw Fault::format;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        }
        if (!total) throw Fault::format;
        begin(); // A short clip might be shorter than the initial reserve.
    } catch (...) {
        terminal=MediaState::failed;
        return;
    }
    terminal=MediaState::ended;
}

void Player::play(std::wstring location, bool remote) noexcept {
    std::lock_guard lock(control);
    const auto current=state.load();
    if (closed || (current!=MediaState::idle && current!=MediaState::ended && current!=MediaState::failed)) return;
    if (worker.joinable()) worker.join(); // The pump acknowledged the worker's terminal event.
    terminal=MediaState::idle;
    played=0;
    ++generation;
    state=MediaState::loading;
    try { worker=std::thread(&Player::produce,this,std::move(location),remote); }
    catch (...) { state=MediaState::failed; }
}

void Player::command(std::wstring_view op) noexcept {
    std::lock_guard lock(control);
    if (closed) return;
    auto expected=state.load();
    if (op==L"stop") {
        while (expected==MediaState::loading || expected==MediaState::playing || expected==MediaState::paused)
            if (state.compare_exchange_strong(expected,MediaState::stopping)) { state.notify_one(); return; }
    } else if (op==L"pause" && expected==MediaState::playing) {
        if (state.compare_exchange_strong(expected,MediaState::paused)) ++generation;
    } else if (op==L"resume" && expected==MediaState::paused) {
        if (state.compare_exchange_strong(expected,MediaState::playing)) state.notify_one();
    }
}

MediaStatus Player::status() noexcept {
    std::lock_guard lock(control);
    if (worker.joinable() && terminal!=MediaState::idle) worker.join();
    return {state,static_cast<unsigned>(played.load()/rate)};
}
void Player::close() noexcept {
    std::thread final;
    {
        std::lock_guard lock(control);
        closed=true;
        state=MediaState::stopping;
        state.notify_one();
        final=std::move(worker);
    }
    if (final.joinable()) final.join();
}

void Player::read(unsigned slot, Feed& feed, std::span<Frame> scratch, std::uint64_t now) noexcept {
    auto mode=state.load();
    if (mode==MediaState::idle || mode==MediaState::failed) return;
    if (mode==MediaState::ended) {
        if (!active) return;
        const auto n=static_cast<unsigned>(std::min<std::uint64_t>(now-previous,scratch.size()));
        previous=now;
        if (!n) return;
        std::fill_n(scratch.data(),n,Frame{});
        feed.capture(slot,scratch.first(n));
        tail+=n;
        if (tail>=release) { feed.finish(slot); active=false; }
        return;
    }
    const auto outcome=terminal.load();
    const auto id=generation.load();
    if (mode!=MediaState::playing || outcome==MediaState::failed || id!=seen) {
        if (active) {
            if (release) feed.finish(slot);
            else feed.discontinuity(slot);
        }
        active=false;
        if (mode==MediaState::stopping || outcome==MediaState::failed) {
            if (outcome!=MediaState::idle) {
                first=last.load();
                played=0;
                state.compare_exchange_strong(mode,mode==MediaState::stopping ? MediaState::idle : MediaState::failed);
            }
            return;
        }
        if (mode!=MediaState::playing) return;
    }
    if (!active) {
        previous=now;
        active=true;
        seen=id;
        tail=release=0;
        return;
    }
    const auto due=static_cast<unsigned>(std::min<std::uint64_t>(now-previous,scratch.size()));
    if (!due) return;
    previous=now;
    const auto start=first.load(std::memory_order_relaxed);
    const auto size=std::min<unsigned>(due,static_cast<unsigned>(last.load(std::memory_order_acquire)-start));
    const auto offset=static_cast<unsigned>(start%capacity);
    const auto part=std::min(size,capacity-offset);
    std::copy_n(queue.data()+offset,part,scratch.data());
    std::copy_n(queue.data(),size-part,scratch.data()+part);
    std::fill(scratch.data()+size,scratch.data()+due,Frame{});
    // Cancel before publishing the dequeue. A pause during the copy must
    // leave those samples available on resume and keep the playhead still.
    if (state!=mode || generation!=id) return;
    feed.capture(slot,scratch.first(due));
    first.store(start+size,std::memory_order_release);
    played.fetch_add(size,std::memory_order_relaxed);
    if (size<due && outcome==MediaState::ended) {
        // Flush the longest alignment plus output lookahead. Once the file
        // is done, only wet send tails need additional silence on the pump.
        tail+=due-size;
        if (tail>=maxSyncFrames+Timeline::capacity && state.compare_exchange_strong(mode,MediaState::ended)) {
            release=tail+feed.tailFrames(slot);
            if (release==tail) { feed.finish(slot); active=false; }
        }
    }
}
} // namespace fw::media
