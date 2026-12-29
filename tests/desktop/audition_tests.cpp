// SPDX-License-Identifier: AGPL-3.0-only
#include "studio_bridge.hpp"
#include "audio/programme.hpp"
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <thread>

namespace fw {
struct Simulation {
    static bool pending(const StudioBridge& bridge) { return bridge.comparing.valid(); }
    static Matrix effective(StudioBridge& bridge) {
        if (!bridge.test || !bridge.probing()) throw std::runtime_error("expected isolated probe");
        return bridge.audio.rehearsalPlan().value();
    }
};
} // namespace fw

namespace {
using namespace fw;
using namespace fw::audition;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
const std::atomic_bool active{false};

void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

fx::Draft gain(double db) {
    fx::Draft draft;
    check(draft.append(L"gain",0,0,std::array{db}),"gain draft");
    return draft;
}

fx::Draft stream() {
    fx::Draft draft;
    check(draft.append(L"lowshelf",0,0,std::array{105.,-1.}) &&
          draft.append(L"highshelf",1,0,std::array{8200.,1.}) &&
          draft.append(L"compressor",2,0,std::array{-14.,2.,20.,170.,1.,8.}) &&
          draft.append(L"limiter",3,0,std::array{-2.,110.}),"programme candidate");
    return draft;
}

Matrix interview() {
    Matrix mix;
    mix.inputs = 5;
    mix.outputs = 4;
    constexpr int gains[] = {-4,-6,-6,-9,-14};
    for (unsigned i = 0; i < mix.inputs; ++i) {
        const float level = std::pow(10.f,(gains[i] - 6) / 20.f);
        for (unsigned j = 0; j < mix.outputs; ++j)
            if ((!j || i != 3) && !(j == 2 && i == 1) && !(j == 3 && i == 2))
                mix.sends[i][j] = {level,level};
    }
    check(mix.effects.attach(0,1,gain(-3)) && mix.effects.attach(fx::bus,1,gain(-6)),"A2 inserts");
    return mix;
}

Clips fixture(unsigned count) {
    Clips clips;
    clips[1].latency = 37;
    clips[2].latency = 480;
    for (auto& clip : clips) {
        clip.samples.resize(clip.latency);
        for (unsigned i = 0; i < count; ++i) {
            const float v = i == 5200 ? 0.8f : float(0.12 * std::sin(i * std::numbers::pi / 24));
            clip.samples.push_back({v,v});
        }
    }
    return clips;
}

void expectFailure(Clips clips, Problem reason) {
    auto result = match(std::move(clips),active);
    check(result.problem == reason && result.bus().empty() && !result.select(0),"failed comparison must be empty");
}

void alignment() {
    auto aligned = match(fixture(rate+71),active);
    check(aligned.problem == Problem::none && aligned.bus().size() == rate,"common 100 ms span");
    for (const auto& clip : aligned.results()) {
        check(clip.samples.at(5200).l == 0.8f &&
              std::memcmp(aligned.bus().data(),clip.samples.data(),aligned.bus().size_bytes()) == 0,
              "latency-compensated impulse");
    }
    auto hot = fixture(rate);
    // Two adjacent equal samples at the very end. The FIR tail exceeds the sample peak.
    for (auto& clip : hot) {
        clip.samples.back() = {0.88f,0.88f};
        clip.samples[clip.samples.size()-2] = {0.88f,0.88f};
    }
    auto safe = match(std::move(hot),active);
    check(safe.problem == Problem::none,"crest measurement");
    for (const auto& clip : safe.results()) {
        check(clip.trim < -0.5 && std::abs(clip.peak+1.1) < 0.001,"shared true peak margin");
        auto meter = std::make_unique<ProgrammeMeter>(1);
        meter->consume(clip.samples,0);
        check(std::abs(meter->finishPeak().value()-clip.peak) < 1e-6,"verify last fractional peak");
    }
    std::cout << "aligned 0/37/480, error 0 frames; crest trim " << safe.results()[0].trim
              << " dB, peak " << safe.results()[0].peak << " dBTP\n";
    expectFailure(fixture(rate*4/10-1),Problem::shortClip);
    check(match(fixture(rate*4/10),active).problem == Problem::none,"400 ms minimum");
    auto muted = fixture(rate);
    for (auto& frame : muted[1].samples) frame = {};
    expectFailure(std::move(muted),Problem::silent);
    auto quiet = fixture(rate);
    for (auto& f : quiet[2].samples) f = {f.l*0.0001f,f.r*0.0001f};
    expectFailure(std::move(quiet),Problem::silent);
    auto damaged = fixture(rate);
    damaged[0].samples.back().r = std::numeric_limits<float>::quiet_NaN();
    expectFailure(std::move(damaged),Problem::invalid);
    auto invalid = fixture(rate);
    invalid[1].latency = rate+1;
    expectFailure(std::move(invalid),Problem::invalid);
    // Attenuation to the quiet reference moves the softer half of B below
    // the absolute gate. A predicted linear match would be wrong here.
    auto gated = fixture(length);
    for (auto& clip : gated) {
        for (unsigned i = 0; i < length; ++i) {
            const auto v = float(std::sin(i * std::numbers::pi / 24));
            const float amplitude = &clip == &gated[2] ? (i < length/2 ? 0.1f : 0.03f) : 0.00045f;
            clip.samples[i+clip.latency] = {v*amplitude,v*amplitude};
        }
    }
    expectFailure(std::move(gated),Problem::mismatch);
}

void isolation() {
    auto plan = interview();
    const std::atomic_bool stop{true};
    check(render(plan,stream(),stop).problem == Problem::cancelled,"cancel");
    auto result = render(plan,stream(),active);
    check(result.index() == 1 && result.bus().size() == length && !result.select(3),"A by default");
    const auto& rows = result.results();
    check(std::abs(rows[1].original-rows[0].original+6) < 0.001 &&
          std::abs(rows[0].trim+6) < 0.001 && !rows[1].trim,"keep send, bypass only bus");
    check(rows[2].envelope != rows[0].envelope,"distinct candidate");
    for (const auto& row : rows) {
        check(row.trim <= 0 && row.peak <= ceiling && std::abs(row.matched-rows[1].matched) < 0.001,"matched output");
    }
    for (unsigned i = 0; i < rows.size(); ++i)
        check(result.select(i) && result.bus().data() == rows[i].samples.data(),"private bus selection");
    auto stock = plan;
    stock.effects = {};
    const auto initial = render(stock,stream(),active);
    check(initial.bus().size() == length &&
          std::memcmp(initial.bus().data(),initial.results()[0].samples.data(),initial.bus().size_bytes()) == 0,
          "empty A2 rack shares the dry rendering");
    for (auto& send : plan.sends) send[1] = {};
    check(render(plan,stream(),active).problem == Problem::silent,"A2 disconnected");
    plan.outputs = 1;
    check(render(plan,stream(),active).problem == Problem::invalid,"not interview");
}

void unchangedTaps(const Matrix& before, const Matrix& after) {
    // Render the original and effective post-switch plans through the same
    // post-limiter tap that feeds recording. No files or audio endpoints.
    for (unsigned j = 0; j < 4; ++j) {
        auto control = std::make_unique<Mixer>();
        auto subject = std::make_unique<Mixer>();
        control->apply(before);
        subject->apply(after);
        Probe ref, test;
        std::array<Frame,period> a{}, b{};
        bool audible = false;
        for (unsigned i = 0; i < 75; ++i) {
            ref.tick(*control,5,4,j,a);
            test.tick(*subject,5,4,j,b);
            check(std::memcmp(a.data(),b.data(),sizeof(a)) == 0,"tap changed on select");
            audible |= b.back().l != 0;
        }
        check(audible && !subject->readMeters().resyncs,"valid reference");
    }
}

void listenerProtocol(StudioBridge& bridge, std::vector<json::Value>& events,
                      const json::Value& plan, const Matrix& original, const auto& wait);

void protocol() {
    using json::Value;
    std::vector<Value> events;
    StudioBridge bridge([&](std::wstring_view text) {
        auto event = Value::parse(text);
        const auto& type = event[L"type"].string();
        if (type == L"audition" || type == L"rejected") events.push_back(std::move(event));
    },{},true);
    auto wait = [&](auto predicate) {
        const auto until = Clock::now()+5s;
        while (!predicate() && Clock::now() < until) { std::this_thread::sleep_for(5ms); bridge.poll(); }
        check(predicate(),"bridge timeout");
    };
    auto start = Value::parse(LR"({"action":"start","probe":true,"inputs":["a","b","c","d","e"],
        "outputs":["a","b","c","d"]})");
    Value plan;
    plan.set(L"sends",Value::Array(20,Value::Array{0.2,0.2}));
    plan.set(L"processing",Value::Array(5,Value::Array{false,false,false}));
    plan.set(L"racks",Value::parse(LR"([[0,1,[["gain",0,0,-3]]],[-1,1,[["gain",0,0,-6]]]])"));
    start.set(L"plan",plan);
    auto prepare = [&](int run, int id, int revision) {
        auto msg = Value::parse(LR"({"action":"audition","op":"prepare","rack":[["gain",0,0,6]]})");
        msg.set(L"run",run).set(L"id",id).set(L"revision",revision);
        bridge.request(msg.text());
    };
    auto plain = start;
    bridge.request(plain.set(L"run",1).text());
    wait([&]{return bridge.probing();});
    prepare(1,1,1); // No compare in a generic probe, even at the right dimensions.
    bridge.stop();
    wait([&]{return !bridge.active();});
    bridge.request(start.set(L"run",2).set(L"rehearsal",true).text());
    wait([&]{return bridge.probing();});
    prepare(1,1,1);
    bridge.request(LR"({"action":"audition","op":"prepare","run":2,"id":1,"rack":[["wrong",0,0]],"revision":0})");
    bridge.request(LR"({"action":"audition","op":"prepare","run":2,"id":1,"rack":[["mono",0,0]],"revision":0,"slot":3})");
    check(events.empty() && bridge.probing(),"invalid or stale prepare");
    prepare(2,1,1);
    check(events.size()==1 && events.back()[L"state"].string()==L"changed","stale revision");
    const auto original = Simulation::effective(bridge);
    prepare(2,2,0);
    std::this_thread::sleep_for(60ms);
    bridge.poll(true);
    check(events.size()==1,"suspend background delivery");
    wait([&]{return events.size()>1;});
    const auto& ready = events.back();
    check(ready.size()==8 && ready[L"state"].string()==L"ready" && ready[L"side"].number()==2 &&
          ready[L"frames"].number()==length && ready[L"rows"].size()==3 && ready[L"rows"].at(0).size()==5 &&
          ready[L"bars"].size()==48,"summary only");
    bridge.request(LR"({"action":"audition","op":"select","run":2,"id":1,"side":1})");
    bridge.request(LR"({"action":"audition","op":"select","run":2,"id":2,"side":4})");
    bridge.request(LR"({"action":"audition","op":"select","run":2,"id":2,"side":3})");
    check(events.size()==3 && events.back()[L"side"].number()==3,"selection acknowledgement");
    unchangedTaps(original,Simulation::effective(bridge));
    bridge.request(LR"({"action":"audition","op":"select","run":2,"id":2,"side":1})");
    check(events.size()==4 && events.back()[L"side"].number()==1,"dry acknowledgement");
    unchangedTaps(original,Simulation::effective(bridge));
    events.clear();
    bridge.request(LR"({"action":"audition","op":"prepare","run":2,"id":3,"revision":0,
        "submix":{"protect":true,"levels":[[0,-3],[0,0],[0,0],[0,-60],[0,0]]}})");
    wait([&]{return !events.empty();});
    check(events.back()[L"state"].string()==L"ready" &&
          events.back()[L"rows"].at(2)[L"latency"].number()==240 &&
          events.back()[L"rows"].at(2)[L"programme"][L"output"].number()<=-1,"protected B");
    bridge.request(LR"({"action":"audition","op":"select","run":2,"id":3,"side":3})");
    check(events.size()==2 && events.back()[L"side"].number()==3,"select programme");
    unchangedTaps(original,Simulation::effective(bridge));
    events.clear();
    auto mix = Value::parse(LR"({"action":"mix","run":2,"revision":1})");
    Value silence;
    silence.set(L"sends",Value::Array(20,Value::Array{0.,0.})).set(L"processing",plan[L"processing"]);
    bridge.request(mix.set(L"plan",silence).text());
    bridge.request(LR"({"action":"audition","op":"select","run":2,"id":3,"side":1})");
    check(events.size()==1 && events.back()[L"state"].string()==L"changed","invalidate on mix");
    bridge.request(LR"({"action":"audition","op":"prepare","run":2,"id":4,"revision":1,
        "submix":{"protect":true,"levels":[[-30,12],[0,12],[0,12],[0,12],[0,12]]}})");
    wait([&]{return events.size()>1;});
    check(events.back()[L"state"].string()==L"silent" && events.back().size()==4,"silent bus");
    prepare(2,5,1);
    bridge.request(LR"({"action":"audition","op":"close","run":2,"id":5})");
    prepare(2,6,1);
    check(events.size()==3 && events.back()[L"state"].string()==L"busy","single pending job");
    bridge.stop();
    wait([&]{return !bridge.active();});
    check(events.size()==3 && !bridge.recording() && !bridge.timer(false),"no late delivery or timer");
    listenerProtocol(bridge,events,plan,original,wait);
}

void listenerProtocol(StudioBridge& bridge, std::vector<json::Value>& events,
                      const json::Value& plan, const Matrix& original, const auto& wait) {
    using json::Value;
    // Start a fresh Interview with every send open, including both risky
    // guest sends and the return. A new run resets the generation fence.
    events.clear();
    auto next = Value::parse(LR"({"action":"start","probe":true,"rehearsal":true,"run":3,
        "inputs":["a","b","c","d","e"],"outputs":["a","b","c","d"]})");
    bridge.request(next.set(L"plan",plan).text());
    wait([&]{return bridge.probing() && !Simulation::pending(bridge);});
    auto guest = [](double listener, bool protect = false) {
        Value result;
        result.set(L"listener",listener).set(L"protect",protect)
            .set(L"levels",Value::Array(5,Value::Array{0.,3.}));
        return result;
    };
    int id = 0, revision = 0;
    auto lock = [&](const Value& submix) {
        Value msg;
        msg.set(L"action",L"audition").set(L"op",L"prepare").set(L"run",3)
           .set(L"id",++id).set(L"revision",revision).set(L"submix",submix);
        bridge.request(msg.text());
    };
    auto select = [&](int generation) {
        Value msg;
        msg.set(L"action",L"audition").set(L"op",L"select").set(L"run",3)
           .set(L"id",generation).set(L"side",3);
        bridge.request(msg.text());
    };
    auto refusal = [&](const wchar_t* reason) {
        check(events.size()==1 && events.back().size()==4 && events.back()[L"id"].number()==id &&
              events.back()[L"state"].string()==reason && bridge.probing(),"unsafe comparison accepted");
        events.clear();
        select(id-1);
        select(id);
        check(events.empty(),"stale comparison survived refusal");
    };
    auto room = [](bool pre=false) {
        Value settings;
        settings.set(L"pre",pre).set(L"sends",Value::Array{-12,-15,-18}).set(L"delayMs",20).set(L"decay",50);
        return settings;
    };
    auto echo = [](bool pre=false,int same=120,int cross=210,int f1=30,int f2=15) {
        Value settings;
        settings.set(L"pre",pre).set(L"sends",Value::Array{-12,-9,-6}).set(L"sameMs",same)
            .set(L"crossMs",cross).set(L"sameFeedback",f1).set(L"crossFeedback",f2);
        return settings;
    };
    auto early = [](bool pre=false) {
        Value settings;
        settings.set(L"pre",pre).set(L"sends",Value::Array{-15,-12,-9});
        return settings;
    };
    auto verify = [&](unsigned listener, DuckMode mode = DuckMode::off, bool wet=false, bool repeats=false,
                      bool reflections=false) {
        auto settings = guest(listener);
        const bool duck = mode!=DuckMode::off;
        if (duck) settings.set(L"duck",true);
        if (mode==DuckMode::mid500) settings.set(L"duckHz",500);
        if (wet) settings.set(L"room",room(listener==3));
        if (repeats) settings.set(L"echo",echo(listener==4));
        if (reflections) settings.set(L"early",early(listener==3));
        lock(settings);
        wait([&]{return !events.empty();});
        const auto& ready = events.back();
        check(events.size()==1 && ready[L"state"].string()==L"ready" && ready[L"id"].number()==id &&
              ready[L"side"].number()==2 && ready[L"rows"].at(2)[L"latency"].number()==0,"wrong generation");
        const auto& proof = ready[L"rows"].at(2)[L"programme"];
        if (mode==DuckMode::mid500) check(proof[L"duckHz"].number()==500,"missing EQ confirmation");
        else check(!proof.find(L"duckHz"),"unexpected EQ state");
        check(proof[L"listener"].number()==listener &&
              proof[L"excluded"].number()==(listener==3 ? 10 : listener==4 ? 12 : 0),"wrong exclusion");
        if (duck) {
            check(proof[L"voiceKeys"].number()==(listener==3 ? 5 : listener==4 ? 3 : 7) &&
                  proof[L"duckReduction"].number()>0 && proof[L"duckReduction"].number()<=12,"trigger proof");
        } else check(!proof.find(L"voiceKeys") && !proof.find(L"duckReduction"),"unexpected duck");
        if (wet) {
            const auto& result=proof[L"room"];
            check(result[L"mask"].number()==(listener==3 ? 5 : listener==4 ? 3 : 7) &&
                  result[L"pre"].boolean()==(listener==3) && result[L"delayMs"].number()==20 &&
                  result[L"decay"].number()==50 && result[L"sends"].text()==L"[-12,-15,-18]" &&
                  result[L"peakDb"].number()>-90 && !result[L"truncated"].boolean(),"wet proof");
        } else check(!proof.find(L"room"),"unexpected wet path");
        if (repeats) {
            const auto& result=proof[L"echo"];
            check(result[L"mask"].number()==(listener==3 ? 5 : listener==4 ? 3 : 7) &&
                  result[L"pre"].boolean()==(listener==4) && result[L"sameMs"].number()==120 &&
                  result[L"crossMs"].number()==210 && result[L"sameFeedback"].number()==30 &&
                  result[L"crossFeedback"].number()==15 && result[L"sends"].text()==L"[-12,-9,-6]" &&
                  result[L"peakDb"].number()>-90 && !result[L"truncated"].boolean(),"echo proof");
        } else check(!proof.find(L"echo"),"unexpected echo path");
        if (reflections) {
            const auto& result=proof[L"early"];
            check(result[L"mask"].number()==(listener==3 ? 5 : listener==4 ? 3 : 7) &&
                  result[L"pre"].boolean()==(listener==3) && result[L"frames"].number()==4096 &&
                  result[L"hz"].number()==48000 && result[L"taps"].number()==64 &&
                  result[L"sends"].text()==L"[-15,-12,-9]" && result[L"peakDb"].number()>-90 &&
                  !result[L"truncated"].boolean(),"IR proof");
        } else check(!proof.find(L"early"),"unexpected IR path");
        select(id-1);
        select(id);
        check(events.size()==2 && events.back()[L"side"].number()==3,"stale or missing B select");
        unchangedTaps(original,Simulation::effective(bridge));
        events.clear();
    };
    verify(1);
    verify(3);
    verify(4);
    for (auto mode : {DuckMode::full,DuckMode::mid500})
        for (unsigned listener : {1u,2u,3u,4u}) verify(listener,mode);
    for (unsigned listener : {1u,2u,3u,4u}) verify(listener,DuckMode::mid500,true);
    verify(4,DuckMode::off,true);
    for (unsigned listener : {1u,2u,3u,4u}) verify(listener,DuckMode::mid500,true,true);
    verify(3,DuckMode::off,false,true);
    for (unsigned listener : {1u,2u,3u,4u}) verify(listener,DuckMode::mid500,true,true,true);
    verify(3,DuckMode::off,false,false,true);
    lock(guest(3).set(L"duck",true).set(L"duckHz",500).set(L"room",room()).set(L"echo",echo()).set(L"early",early()));
    lock(guest(4).set(L"duck",true)); // Cancel the first job, never run two or expose the old bus.
    refusal(L"busy");
    wait([&]{return !Simulation::pending(bridge);});
    check(events.empty(),"cancelled delivery");
    verify(4);
    for (const auto& bad : {guest(0),guest(3.5),guest(5),guest(3,true),guest(4,true)}) {
        lock(bad);
        refusal(L"unsafe");
    }
    for (const auto field : {L"device",L"excluded",L"returns",L"busLinks",L"voiceKeys",L"duck"}) {
        auto bad = guest(3);
        lock(bad.set(field,0));
        refusal(L"unsafe");
    }
    for (const auto& hz : {Value(50),Value(500.1),Value(-500),Value(L"500"),Value(true)}) {
        lock(guest(3).set(L"duck",true).set(L"duckHz",hz));
        refusal(L"unsafe");
    }
    lock(guest(3).set(L"duckHz",500));
    refusal(L"unsafe");
    lock(guest(4).set(L"duck",false).set(L"duckHz",500));
    refusal(L"unsafe");
    for (const auto* malformed : {
        LR"({"pre":0,"sends":[0,0,0],"delayMs":0,"decay":10})",
        LR"({"pre":false,"sends":[0,0,0,0],"delayMs":0,"decay":10})",
        LR"({"pre":false,"sends":[0,0,1],"delayMs":0,"decay":10})",
        LR"({"pre":false,"sends":[0,0,-61],"delayMs":0,"decay":10})",
        LR"({"pre":false,"sends":[0,0,0],"delayMs":101,"decay":10})",
        LR"({"pre":false,"sends":[0,0,0],"delayMs":-1,"decay":10})",
        LR"({"pre":false,"sends":[0,0,0],"delayMs":0,"decay":10.5})",
        LR"({"pre":false,"sends":[0,0,0],"delayMs":0,"decay":81})",
        LR"({"pre":false,"sends":[0,0,0],"delayMs":0,"decay":10,"mask":7})"}) {
        lock(guest(3).set(L"room",Value::parse(malformed)));
        refusal(L"unsafe");
    }
    // A2 host has a send insert. A pre-adjustment tap cannot undo it.
    lock(guest(2).set(L"room",room(true)));
    wait([&]{return !events.empty();});
    refusal(L"noRoomPath");
    lock(guest(2).set(L"echo",echo(true)));
    wait([&]{return !events.empty();});
    refusal(L"noEchoPath");
    lock(guest(2).set(L"early",early(true)));
    wait([&]{return !events.empty();});
    refusal(L"noEarlyPath");
    for (const auto* malformed : {
        LR"({"pre":false,"sends":[0,0,0],"ir":[0,1]})",
        LR"({"pre":false,"sends":[0,0,0],"path":"fixture"})",
        LR"({"pre":false,"sends":[0,0,0],"frames":4097})",
        LR"({"pre":0,"sends":[0,0,0]})",
        LR"({"pre":true,"sends":[0,-10.1,0]})",
        LR"({"pre":false,"sends":[0,0,-61]})",
        LR"({"pre":false,"sends":[0,0,0,0]})"}) {
        lock(guest(3).set(L"early",Value::parse(malformed)));
        refusal(L"unsafe");
    }
    Value anonymous;
    lock(anonymous.set(L"protect",false).set(L"levels",Value::Array(5,Value::Array{0.,3.})).set(L"early",early()));
    refusal(L"unsafe");
    for (const auto& bad : {echo(false,19),echo(false,120,501),echo(false,120,210,46),
                            echo(false,120,210,15,-1),echo(false,120,210,30,46)}) {
        lock(guest(4).set(L"echo",bad));
        refusal(L"unsafe");
    }
    lock(guest(3).set(L"echo",echo().set(L"return",L"OBS")));
    refusal(L"unsafe");
    lock(guest(3).set(L"echo",room()));
    refusal(L"unsafe");
    auto replace = [&](const Value& matrix) {
        Value update;
        update.set(L"action",L"mix").set(L"run",3).set(L"revision",++revision).set(L"plan",matrix);
        bridge.request(update.text());
    };
    auto delayed = plan;
    replace(delayed.set(L"syncMs",Value::Array{0.,17.,25.,250.}));
    const auto isolated = Simulation::effective(bridge);
    for (const auto& alignment : isolated.alignment)
        check(!alignment.storage && !alignment.frames,"output ring escaped the worker");
    for (auto mode : {DuckMode::full,DuckMode::mid500}) {
        verify(2,mode);
        verify(3,mode);
    }
    for (unsigned listener : {2u,3u,4u}) verify(listener,DuckMode::mid500,true,true,true);
    replace(plan);
    refusal(L"changed"); // Changing output alignment also invalidates the selected preview.
    for (const auto field : {L"busLinks",L"returns",L"sidechain"}) {
        auto unknown = plan;
        replace(unknown.set(field,Value::parse(LR"([["A2","A1"],["A1","A3"]])")));
        lock(guest(3).set(L"duck",true));
        refusal(L"unsafe");
        lock(guest(3).set(L"duck",true).set(L"duckHz",500));
        refusal(L"unsafe");
        lock(guest(3).set(L"room",room()));
        refusal(L"unsafe");
        lock(guest(4).set(L"room",room()).set(L"echo",echo()));
        refusal(L"unsafe");
        lock(guest(3).set(L"early",early()));
        refusal(L"unsafe");
        check(!Simulation::pending(bridge),"unsafe job launched");
    }
    Value noPlayer;
    auto sends = plan[L"sends"].array();
    sends[4*4+2] = Value::Array{0.,0.};
    noPlayer.set(L"sends",sends).set(L"processing",plan[L"processing"]);
    replace(noPlayer);
    lock(guest(3).set(L"duck",true));
    wait([&]{return !events.empty();});
    refusal(L"noDuckPath");
    lock(guest(3).set(L"duck",true).set(L"duckHz",500));
    wait([&]{return !events.empty();});
    refusal(L"noDuckPath");
    replace(plan);
    verify(3);
    bridge.stop();
    wait([&]{return !bridge.active();});
    check(!bridge.recording() && !bridge.timer(false),"comparison survived stop");
}

void benchmark() {
    const auto plan = interview();
    const auto candidate = stream();
    std::cout << "round,render_and_verify_ms,1000_select_us,spread_LU,peak_dBTP,PCM_bytes,checksum\n";
    for (unsigned round = 1; round <= 5; ++round) {
        const auto start = Clock::now();
        auto result = render(plan,candidate,active);
        const auto ready = Clock::now();
        check(result.problem == Problem::none,"bench comparison");
        double sum = 0;
        for (unsigned n = 0; n < 1000; ++n) {
            result.select(n%3);
            sum += result.bus()[(n*311)%length].l;
        }
        const auto done = Clock::now();
        double lo=0, hi=-100, peak=-100;
        for (const auto& c : result.results()) {
            lo=std::min(lo,c.matched);
            hi=std::max(hi,c.matched);
            peak=std::max(peak,c.peak);
        }
        std::cout << round << ',' << std::chrono::duration<double,std::milli>(ready-start).count() << ','
                  << std::chrono::duration<double,std::micro>(done-ready).count() << ',' << hi-lo << ','
                  << peak << ',' << result.bus().size_bytes()*3 << ',' << sum << '\n';
        if (round==5) for (const auto& c : result.results())
            std::cout << "original " << c.original << " trim " << c.trim << " matched " << c.matched
                      << " peak " << c.peak << '\n';
        std::this_thread::sleep_for(50ms);
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        std::cout << std::fixed << std::setprecision(8);
        if (argc==2 && std::string_view(argv[1])=="--bench") benchmark();
        else { alignment(); isolation(); protocol(); }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
