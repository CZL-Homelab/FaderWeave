// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/follow.hpp"
#include <chrono>
#include <iostream>
#include <thread>

using namespace fw;
using namespace std::chrono_literals;
namespace {
const Device original{Kind::app,L"old",L"Demo.exe  ·  PID 10",L"verified",10,100};
const Device next{Kind::app,L"new",L"Demo.exe  ·  PID 11",L"verified",11,200};
Catalog candidates;
std::atomic<int> opened{},closed{},scans{};
std::atomic<bool> exited{},deny{};
void check(bool ok) { if (!ok) throw std::runtime_error("Follow invariant"); }
Catalog scan() { ++scans; return candidates; }
void listen(const Device& app, ReturnAudio& audio, void*) {
    if (deny || app.endpoint != original.endpoint) throw Fault::permission;
    ++opened;
    audio.live = true;
    const Frame sample{.25f,.25f};
    audio.capture(0,std::span(&sample,1));
    while (!audio.cancel && !exited) std::this_thread::sleep_for(1ms);
    ++closed;
}
AppNotice wait(AppReturn& app, std::wstring_view state) {
    for (int i=0; i<1000; ++i) {
        AppNotice event;
        if (app.poll(event) && event.state == state) return event;
        std::this_thread::sleep_for(1ms);
    }
    throw std::runtime_error("Follow timeout");
}
struct Sink {
    unsigned resets=0,frames=0;
    void discontinuity(unsigned) { ++resets; }
    void capture(unsigned, std::span<Frame> block) { frames += static_cast<unsigned>(block.size()); }
};
}
int main() {
    candidates={next};
    {
        AppReturn app(original,scan,listen,nullptr);
        wait(app,L"original");
        app.gone=true;
        wait(app,L"waiting");
        check(!opened && !scans);
        app.request(L"enable",0,0);
        wait(app,L"returned");
        Sink sink;
        for (int i=0; !sink.frames && i<50; ++i) { app.audio.drain(0,sink); std::this_thread::sleep_for(1ms); }
        check(sink.frames==1);
        exited=true;
        wait(app,L"waiting");
        app.audio.drain(0,sink);
        check(sink.resets==1 && sink.frames==1);
        app.request(L"cancel",0,0);
    }
    exited=false;
    check(opened==1 && closed==1);
    {
        AppReturn app(original,scan,listen,nullptr);
        app.unsafe=true;
        app.gone=true;
        app.request(L"enable",0,0);
        wait(app,L"overlap");
        check(scans==1);
    }
    for (const bool reuse : {false,true}) {
        AppReturn app(original,scan,listen,nullptr);
        candidates={next};
        if (reuse) candidates[0].pid=10;
        else candidates.push_back({Kind::app,L"other",L"Demo.exe  ·  PID 12",L"verified",12,201});
        app.request(L"enable",0,0);
        app.gone=true;
        const auto review = wait(app,L"review");
        check(!review.choices.empty() && opened==closed);
        app.request(L"pick",review.review+1,1);
        AppNotice event;
        check(!app.poll(event));
        app.request(L"pick",review.review,1);
        check(!wait(app,L"returned").enabled);
        if (reuse) {
            app.request(L"cancel",0,0);
            wait(app,L"waiting");
        } else {
            exited=true;
            check(!wait(app,L"waiting").enabled);
            exited=false;
            const auto before=scans.load();
            candidates={{Kind::app,L"later",L"Demo.exe  ·  PID 14",L"verified",14,300}};
            std::this_thread::sleep_for(3100ms);
            check(!app.poll(event) && scans==before && opened==closed);
        }
    }
    check(opened==3 && closed==3);
    {
        AppReturn app(original,scan,listen,nullptr);
        candidates={next};
        candidates[0].endpoint=L"different";
        app.gone=true;
        app.request(L"enable",0,0);
        check(wait(app,L"missing").choices.empty());
        candidates={next};
        app.request(L"scan",0,0);
        const auto review=wait(app,L"review");
        candidates[0].birth++;
        app.request(L"pick",review.review,1);
        wait(app,L"review");
        deny=true;
        app.request(L"enable",0,0);
        wait(app,L"denied");
    }
    check(opened==3 && closed==3);
    std::cout << "Synthetic return, overlap, PID reuse, identity, review, denial and cancellation passed.\n";
}
