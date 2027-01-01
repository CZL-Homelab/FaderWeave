// SPDX-License-Identifier: AGPL-3.0-only
#include "studio_bridge.hpp"
#include "panel_meters.hpp"
#include "panel_request.hpp"
#include <cmath>
#include <iostream>

static_assert([] {
    fw::PanelMeters meters, second;
    if (meters.interval(0,true) || meters.interval(35,true)!=35 || meters.interval(250,true)!=125) return false;
    if (!meters.receive(L"deck-watch:off",true) || meters.watching(true) || meters.interval(250,true)!=250) return false;
    if (meters.receive(L"deck-watch:other",true) || meters.watching(true)) return false;
    if (second.receive(L"deck-watch:off",true,true) || meters.receive(L"deck2-watch:on",true)) return false;
    const auto period = [&](bool visible, bool phone = false) {
        return meters.interval(250,true,second.watching(visible,phone));
    };
    if (period(true)!=125 || period(false)!=250 || period(false,true)!=125) return false;
    if (!second.receive(L"deck2-watch:off",true,true) || period(true)!=250) return false;
    if (!second.receive(L"deck2-watch:on",true,true) || period(true)!=125) return false;
    if (!meters.receive(L"deck-watch:on",true) || period(true)!=125) return false;
    meters.receive(L"deck-watch:off",true);
    if (!meters.watching(false,true) || meters.interval(250,true,true)!=125) return false;
    meters.reset();
    if (meters.watching(false) || !meters.watching(true)) return false;
    meters.receive(L"deck-watch:off",false);
    return meters.watching(true) && meters.receive(L"deck-watch:on",true) && meters.interval(250,false)==250;
}(), "Only visible meter consumers can increase the background poll rate");

static void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static bool programmeControl() {
    using fw::json::Value;
    unsigned epoch = 0, messages = 0;
    bool invalid = false;
    fw::StudioBridge bridge([&](std::wstring_view text) {
        const auto data = Value::parse(text);
        if (data[L"type"].string() == L"rejected") invalid = true;
        if (data[L"type"].string() != L"programme") return;
        ++messages;
        epoch = static_cast<unsigned>(data[L"epoch"].number());
        if (data.size() != 10 || data[L"run"].number() != 2 || data[L"incomplete"].boolean() ||
            data[L"ticks"].number() < 1 || data[L"truePeak"].number() < data[L"sample"].number()) invalid = true;
    }, {}, true);
    const auto request = Value::parse(LR"({"action":"start","probe":true,"inputs":["a","b","c","d","e"],
        "outputs":["a","b","c","d"]})");
    Value plan;
    plan.set(L"sends",Value::Array(20,Value::Array{0.2,0.2}));
    plan.set(L"processing",Value::Array(5,Value::Array{false,false,false}));
    for (int run : {1,2}) {
        auto start = request;
        start.set(L"plan",plan);
        start.set(L"run",run);
        start.set(L"rehearsal",run == 2);
        bridge.request(start.text());
        for (int tick = 0; tick < 400 && !bridge.running(); ++tick) { pause(5); bridge.poll(); }
        if (!bridge.probing()) return false;
        bridge.request(LR"({"action":"programme","run":1,"epoch":9,"enabled":true})");
        bridge.request(LR"({"action":"programme","run":2,"epoch":8,"enabled":true,"slot":3})");
        bridge.request(LR"({"action":"programme","run":2,"epoch":7,"enabled":"yes"})");
        if (run == 2) {
            bridge.request(LR"({"action":"programme","run":2,"epoch":2,"enabled":true})");
            bridge.request(LR"({"action":"programme","run":2,"epoch":1,"enabled":false})");
            for (int i = 0; i < 8; ++i) { pause(25); bridge.poll(true); }
            if (messages) return false;
            for (int tick = 0; tick < 400 && !messages; ++tick) { pause(5); bridge.poll(); }
            if (epoch != 2 || invalid) return false;
            bridge.request(LR"({"action":"programme","run":2,"epoch":3,"enabled":false})");
        }
        const auto before = messages;
        for (int i = 0; i < 10; ++i) { pause(20); bridge.poll(); }
        if (messages != before || !bridge.probing() || invalid) return false;
        bridge.stop();
        for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
        if (bridge.active()) return false;
    }
    return true;
}

static bool compressorLevels() {
    using fw::json::Value;
    unsigned seen = 0;
    bool invalid = false;
    fw::StudioBridge bridge([&](std::wstring_view text) {
        if (text.find(L"levels") == text.npos) return;
        const auto data = Value::parse(text);
        const auto* comp = data.find(L"compressor");
        if (!comp) { invalid = true; return; }
        const auto& entries = comp->array();
        if (entries.size() != 2) { invalid = true; return; }
        const auto checkEntry = [&](const Value& entry, bool live) {
            const auto& pair = entry.array();
            if (pair.size() != 2) { invalid = true; return; }
            const auto db = pair.at(0).number();
            if (!std::isfinite(db) || db > 0.0 || db < -60.0 || pair.at(1).boolean() != live ||
                (!live && db != 0.0)) invalid = true;
        };
        // Input x compresses and reports its actual reduction; input y is
        // off and reports unavailable.
        checkEntry(entries.at(0), true);
        checkEntry(entries.at(1), false);
        ++seen;
    }, {}, true);
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x","y"],"outputs":["z"],
        "plan":{"sends":[[1,1],[1,1]],"processing":[[false,false,true],[false,false,false]]}})");
    if (!bridge.active()) return false;
    for (int tick = 0; tick < 400 && seen < 3; ++tick) { pause(5); bridge.poll(); }
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return seen >= 3 && !invalid && !bridge.active();
}

int main() {
    if (!programmeControl()) return 20;
    if (!compressorLevels()) return 22;
    int rejected = 0, levels = 0, events = 0;
    int measured = 0, inspected = 0;
    if (!fw::panelRequest(std::wstring(256,L'{')) || fw::panelRequest(std::wstring(257,L'{'))) return 90;
    std::wstring layout=LR"({"panel":"save",)";
    layout.resize(512,L' ');
    if (!fw::panelRequest(layout) || fw::panelRequest(layout+L" ")) return 91;
    fw::StudioBridge bridge([&](std::wstring_view value) {
        if (value.find(L"rejected") != value.npos) ++rejected;
        if (value.find(L"levels") != value.npos) {
            const auto data = fw::json::Value::parse(value);
            if (data[L"fullScale"].number() == 0) ++levels;
            if (const auto* capture = data.find(L"capture")) {
                if ((*capture)[L"selection"].number()!=17 || !(*capture)[L"packet"].boolean() ||
                    (*capture)[L"raw"].number()!=(*capture)[L"processed"].number())
                    throw std::logic_error("Capture interval or subscription mismatch");
                ++inspected;
            }
            if (const auto* load = data.find(L"workerLoad")) {
                if (load->number() < 0 || load->number() > 100) throw std::logic_error("Bad worker load");
                ++measured;
            }
        }
        if (value.find(L"\"hotkey\"") != value.npos) ++events;
    }, {}, true);
    bridge.request(LR"({"action":"devices"})");
    bridge.request(LR"({"action":"start","run":1,"probe":false})");
    bridge.request(LR"({"action":"observe","id":1})");
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[500,1]],"processing":[[false,false,false]]}})");
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[],"processing":[[false,false,false]]}})");
    if (rejected != 5 || bridge.active()) return 1;
    // An object with the expected number of entries is not a list of channels.
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":{"x":1},"outputs":["y"],"plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})");
    if (rejected != 6 || bridge.active()) return 1;
    rejected = 5;
    constexpr auto start = LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})";
    bridge.request(start);
    if (!bridge.active()) return 2;
    for (int tick = 0; tick < 400 && levels < 2; ++tick) { pause(5); bridge.poll(); }
    if (!levels || measured || inspected) return 3;
    bridge.request(LR"({"action":"inspectInput","run":1,"selection":17})");
    bridge.request(LR"({"action":"inspectInput","run":2,"selection":33})");
    bridge.request(LR"({"action":"inspectInput","run":1,"selection":"bad"})");
    for (int i=0; i<400 && !inspected; ++i) { pause(5); bridge.poll(); }
    if (!inspected || !bridge.running()) return 31;
    bridge.request(LR"({"action":"inspectInput","run":1,"selection":0})");
    inspected=0;
    bridge.request(LR"({"action":"panelLoad","run":1,"enabled":true})");
    for (int i = 0; i < 400 && !measured; ++i) { pause(5); bridge.poll(); }
    if (!measured) return 20;
    bridge.request(LR"({"action":"panelLoad","run":1,"enabled":false})");
    bridge.request(LR"({"action":"panelLoad","run":2,"enabled":true})");
    bridge.request(LR"({"action":"panelLoad","run":1,"enabled":"yes"})");
    bridge.request(LR"({"action":"panelLoad","run":1,"slot":2})");
    measured = 0;
    for (int i = 0; i < 25; ++i) { pause(5); bridge.poll(); }
    if (measured) return 21;
    bridge.request(LR"({"action":"mix","run":1,"revision":2,"plan":{"sends":[[0,0]],"processing":[[false,true,false]]}})");
    bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":null})");
    bridge.request(LR"({"action":"mix","run":2,"revision":1,"plan":null})");
    if (rejected != 5) return 4;
    bridge.request(LR"({"action":"stop"})");
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    if (bridge.active() || inspected) return 5;
    bridge.request(start);
    if (bridge.active() || rejected != 6) return 6;

    const std::wstring prefix = LR"({"action":"start","run":2,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[1,1]],)";
    const auto invalid = [&](const std::wstring& fields) {
        const int before = rejected;
        bridge.request(prefix + fields + L"}}");
        return rejected == before + 1 && !bridge.active();
    };
    for (const auto fields : {
        LR"("processing":[[false,false,false,true]])",
        LR"("processing":[[false,false,false,true,1]])",
        LR"("processing":[[false,false,false]],"syncMs":[-1])",
        LR"("processing":[[false,false,false]],"syncMs":[251])",
        LR"("processing":[[false,false,false]],"syncMs":[1.5])",
        LR"("processing":[[false,false,false]],"syncMs":[])",
        LR"("processing":[[false,false,false]],"busMono":[])",
        LR"("processing":[[false,false,false]],"busSwap":[0])",
        LR"("processing":[[false,false,false]],"busMono":[true],"busSwap":[true])"
    }) if (!invalid(fields)) return 7;
    const std::wstring withGate = LR"("processing":[[false,true,false,true,true,)";
    for (const auto shape : {
        LR"({"threshold":-30,"attack":1,"hold":2,"release":3})",
        LR"({"threshold":-9,"attack":1,"hold":2,"release":3,"damping":-60})",
        LR"({"threshold":-30,"attack":1001,"hold":2,"release":3,"damping":-60})",
        LR"({"threshold":-30,"attack":1,"hold":5001,"release":3,"damping":-60})",
        LR"({"threshold":-30,"attack":1,"hold":2,"release":-1,"damping":-60})",
        LR"({"threshold":-30,"attack":1,"hold":2,"release":3,"damping":-61})"
    }) if (!invalid(withGate + shape + L"]]")) return 8;

    const int failures = rejected;
    levels = 0;
    bridge.request(LR"({"action":"start","run":2,"probe":true,"inputs":["x"],
        "outputs":["a","b","c","d","e","f","g","h"],"plan":{
        "sends":[[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1]],
        "processing":[[false,true,false,true,true,{"threshold":-60,"attack":0,"hold":5000,"release":5000,"damping":-10}]],
        "syncMs":[0,12,0,0,0,0,0,250],
        "busMono":[false,false,false,false,false,false,true,false],
        "busSwap":[false,false,false,false,false,false,false,true]}})");
    for (int tick = 0; tick < 400 && !levels && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    if (!levels || rejected != failures) return 9;
    bridge.request(LR"({"action":"mix","run":2,"revision":1,"plan":{
        "sends":[[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1]],
        "processing":[[false,false,false,false,true]]}})");
    if (!bridge.active() || rejected != failures) return 10;
    if (bridge.timer(false) != 35 || bridge.timer(true) != 250) return 12;
    levels = 0;
    for (int i=0; i<6; ++i) { pause(8); bridge.poll(true); }
    if (levels) return 13;
    // Isolated hosts simulate a registration conflict and never touch Windows keys.
    bridge.request(LR"({"action":"hotkeys","run":2,"epoch":1,"keys":["Ctrl+F7"],"toggle":"Ctrl+F7","slot":1,"muted":false})");
    if (bridge.registered() || bridge.conflicts()!=1 || bridge.muted()!=0) return 14;
    bridge.trayToggle();
    if (events!=1 || bridge.muted()!=-1 || bridge.timer(true)!=35) return 15;
    bridge.request(LR"({"action":"keyState","run":1,"epoch":1,"serial":1,"muted":true})");
    bridge.request(LR"({"action":"keyState","run":2,"epoch":2,"serial":1,"muted":true})");
    bridge.request(LR"({"action":"keyState","run":2,"epoch":1,"serial":2,"muted":true})");
    if (bridge.muted()!=-1) return 16;
    bridge.request(LR"({"action":"mix","run":2,"revision":2,"plan":{
        "sends":[[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0]],
        "processing":[[false,false,false]]}})");
    bridge.request(LR"({"action":"keyState","run":2,"epoch":1,"serial":1,"muted":true})");
    if (bridge.muted()!=1 || bridge.timer(true)!=250) return 17;
    bridge.request(LR"({"action":"hotkeys","run":2,"epoch":1,"keys":[],"toggle":"","muted":false})");
    if (bridge.muted()!=1 || rejected != failures) return 18;
    bridge.request(LR"({"action":"stop"})");
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    if (bridge.active()) return 11;
    bridge.trayToggle();
    if (bridge.muted()!=-1 || events!=1 || bridge.timer(true) || bridge.timer(false) || bridge.conflicts()) return 19;
    std::cout << "Bridge isolation, bounds, stale updates, channel modes, gate parameters, compressor readings and meters passed.\n";
}
