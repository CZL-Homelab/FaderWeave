// SPDX-License-Identifier: AGPL-3.0-only
// No operating system audio, window, file picker or hotkey registration.
#include "studio_bridge.hpp"
#include <iostream>
#include <stdexcept>

using namespace fw;
using namespace std::chrono_literals;
// Delay host polling until the worker has reached an exact boundary.
// Looking at the report under its lock must not consume an acknowledgement.
namespace fw {
struct Simulation {
    static Status peek(StudioBridge& host) {
        std::lock_guard lock(host.audio.mutex);
        return host.audio.report;
    }
};
} // namespace fw

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
struct Evidence {
    std::atomic<unsigned> created{}, destroyed{}, errors{}, frames{}, changes{}, duringOpen{}, blocks{};
    std::atomic<int> voice{};
    std::atomic<bool> appExit{}, draining{};
    std::atomic<bool> holdRead{}, reading{};
    std::atomic<unsigned> muteQueries{};
    std::atomic<bool> openingSink{}, holdSink{};
    std::atomic<bool> holdOpen{}, preparing{}, unplugMic{}, unplugOutput{}, mustMute{};
    std::atomic<bool> holdClose{}, closing{}, failWait{};
} seen;

// Hold a disposable destination open while its physical output disappears.
struct SlowSink final : RecordSink {
    RecordError open() noexcept override {
        seen.openingSink=true;
        while (seen.holdSink && !interrupted()) std::this_thread::sleep_for(1ms);
        return RecordError::none;
    }
    bool append(std::span<const std::uint8_t> data) noexcept override { return data.size()==44; }
    bool seal(std::span<const std::uint8_t>,unsigned bytes) noexcept override { return bytes==44; }
};

struct SimulatedPort final : Backend::Port {
    const std::thread::id owner=std::this_thread::get_id();
    std::wstring id;
    unsigned head=0;
    explicit SimulatedPort(const Device& d) : id(d.key) {
        capacity=d.kind==Kind::output ? period : 0;
        ++seen.created;
    }
    ~SimulatedPort() override {
        if (owner!=std::this_thread::get_id()) ++seen.errors;
        if (id==L"mic" && seen.holdClose) {
            seen.closing=true;
            const auto deadline=std::chrono::steady_clock::now()+3s;
            while (seen.holdClose && std::chrono::steady_clock::now()<deadline)
                std::this_thread::sleep_for(1ms);
            if (seen.holdClose) ++seen.errors;
            seen.closing=false;
        }
        ++seen.destroyed;
    }
};
class Fake final : public Backend, public Backend::Exchange {
    std::thread::id owner;
    std::array<PortPtr,maxInputs+maxOutputs> live;
    std::atomic<bool> cancelled{};
    unsigned musicFrame=0;
    std::array<Frame,period> block{};
    static float music(unsigned i) { return float(i%97+1)/256; }
    PortPtr& at(Side side,unsigned index) { return live[(side==Side::output ? maxInputs : 0)+index]; }
public:
    Backend::Exchange* exchangeService() noexcept override { return this; }
    void enter() override { owner=std::this_thread::get_id(); }
    unsigned open(Side side,unsigned i,const Device& d) override {
        auto& port=at(side,i);
        port=std::make_unique<SimulatedPort>(d);
        return port->capacity;
    }
    void start(Side,unsigned) override {}
    void ready() override { if (owner==std::this_thread::get_id()) ++seen.errors; }
    void wait(unsigned) override {
        if (seen.failWait.exchange(false)) throw Failure{Fault::stream,731};
        std::this_thread::sleep_for(2ms);
    }
    void read(unsigned i,Feed& feed) override {
        if (i==1 && seen.unplugMic.exchange(false)) throw Failure{Fault::device};
        if (i==2 && seen.appExit.exchange(false)) throw Fault::process;
        if (i==2 && !live[i]) { seen.draining=true; return; }
        auto& source=static_cast<SimulatedPort&>(*live[i]);
        for (auto& item:block) {
            if (!i) {
                const float x=music(musicFrame++);
                item={x,-x};
            } else item={0,source.id==L"mic" ? .125f : -.25f};
        }
        feed.capture(i,block);
    }
    void write(unsigned j,Feed& feed) override {
        if (j==5 && seen.unplugOutput.exchange(false)) throw Fault::device;
        auto& device=static_cast<SimulatedPort&>(*live[maxInputs+j]);
        feed.render(j,block);
        // A1 carries stereo music. B1 carries music on the left and the
        // processed mic on the right. The two buses use different alignments.
        const unsigned latency=Timeline::target+(j==0 ? period : 2*period);
        for (const auto& sample:block) {
            const auto n=device.head++;
            if (n>=latency+period) {
                const float wanted=music(musicFrame-period+unsigned(&sample-block.data())-latency);
                if (sample.l!=wanted || (!j && sample.r!=-wanted)) ++seen.errors;
                if (!j) ++seen.frames;
            } else if (n<latency && (sample.l!=0 || sample.r!=0)) ++seen.errors;
            if (j && seen.mustMute && sample.r!=0) ++seen.errors;
        }
        if (j) seen.voice=static_cast<int>(block.back().r*1000);
        else {
            ++seen.blocks;
            if (seen.preparing) ++seen.duringOpen;
        }
    }
    PortPtr prepare(const Device& d) override {
        if (owner!=std::this_thread::get_id()) ++seen.errors;
        auto candidate=std::make_unique<SimulatedPort>(d);
        if (d.key==L"busy") throw Fault::busy;
        if (d.key==L"format") throw Failure{Fault::format};
        if (d.key==L"missing") throw Failure{Fault::device};
        if (d.key==L"denied") throw Fault::permission;
        seen.preparing=true;
        while (seen.holdOpen && !cancelled) std::this_thread::sleep_for(1ms);
        seen.preparing=false;
        if (cancelled) throw Fault::stalled;
        return candidate;
    }
    PortPtr exchange(Side side,unsigned i,PortPtr port) noexcept override {
        if (owner==std::this_thread::get_id()) ++seen.errors;
        port.swap(at(side,i));
        ++seen.changes;
        return port;
    }
    void leavePump() noexcept override {}
    void cancel() noexcept override { cancelled=true; }
    void close() noexcept override { live={}; }
};
Catalog scan() {
    return {{Kind::input,L"mic",L"Mic",L"one"}, {Kind::input,L"next",L"Mic",L"two"},
        {Kind::input,L"busy",L"Busy",L"busy"},{Kind::input,L"denied",L"No",L"no"},
        {Kind::output,L"format",L"Format",L"format"},{Kind::output,L"missing",L"Missing",L"gone"},
        {Kind::loopback,L"music",L"Music",L"loop"},{Kind::output,L"feedback",L"Conflict",L"loop"},
        {Kind::output,L"phones",L"One",L"phones"},{Kind::output,L"cable",L"Two",L"cable"},
        {Kind::output,L"speaker",L"Two",L"speaker"},{Kind::app,L"app",L"Application",L""}};
}
Playback muteReading(const std::wstring& id) {
    ++seen.muteQueries;
    const bool old=id==L"one" || id==L"cable";
    if (old) {
        seen.reading=true;
        for (unsigned n=0; n<1500 && seen.holdRead; ++n) std::this_thread::sleep_for(1ms);
        seen.reading=false;
        return Playback::muted;
    }
    if (id!=L"two" && id!=L"speaker") ++seen.errors;
    return Playback::unmuted;
}

struct Host final : StudioBridge {
    bool foreground=true;
    unsigned catalog=0, scanId=0, reply=0, ticket=0, loss=0, keys=0, registrations=0;
    unsigned diagnostics=0, gaps=0;
    std::wstring receiptState;
    unsigned receiptQuery = 0;
    std::wstring why, recording, reason, phase, fault;
    unsigned detail=0, accepted=0;
    std::unique_ptr<RecordSink> sink;
    Host() : StudioBridge([this](const wchar_t* text){
        const auto m=json::Value::parse(text);
        const auto& kind=m[L"type"].string();
        if (kind==L"engine") {
            phase=m[L"state"].string();
            fault=m[L"why"].string();
            detail=static_cast<unsigned>(m[L"detail"].number());
        } else if (kind==L"catalog") {
            ++catalog;
            scanId=m.find(L"scan") ? static_cast<unsigned>(m[L"scan"].number()) : 0;
        } else if (kind==L"swapReview" || kind==L"swapResult") {
            ++reply;
            why=m[L"why"].string();
            ticket=static_cast<unsigned>(m[L"ticket"].number());
            if (kind==L"swapResult" && why.empty()) {
                if (phase==L"stopped" || phase==L"failed" || m[L"buffer"].number()!=period) ++seen.errors;
                ++accepted;
            }
        } else if (kind==L"record") {
            recording=m[L"phase"].string();
            reason=m[L"reason"].string();
        } else if (kind==L"portStatus") loss=static_cast<unsigned>(m[L"unavailable"].number());
        else if (kind==L"levels") gaps+=static_cast<unsigned>(m[L"resyncs"].number());
        else if (kind==L"captureMute" || kind==L"playback") {
            if (m[L"state"].string()!=L"unmuted") ++seen.errors;
            ++diagnostics;
        } else if (kind==L"planReceipt") receiptState=m[L"state"].string();
        else if (kind==L"hotkey") ++keys;
        else if (kind==L"rejected") ++seen.errors;
    },{[]()->std::unique_ptr<Backend>{return std::make_unique<Fake>();},scan,muteReading}) {}
    bool canSwap() const noexcept override { return foreground; }
    bool canReview() const noexcept override { return true; }
    RecordChoice reviewRecording(unsigned index,bool,bool) noexcept override {
        if (index==5 && sink) return {std::move(sink)};
        return {nullptr,RecordError::unavailable};
    }
    void bindKeys(const std::vector<std::wstring>&) override { ++registrations; }
    template<class Done>
    void until(Done done,bool hidden=true) {
        for (int i=0;i<1500 && !done();++i) { std::this_thread::sleep_for(2ms); poll(hidden); }
        check(done(),"timeout");
    }
    std::wstring queryReceipt(unsigned revision) {
        receiptState.clear();
        json::Value msg;
        msg.set(L"action",L"planReceipt"); msg.set(L"run",1u); msg.set(L"revision",revision);
        msg.set(L"query",++receiptQuery);
        request(msg.text());
        return receiptState;
    }
    bool waitReceipt(unsigned revision) {
        for (int i=0;i<1500;++i) {
            std::this_thread::sleep_for(2ms);
            poll(true);
            if (queryReceipt(revision)==L"applied") return true;
        }
        return false;
    }
    void readMute(bool output) {
        request(output ? LR"({"action":"playback","run":1,"slot":6,"ticket":8})"
                       : LR"({"action":"captureMute","run":1,"slot":2,"ticket":7})");
    }
    void delayRead(bool output) {
        seen.holdRead=true;
        readMute(output);
        until([]{return seen.reading.load();});
    }
    void finishRead(bool output) {
        const auto before=diagnostics;
        seen.holdRead=false;
        until([&]{
            if (diagnostics>before) return true;
            readMute(output);
            return false;
        });
        check(!seen.errors,"stale endpoint diagnostic");
    }
    void browse() {
        const auto before=catalog;
        request(active()?LR"({"action":"devices","run":1})":LR"({"action":"devices"})");
        until([&]{return catalog>before;});
    }
    void review(const wchar_t* from,const wchar_t* to,bool output=false,unsigned revision=0,unsigned channel=0) {
        json::Value msg;
        msg.set(L"action",L"swapReview"); msg.set(L"run",1u); msg.set(L"scan",scanId);
        msg.set(L"revision",revision); msg.set(L"slot",channel?channel:output?6u:2u); msg.set(L"output",output);
        msg.set(L"from",from); msg.set(L"to",to);
        const auto before=reply;
        request(msg.text());
        check(reply==before+1,"missing review");
    }
    void commit(const wchar_t* result=nullptr) {
        json::Value msg;
        msg.set(L"action",L"swapCommit"); msg.set(L"run",1u);
        msg.set(L"scan",scanId); msg.set(L"ticket",ticket);
        const auto before=reply;
        request(msg.text());
        if (result) {
            until([&]{return reply>before;});
            check(why==result && running(),"wrong outcome");
        }
    }
};
void startMix(Host& h) {
    seen.voice=0;
    seen.mustMute=false;
    h.browse();
    h.request(LR"({"action":"start","run":1,"probe":false,"inputs":["music","mic","app"],
      "outputs":["phones","","","","","cable"],"plan":{"syncMs":[10,0,0,0,0,20],
      "sends":[[1,1],[0,0],[0,0],[0,0],[0,0],[1,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,1],
               [0,0],[0,0],[0,0],[0,0],[0,0],[0,0]],
      "processing":[[false,false,false],[false,false,false],[false,false,false]],"racks":[[1,5,[["gain",0,0,-6]]]]}})");
    h.until([&]{return h.running() && seen.voice==62;});
}

enum class Ending { polled, unpolled, output, preparing, busy, fatal, fatalThenStop };
bool finishSwap(Ending ending) {
    Host h;
    startMix(h);
    const auto changes=seen.changes.load();
    const bool fatal=ending==Ending::fatal || ending==Ending::fatalThenStop;
    const bool blocked=ending==Ending::preparing || fatal;
    seen.holdOpen=blocked;
    h.browse();
    if (ending==Ending::output) h.review(L"cable",L"speaker",true);
    else h.review(L"mic",ending==Ending::busy?L"busy":L"next");
    const unsigned ticket=h.ticket;
    check(ticket && h.why.empty(),"ending review");
    h.commit();
    auto waitFor=[&](auto done) {
        const auto until=std::chrono::steady_clock::now()+2s;
        while (std::chrono::steady_clock::now()<until) {
            if (done(Simulation::peek(h))) return true;
            std::this_thread::sleep_for(1ms);
        }
        return false;
    };
    check(waitFor([&](const Status& s) {return blocked ? seen.preparing.load() : s.swapTicket==ticket;}),
          "ending did not reach boundary");
    if (ending==Ending::polled) h.poll();
    if (fatal) {
        seen.holdClose=ending==Ending::fatalThenStop;
        seen.failWait=true;
        if (ending==Ending::fatalThenStop) {
            // The pump has failed and the owner is releasing the original
            // mic. A subsequent F8 must not erase the earlier fault.
            const bool closing=waitFor([](const Status&) {return seen.closing.load();});
            h.request(LR"({"action":"stop"})");
            seen.holdClose=false;
            check(closing,"pump failure did not unblock the owner");
        }
    } else h.request(LR"({"action":"stop"})"); // F8 uses this same stop request.
    const bool ended=waitFor([](const Status& s) {
        return s.phase==Phase::failed || s.phase==Phase::stopped;
    });
    if (!ended) h.stop(); // Bound failure even if the blocked opener was never cancelled.
    h.until([&]{return !h.active();});
    h.poll();
    seen.holdOpen=false;
    const bool applied=!blocked && ending!=Ending::busy;
    if (!ended || seen.changes!=changes+unsigned(applied) || h.accepted!=unsigned(applied) ||
        h.reply!=(blocked?1u:2u) || h.ticket!=ticket) return false;
    if (ending==Ending::busy && h.why!=L"deviceBusy") return false;
    if (fatal) return h.phase==L"failed" && h.fault==L"streamError" && h.detail==731;
    return h.phase==L"stopped" && h.fault.empty();
}

// A renderer mix applied by the real worker is confirmed only through a
// poll. Swap acceptance, the resulting binding change and an unavailable
// port each invalidate it; a new genuine mix recovers. Simulated ports
// only -- no device, recording or authorization is involved.
bool receiptSwapInvalidation() {
    Host h;
    startMix(h);
    auto sendMix = [&](unsigned revision) {
        json::Value plan;
        json::Value::Array sends;
        for (unsigned i = 0; i < 18; ++i) {
            json::Value::Array row{0.0, 0.0};
            if (i == 0) row = {1.0, 1.0};
            if (i == 5) row = {1.0, 0.0};
            if (i == 11) row = {0.0, 1.0};
            sends.push_back(json::Value(std::move(row)));
        }
        plan.set(L"syncMs", json::Value::Array{10.0, 0.0, 0.0, 0.0, 0.0, 20.0});
        plan.set(L"sends", std::move(sends));
        json::Value::Array processing;
        for (unsigned i = 0; i < 3; ++i)
            processing.push_back(json::Value(json::Value::Array{false, false, false}));
        plan.set(L"processing", std::move(processing));
        json::Value msg;
        msg.set(L"action", L"mix"); msg.set(L"run", 1u); msg.set(L"revision", revision);
        msg.set(L"plan", std::move(plan));
        h.request(msg.text());
    };
    sendMix(1);
    check(h.queryReceipt(1) == L"pending", "renderer mix was not pending before poll");
    check(h.waitReceipt(1), "renderer mix did not reach applied");
    h.browse();
    h.review(L"mic", L"next", false, 1);
    check(h.why.empty(), "receipt swap review");
    h.commit();
    check(h.queryReceipt(1) == L"unknown", "swap acceptance did not invalidate receipt");
    h.until([&] { return h.accepted > 0; });
    check(h.queryReceipt(1) == L"unknown", "swap binding did not invalidate receipt");
    sendMix(2);
    check(h.waitReceipt(2), "recovery mix did not reach applied");
    seen.unplugMic = true;
    h.until([&] { return h.loss == 2; });
    check(h.queryReceipt(2) == L"unknown", "unavailable port did not invalidate receipt");
    h.stop();
    h.until([&] { return !h.active(); });
    return !seen.errors;
}
} // namespace

int main() try {
    Host h;
    startMix(h);
    h.request(LR"({"action":"hotkeys","run":1,"epoch":1,"keys":["Ctrl+F8"],"slot":2,"toggle":"Ctrl+F8","muted":false})");
    h.browse();
    h.ticket=1;
    h.commit(L"rejected");
    for (auto wrong : {L"mic",L"music",L"app",L"speaker",L"unknown",L""}) {
        h.review(L"mic",wrong);
        check(h.why==L"rejected","wrong direction, same endpoint or no identity");
    }
    h.review(L"app",L"next",false,0,3);
    check(h.why==L"rejected","cannot replace an application");
    h.review(L"",L"speaker",true,0,2);
    check(h.why==L"rejected","cannot activate an unassigned slot");
    h.review(L"other",L"next");
    check(h.why==L"rejected","stale source");
    h.review(L"mic",L"next",false,3);
    check(h.why==L"rejected","stale revision");
    for (auto wrong : {L"feedback",L"phones"}) {
        h.review(L"cable",wrong,true);
        check(h.why==L"rejected","duplicate or loop");
    }
    h.review(L"mic",L"next");
    json::Value cancel;
    cancel.set(L"action",L"swapCancel");
    cancel.set(L"run",1u);
    cancel.set(L"scan",h.scanId);
    h.request(cancel.text());
    h.commit(L"rejected");
    h.review(L"mic",L"next");
    h.foreground=false;
    h.commit(L"rejected");
    h.foreground=true;
    h.review(L"mic",L"next");
    h.browse();
    h.commit(L"rejected");
    h.review(L"mic",L"next");
    h.request(LR"({"action":"record","op":"start","run":1,"slot":0})");
    h.commit(L"rejected");
    h.review(L"mic",L"next");
    check(h.why==L"rejected","recording review");
    h.poll(true);
    check(!seen.changes,"unapproved handoff");
    for (auto target : {L"busy",L"denied",L"format",L"missing"}) {
        const bool output=target[0]==L'f' || target[0]==L'm';
        h.browse();
        h.review(output?L"cable":L"mic",target,output);
        h.commit(*target==L'b'?L"deviceBusy":*target==L'd'?L"denied":*target==L'f'?L"formatError":L"lostDevice");
        check(seen.voice==62 && !seen.changes,"failed preparation replaced old device");
    }
    seen.holdOpen=true;
    h.browse();
    h.review(L"mic",L"next");
    h.delayRead(false);
    h.commit();
    h.until([]{return seen.preparing && seen.duringOpen>=5;});
    const auto count=h.reply;
    h.commit();
    check(h.reply==count,"duplicate request completed the pending swap");
    h.trayToggle();
    h.until([&]{return h.keys==1 && seen.voice==0;});
    seen.mustMute=true;
    const auto response=h.reply;
    seen.holdOpen=false;
    h.until([&]{return h.reply>response;});
    check(h.why.empty(),"slow open");
    h.finishRead(false);
    h.request(LR"({"action":"hold","run":1,"epoch":1,"op":"arm","slot":2,"talk":"Ctrl+F6","cough":"Ctrl+F7","global":false})");
    h.request(LR"({"action":"keyState","run":1,"epoch":1,"serial":1,"muted":false})");
    h.browse();
    h.review(L"cable",L"speaker",true);
    h.delayRead(true);
    h.commit(L"");
    h.finishRead(true);
    const auto extra=seen.blocks+8;
    h.until([&]{return seen.blocks>=extra;});
    seen.mustMute=false;
    h.request(LR"({"action":"hold","run":1,"epoch":1,"op":"key","key":"Ctrl+F6","down":true})");
    h.until([]{return seen.voice==-125;});
    h.request(LR"({"action":"hold","run":1,"epoch":1,"op":"key","key":"Ctrl+F6","down":false})");
    h.until([]{return seen.voice==0;});
    // App follow still drains its separate return queue after retiring
    // the original process, and reports exactly one discontinuity.
    seen.appExit=true;
    h.until([&]{return seen.draining && h.gaps;},false);
    check(h.gaps==1 && !h.loss,"application return or resync count");
    seen.unplugMic=true;
    h.until([&]{return h.loss==2;});
    const auto reads=seen.muteQueries.load();
    h.readMute(false);
    h.browse();
    h.review(L"next",L"next");
    h.commit(L"");
    h.until([&]{return !h.loss;});
    h.sink=std::make_unique<SlowSink>();
    seen.holdSink=true;
    h.request(LR"({"action":"record","op":"start","run":1,"slot":5})");
    h.until([&]{return h.recording==L"opening" && seen.openingSink;});
    seen.unplugOutput=true;
    h.until([&]{return h.loss==(1u<<13);});
    h.readMute(true);
    seen.holdSink=false;
    h.until([&]{return h.recording==L"failed";});
    check(h.reason==L"interrupted" && h.running(),"lost output left an open take waiting for frames");
    h.browse();
    h.review(L"speaker",L"cable",true);
    h.commit(L"");
    h.until([&]{return !h.loss;});
    check(seen.muteQueries==reads,"diagnostic reached a disconnected device");
    // An owner blocked preparing the candidate cannot collect the first
    // retired stream yet. Report a second loss on the very next boundary.
    seen.holdOpen=true;
    h.browse();
    h.review(L"next",L"mic");
    h.commit();
    h.until([]{return seen.preparing.load();});
    h.readMute(false);
    seen.unplugMic=true;
    h.until([&]{return h.loss==2;});
    seen.unplugOutput=true;
    h.until([&]{return h.loss==((1u<<13)|2);});
    check(seen.muteQueries==reads,"diagnostic reached a switching device");
    seen.holdOpen=false;
    h.until([&]{return h.loss==(1u<<13);});
    h.browse();
    h.review(L"cable",L"cable",true);
    h.commit(L"");
    h.until([&]{return !h.loss;});
    // A slow close owns the previous port, never the pump or its mutex.
    // Queue the next approved swap before the owner can go back to sleep.
    seen.holdClose=true;
    h.browse();
    h.review(L"mic",L"next");
    h.commit(L"");
    h.until([]{return seen.closing.load();});
    seen.holdOpen=true;
    h.browse();
    h.review(L"next",L"mic");
    h.commit();
    const auto progress=seen.blocks+6;
    h.until([&]{return seen.blocks>=progress;});
    check(seen.closing && !seen.preparing && h.running(),"old port did not close independently");
    seen.holdClose=false;
    h.until([]{return seen.preparing.load();});
    // A PTT transition during preparation must close the very first
    // replacement frame, even if the regular plan was open when reviewed.
    const auto start=h.reply;
    h.request(LR"({"action":"hold","run":1,"epoch":1,"op":"key","key":"Ctrl+F6","down":true})");
    h.until([]{return seen.voice==-125;});
    h.request(LR"({"action":"hold","run":1,"epoch":1,"op":"key","key":"Ctrl+F6","down":false})");
    h.until([]{return seen.voice==0;});
    seen.mustMute=true;
    seen.holdOpen=false;
    h.until([&]{return h.reply>start;});
    check(h.why.empty(),"PTT during preparation");
    const auto settle=seen.blocks+9;
    h.until([&]{return seen.blocks>=settle;});

    // Hard mute survives a held talk key and the next replacement.
    seen.holdOpen=true;
    h.browse();
    h.review(L"mic",L"next");
    h.commit();
    h.until([]{return seen.preparing.load();});
    h.request(LR"({"action":"mix","run":1,"revision":1,"plan":{"syncMs":[10,0,0,0,0,20],
      "sends":[[1,1],[0,0],[0,0],[0,0],[0,0],[1,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],
               [0,0],[0,0],[0,0],[0,0],[0,0],[0,0]],
      "processing":[[false,false,false],[false,false,false],[false,false,false]],"racks":[[1,5,[["gain",0,0,-6]]]]}})");
    h.request(LR"({"action":"hold","run":1,"epoch":1,"op":"key","key":"Ctrl+F6","down":true})");
    const auto pending=h.reply;
    seen.holdOpen=false;
    h.until([&]{return h.reply>pending;});
    check(h.why.empty(),"mute during preparation");
    const auto played=seen.blocks+9;
    h.until([&]{return seen.blocks>=played;});
    h.request(LR"({"action":"hold","run":1,"epoch":1,"op":"key","key":"Ctrl+F6","down":false})");
    seen.holdOpen=true;
    h.browse();
    h.review(L"next",L"mic",false,1);
    h.commit();
    h.until([]{return seen.preparing.load();});
    h.stop();
    h.until([&]{return !h.active();});
    check(!seen.errors && seen.frames && seen.created==seen.destroyed && h.registrations==1 && !h.timer(true),
          "continuity, gate, owner, registration or cleanup");
    std::cout<<"Exact independent stereo frames "<<seen.frames<<", ports released "<<seen.destroyed
             <<", blocks during preparation "<<seen.duringOpen<<"\n";
    const bool fatal=finishSwap(Ending::fatal), stopped=finishSwap(Ending::fatalThenStop);
    const bool output=finishSwap(Ending::output);
    const bool polled=finishSwap(Ending::polled), late=finishSwap(Ending::unpolled);
    const bool cancelled=finishSwap(Ending::preparing), busy=finishSwap(Ending::busy);
    std::cout<<"Cancel blocked prepare on fault "<<fatal<<", keep first fault "<<stopped
             <<", output "<<output<<", swap before stop (polled / delayed) "
             <<polled<<" / "<<late<<", stop pending "<<cancelled<<", reject busy "<<busy<<'\n';
    const bool receiptSwap = receiptSwapInvalidation();
    check(fatal && stopped && output && polled && late && cancelled && busy && receiptSwap &&
          !seen.errors && seen.created==seen.destroyed,
          "terminal swap outcome or cleanup");
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<" frames="<<seen.frames<<" mismatches="<<seen.errors<<" voice="<<seen.voice<<'\n';
    return 1;
}
