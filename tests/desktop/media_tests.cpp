// SPDX-License-Identifier: AGPL-3.0-only
// Real Windows decoder, generated samples, in-memory mixer. No WASAPI,
// network, desktop window, user files or registration of system shortcuts.
#include "audio/media_io.hpp"
#include "studio_bridge.hpp"
#include <cstddef>
#include <iostream>
#include <stdexcept>

namespace {
using namespace fw;
void check(bool good,const char* why) { if (!good) throw std::runtime_error(why); }
struct AudioFile {
    std::wstring name;
    AudioFile(unsigned hz,unsigned channels,unsigned frames) {
        // The fixture writes a PCM RIFF file with 32-bit length fields.
        // Reject unrepresentable sizes before opening a file or allocating.
        if ((channels!=1 && channels!=2) || !hz || hz>MAXDWORD/(2u*channels) ||
            frames>(MAXDWORD-36u)/(2u*channels)) throw std::invalid_argument("PCM test dimensions");
        const auto count=static_cast<std::size_t>(frames)*channels;
        const auto bytes=static_cast<unsigned>(count*sizeof(short));
        name=L"media-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L".wav";
        const auto raw=CreateFileW(name.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        check(raw!=INVALID_HANDLE_VALUE,"create test file");
        const auto word=[&](unsigned short n) { return WriteFile(raw,&n,2,nullptr,nullptr); };
        const auto dword=[&](unsigned n) { return WriteFile(raw,&n,4,nullptr,nullptr); };
        check(dword(0x46464952) && dword(36+bytes) && dword(0x45564157) && dword(0x20746d66) &&
            dword(16) && word(1) && word(static_cast<unsigned short>(channels)) && dword(hz) && dword(hz*channels*2) &&
            word(static_cast<unsigned short>(channels*2)) && word(16) && dword(0x61746164) && dword(bytes),"wave header");
        std::vector<short> samples(count,6000);
        if (channels==2) for (std::size_t i=1;i<count;i+=2) samples[i]=-3000;
        check(WriteFile(raw,samples.data(),bytes,nullptr,nullptr)!=0,"wave samples");
        CloseHandle(raw);
        std::wstring full(32768,L'\0');
        full.resize(GetFullPathNameW(name.c_str(),static_cast<DWORD>(full.size()),full.data(),nullptr));
        name=full;
    }
    ~AudioFile() { DeleteFileW(name.c_str()); }
};

struct Mock final : Backend, MediaControl {
    static inline unsigned plays=0;
    MediaState phase=MediaState::idle;
    MediaControl* player() noexcept override { return this; }
    void play(std::wstring location, bool) noexcept override {
        if (!location.empty()) { ++plays; phase=MediaState::playing; }
    }
    void command(std::wstring_view op) noexcept override { if (op==L"stop") phase=MediaState::idle; }
    MediaStatus status() noexcept override { return {phase,0}; }
    void enter() override {}
    unsigned open(Side side, unsigned, const Device&) override { return side==Side::input ? 0 : period; }
    void start(Side,unsigned) override {}
    void ready() override {}
    void wait(unsigned) override { Sleep(5); }
    void read(unsigned, Feed&) override {}
    void write(unsigned, Feed&) override {}
    void close() noexcept override {}
    void cancel() noexcept override {}
};

struct Host final : StudioBridge {
    unsigned reviews=0, updates=0;
    bool visible=true, scanned=false, quit=false, cancelled=false, leak=false, changed=false;
    Host() : StudioBridge([this](const wchar_t* text){
        const auto m=json::Value::parse(text);
        const auto& kind=m[L"type"].string();
        if (kind==L"catalog") scanned=true;
        if (kind==L"media") {
            ++updates;
            if (m.size()!=5 || std::wstring_view(text).find(L"private")!=std::wstring_view::npos) leak=true;
        }
    },{[]()->std::unique_ptr<Backend>{return std::make_unique<Mock>();},
       []()->Catalog{return {{Kind::media,L"m:player",L"Media",L"m:player"},{Kind::output,L"O",L"Test",L"O"}};}}) {}
    bool canSwap() const noexcept override { return visible; }
    std::wstring reviewMedia(unsigned,bool,std::wstring_view url) noexcept override {
        ++reviews;
        if (quit) stop();
        if (changed) request(LR"({"action":"mix","run":1,"revision":1,
            "plan":{"sends":[[0,0],[0,0]],"processing":[[false,false,false],[false,false,false]]}})");
        if (cancelled) return {};
        return url.empty() ? L"private" : std::wstring(url);
    }
};

void approval() {
    Host host;
    host.request(LR"({"action":"devices"})");
    for (int i=0;i<200 && !host.scanned;++i) { host.poll(); Sleep(5); }
    check(host.scanned,"catalog");
    host.request(LR"({"action":"start","run":1,"probe":false,"inputs":["m:player",""],"outputs":["O"],
        "plan":{"sends":[[1,1],[0,0]],"processing":[[false,false,false],[false,false,false]]}})");
    for (int i=0;i<200 && !host.running();++i) { host.poll(); Sleep(5); }
    check(host.running() && !Mock::plays,"no autoplay");
    for (auto bad:{
        LR"({"action":"media","op":"file","slot":1,"run":2})",
        LR"({"action":"media","op":"file","slot":2,"run":1})",
        LR"({"action":"media","op":"file","slot":1,"run":1,"path":"private"})",
        LR"({"action":"media","op":"url","slot":1,"run":1,"url":true})",
        LR"({"action":"media","op":"url","slot":1,"run":1,"url":""})"}) {
        host.request(bad);
        host.poll();
    }
    constexpr auto file=LR"({"action":"media","op":"file","slot":1,"run":1})";
    constexpr auto url=LR"({"action":"media","op":"url","slot":1,"run":1,"url":"https://audio.example/private"})";
    constexpr auto stop=LR"({"action":"media","op":"stop","slot":1,"run":1})";
    host.request(file);
    host.visible=false;
    host.poll();
    host.request(url);
    host.poll();
    host.visible=true;
    host.request(url);
    host.request(stop);
    host.poll();
    check(!host.reviews && !Mock::plays && host.running(),"stale approval");
    host.cancelled=true;
    host.request(file);
    host.poll();
    check(host.reviews==1 && !Mock::plays,"cancel");
    host.cancelled=false;
    host.request(url);
    check(!Mock::plays,"modal review during web callback");
    host.poll();
    check(Mock::plays==1 && host.updates==1 && !host.leak,"private media");
    host.request(file);
    host.poll();
    check(host.reviews==2 && Mock::plays==1,"replace while playing");
    host.request(stop);
    host.poll();
    check(host.running() && host.updates==2,"stop playback only");
    host.changed=true;
    host.request(file);
    host.poll();
    check(host.reviews==3 && Mock::plays==1 && host.running(),"changed routes during review");
    host.changed=false;
    host.quit=true;
    host.request(file);
    host.poll();
    check(host.reviews==4 && Mock::plays==1 && !host.running(),"stop during review");
}

void exercise(unsigned hz,unsigned channels,unsigned frames,bool stop) {
    AudioFile file(hz,channels,frames);
    auto deck=std::make_unique<media::Player>();
    auto mixer=std::make_unique<Mixer>();
    Matrix plan;
    plan.inputs=1;
    plan.outputs=2;
    plan.sends[0][0]={1,1};
    auto delay=std::make_unique<SyncBank>();
    const bool shortClip=frames==240;
    if (shortClip) {
        plan.alignment[0]={maxSyncFrames,delay.get()};
        fx::Draft send;
        check(send.append(L"delay",0,0,std::array{500.,0.,100.}) && plan.effects.attach(0,0,send),
            "delayed media path");
    }
    mixer->apply(plan);
    Recorder recorder;
    Feed feed(*mixer,recorder);
    std::array<Frame,period> block{},out{};
    std::uint64_t clock=0;
    const auto tick=[&] {
        deck->read(0,feed,block,clock+=period);
        feed.render(0,out);
        feed.render(1,block);
        for (auto f:block) check(!f.l && !f.r,"media leaked into disconnected output");
    };
    const auto silent=[&] {
        for (auto f:out) check(!f.l && !f.r,"unexpected sample");
    };
    const auto wait=[&](MediaState until) {
        for (int n=0;n<600;++n) {
            const auto s=deck->status().state;
            if (s==until || s==MediaState::failed) break;
            tick();
            Sleep(5);
        }
        check(deck->status().state==until,"decoder state");
    };
    tick(); silent();
    check(feed.captured==0,"idle player work");
    deck->play(file.name,false);
    wait(MediaState::playing);
    unsigned audible=0;
    const auto listen=[&] {
        tick();
        for (auto f:out) {
            if (f.l>0.05f) {
                ++audible;
                check(channels==1 ? f.r>0.f : f.r<0.f,"channel mapping");
            }
        }
    };
    for (int i=0;i<(shortClip ? 160 : 8);++i) {
        listen();
        if (shortClip && i<72) silent();
    }
    if (shortClip) check(mixer->readMeters().resyncs==0,"natural end caused mixer reset");
    check(audible>0,"no decoded samples");
    if (stop) {
        // A complete pause/resume pair may fit between two pump callbacks.
        // Cancel the old read generation without consuming a new block.
        const auto beforePause=feed.captured;
        deck->command(L"pause");
        deck->command(L"resume");
        tick(); silent();
        check(feed.captured==beforePause,"stale generation advanced playhead");
        tick();
        check(feed.captured==beforePause+period,"resume did not capture one block");
        deck->command(L"pause");
        check(deck->status().state==MediaState::paused,"pause");
        tick(); silent();
        const auto captured=feed.captured;
        const auto paused=deck->status();
        clock+=2*rate;
        tick(); silent();
        check(captured==feed.captured && deck->status()==paused,"paused playhead moved");
        deck->command(L"resume");
        const auto before=audible;
        for (int i=0;i<7;++i) listen();
        check(audible>before,"resume");
        plan.sends[0][0]={};
        mixer->apply(plan);
        tick(); silent();
        deck->command(L"stop");
        wait(MediaState::idle);
        tick(); silent();
    } else {
        for (unsigned i=0;i<100 && deck->status().state==MediaState::playing;++i) { listen(); Sleep(2); }
        check(deck->status().state==MediaState::ended,"end of stream");
    }
    if (shortClip) {
        // The synthetic pump can outrun Media Foundation's teardown. The
        // bounded wet tail begins at the EOF acknowledgement, not at launch.
        const auto limit=feed.tailFrames(0);
        for (unsigned n=0;n<limit;n+=period) {
            const auto previous=feed.captured;
            tick();
            if (previous==feed.captured) break;
        }
        const auto done=feed.captured;
        tick();
        check(done==feed.captured,"late reads after drain");
    }
    deck->play(L"not-a-local-path.wav",false);
    wait(MediaState::failed);
    deck->play(file.name,false);
    wait(MediaState::playing);
    deck->close();
    std::cout<<"Decoded "<<hz<<" Hz, "<<channels<<" channels, "<<audible<<" active output frames\n";
}
} // namespace

int main() try {
    using fw::media::directUrl;
    check(directUrl(L"https://audio.example/test.mp3?q=1"),"HTTPS URL");
    for (auto bad:{L"file:///bad.wav",L"http://audio.example/name",L"https://user@audio.example/path",
        L"https://audio.example:8080/a",L"https://audio.example/abc\n",L"https://audio.example/a#part",
        L"https://audio.example/a\\b",L"https://.example/path",L"https://audio..example/path"})
        check(!directUrl(bad),"URL allowlist");
    using fw::media::DownloadBudget;
    DownloadBudget body;
    check(!body.complete() && body.accept(DownloadBudget::limit) && !body.accept(1) &&
        !body.accept(MAXDWORD) && body.complete(),"unknown length limit");
    DownloadBudget known{128};
    check(known.accept(127) && !known.complete() && !known.accept(2) &&
        known.accept(1) && known.complete(),"declared body size");
    bool rejected=false;
    try { AudioFile oversized(48000,2,MAXDWORD); }
    catch (const std::invalid_argument&) { rejected=true; }
    check(rejected,"reject unrepresentable RIFF size before creating the file");
    approval();
    exercise(48000,2,48000,true);
    exercise(44100,1,8820,false);
    exercise(48000,2,240,false);
    return 0;
} catch (const std::exception& error) { std::cerr<<error.what()<<"\n"; return 1; }
