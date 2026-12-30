// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "audio/backend.hpp"
#include <atomic>
#include <chrono>
#include <future>

namespace fw {

// The replacement process loopback stays on its own COM thread. One producer
// writes frames, one mixer drains them. Overflow discards the discontinuous
// tail. The audio thread never waits for discovery, activation or teardown.
class ReturnAudio {
    static constexpr unsigned capacity = Timeline::capacity;
    std::array<Frame,capacity> frames{};
    std::atomic<unsigned> head{}, tail{}, reset{};
    unsigned seen = 0;
    bool playing = false;
public:
    std::atomic<bool> cancel{false}, live{false};
    void discontinuity(unsigned) noexcept { ++reset; }
    void capture(unsigned, std::span<const Frame> data) noexcept {
        const auto write = head.load();
        if (data.size() > capacity - (write-tail.load())) { ++reset; return; }
        unsigned n = write;
        for (const auto frame : data) frames[n++ % capacity] = frame;
        head = n;
    }
    template<class Sink>
    void drain(unsigned i, Sink& feed) noexcept {
        const auto generation = reset.load();
        const bool active = live && !cancel;
        const auto end = head.load();
        if (!active || generation != seen) {
            if (playing) feed.discontinuity(i);
            playing = false;
            seen = generation;
            tail = end;
            return;
        }
        unsigned start = tail.load();
        while (start != end) {
            const auto count = std::min(end-start, capacity-start%capacity);
            feed.capture(i,std::span(frames).subspan(start%capacity,count));
            start += count;
        }
        playing = true;
        tail = end;
    }
};

class AppReturn final : public AppControl {
public:
    using Scan = Catalog(*)();
    using Listen = void(*)(const Device&, ReturnAudio&, void*);
private:
    using Clock = std::chrono::steady_clock;
    const Scan scan;
    const Listen listen;
    void* const quit;
    const Device original;
    Device last;
    Catalog choices;
    bool enabled = false, dirty = true, paused = false;
    std::wstring status = L"original";
    unsigned generation = 0;
    // Never auto-select a recycled PID. After a long series of restarts
    // require review for all subsequent picks until a new run.
    std::array<std::uint32_t,64> history{};
    unsigned used = 0;
    Clock::time_point next{};
    struct Result {
        std::wstring state;
        Catalog matches;
        Device bound;
    };
    std::future<Result> job;
    static bool sameName(const Device& a, const Device& b) {
        const auto file = [](const auto& device) { return device.title.substr(0,device.title.rfind(L"  ·  PID ")); };
        return _wcsicmp(file(a).c_str(),file(b).c_str()) == 0;
    }
    Result resolve(bool automatic, const Device& selected) {
        Result result{L"waiting",{},{}};
        bool ambiguous = false;
        for (const auto& item : scan()) {
            if (item.kind != Kind::app || !sameName(item,original)) continue;
            if (item.endpoint != original.endpoint || !item.birth || !item.pid ||
                item.birth <= last.birth || result.matches.size() >= 16) { ambiguous=true; continue; }
            if (item.pid == original.pid || used==history.size() ||
                std::find(history.begin(),history.end(),item.pid)!=history.end()) ambiguous=true;
            result.matches.push_back(item);
        }
        if (audio.cancel) return result;
        if (automatic && !ambiguous && result.matches.empty()) return result;
        if (automatic && !ambiguous && result.matches.size()==1) result.bound = result.matches.front();
        else if (!selected.key.empty()) {
            for (const auto& item : result.matches)
                if (item.key == selected.key && item.birth == selected.birth && item.pid == selected.pid)
                    result.bound = item;
        }
        if (result.bound.key.empty()) {
            result.state = result.matches.empty() ? L"missing" : L"review";
            return result;
        }
        result.matches.clear();
        return result;
    }
    void launch(bool automatic, Device selected = {}) {
        if (job.valid() || !gone || unsafe || original.endpoint.empty()) return;
        choices.clear();
        ++generation;
        dirty = true;
        paused = false;
        audio.cancel = false;
        status = L"search";
        try {
            job = std::async(std::launch::async,[this,automatic,selected=std::move(selected)] {
                Result result;
                try {
                    result = resolve(automatic,selected);
                    if (!result.bound.key.empty() && !audio.cancel) listen(result.bound,audio,quit);
                } catch (...) { result.state = L"denied"; }
                // Keep the identity of a stream that started, even on a later
                // read failure. An unopened candidate can still be retried.
                if (!audio.live) result.bound = {};
                audio.live = false;
                audio.discontinuity(0);
                return result;
            });
        } catch (...) { status=L"denied"; paused=true; }
    }
public:
    // Set before publishing Phase::running. Only gone and audio cross threads.
    bool unsafe = false;
    std::atomic<bool> gone{false};
    ReturnAudio audio;
    AppReturn(Device app,Scan discovery,Listen capture,void* stop)
        : scan(discovery),listen(capture),quit(stop),original(std::move(app)),last(original) {}
    ~AppReturn() override {
        audio.cancel = true;
        if (job.valid()) job.wait();
    }
    void request(std::wstring_view op,unsigned review,unsigned choice) override {
        if (unsafe || original.endpoint.empty()) return;
        if (op == L"cancel") {
            enabled = false;
            paused = true;
            audio.cancel = true;
            choices.clear();
            ++generation;
            if (gone) status=L"waiting";
            dirty = true;
        } else if (op == L"enable" && !job.valid()) {
            enabled = dirty = true;
            paused = false;
            next = {};
        } else if (op == L"scan" && gone) launch(false);
        else if (op == L"pick" && !job.valid() && review == generation && choice && choice <= choices.size()) {
            // Review grants this instance only, including when automatic
            // follow was enabled before the ambiguity. Never inherit it.
            enabled = false;
            launch(false,choices[choice-1]);
        }
    }
    bool poll(AppNotice& event) override {
        if (gone && status==L"original") { status=L"waiting"; dirty=true; }
        if (job.valid()) {
            if (job.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
                auto result = job.get();
                if (!result.bound.key.empty()) {
                    if (used<history.size()) history[used++]=result.bound.pid;
                    last = std::move(result.bound);
                }
                if (!audio.cancel) {
                    status = std::move(result.state);
                    choices = std::move(result.matches);
                    paused = status!=L"waiting";
                }
                next = Clock::now()+std::chrono::seconds(3);
                dirty = true;
            } else if (audio.live && !audio.cancel && status!=L"returned") {
                status=L"returned";
                dirty=true;
            }
        }
        if (gone && !job.valid() && enabled && !paused && Clock::now()>=next) launch(true);
        if (!dirty) return false;
        dirty = false;
        event.state = unsafe ? L"overlap" : original.endpoint.empty() ? L"identity" : status;
        event.enabled = enabled;
        event.waiting = gone && status!=L"returned";
        event.review = generation;
        for (const auto& item : choices) event.choices.push_back(item.title);
        return true;
    }
};
} // namespace fw
