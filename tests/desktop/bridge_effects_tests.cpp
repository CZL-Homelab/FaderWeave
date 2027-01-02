// SPDX-License-Identifier: AGPL-3.0-only
#include "studio_bridge.hpp"
#include <iostream>

static void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }


// FX compressor readings reach the levels message keyed by rack and node
// position, from the compressor's actual gain. Removing the node empties
// its rack entry instead of leaving a stale number.
bool fxCompressorLevels() {
    using fw::json::Value;
    unsigned seen = 0, live = 0;
    bool invalid = false, emptied = false;
    fw::StudioBridge bridge([&](std::wstring_view text) {
        if (text.find(L"levels") == text.npos) return;
        const auto data = Value::parse(text);
        const auto* fx = data.find(L"fxCompressor");
        if (!fx) { invalid = true; return; }
        const auto& sources = fx->array();
        if (sources.size() != 2) { invalid = true; return; } // one input + bus
        const auto& rack = sources.at(0).array().at(0).array();
        if (rack.size() > 1) { invalid = true; return; }
        if (rack.empty()) { emptied = true; return; }
        const auto& entry = rack.at(0).array();
        if (entry.size() != 3 || entry.at(2).number() != 0.0) { invalid = true; return; }
        const auto db = entry.at(0).number();
        if (!std::isfinite(db) || db > 0.0 || db < -60.0) { invalid = true; return; }
        if (entry.at(1).boolean()) { ++live; if (db > 0.0) invalid = true; }
        else if (db != 0.0) invalid = true;
        ++seen;
    }, {}, true);
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],
        "plan":{"sends":[[1,1]],"processing":[[false,false,false]],
        "racks":[[0,0,[["compressor",0,0,-20,2,0,100,0,0]]]]}})");
    if (!bridge.active()) return false;
    for (int tick = 0; tick < 400 && seen < 3; ++tick) { pause(5); bridge.poll(); }
    bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":{"sends":[[1,1]],
        "processing":[[false,false,false]]}})");
    for (int tick = 0; tick < 400 && !emptied; ++tick) { pause(5); bridge.poll(); }
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return seen >= 3 && live > 0 && emptied && !invalid && !bridge.active();
}


// A plan update that deletes a send compressor and creates a new bus
// compressor reusing its DSP slot must not report the old live reduction
// for the new node between the request and the worker's next publication.
bool fxCompressorPlanSwitch() {
    using fw::json::Value;
    for (int round = 0; round < 3; ++round) {
        int phase = 0;
        unsigned oldLive = 0, stale = 0, fresh = 0, invalid = 0;
        fw::StudioBridge bridge([&](std::wstring_view text) {
            if (text.find(L"levels") == text.npos) return;
            const auto data = Value::parse(text);
            const auto* fx = data.find(L"fxCompressor");
            if (!fx) { if (phase) ++invalid; return; }
            const auto& sources = fx->array();
            if (sources.size() != 2) { ++invalid; return; }
            const auto& rack = sources.at(phase ? 1 : 0).array().at(0).array();
            if (rack.empty()) return;
            if (rack.size() != 1) { ++invalid; return; }
            const auto& entry = rack.at(0).array();
            if (entry.size() != 3 || entry.at(2).number() != 0.0) { ++invalid; return; }
            const double db = entry.at(0).number();
            const bool live = entry.at(1).boolean();
            if (!std::isfinite(db) || db > 0.0 || db < -60.0 || (!live && db != 0.0)) {
                ++invalid;
                return;
            }
            if (!phase) { if (live && db < -10.0) ++oldLive; }
            else if (live && db < -1.0) ++stale;
            else if (live && db > -0.05 && db < 0.05) ++fresh;
        }, {}, true);
        bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],
            "plan":{"sends":[[1,1]],"processing":[[false,false,false]],
            "racks":[[0,0,[["compressor",0,0,-50,20,0,1,0,0]]]]}})");
        if (!bridge.active()) return false;
        for (int tick = 0; tick < 400 && oldLive < 3; ++tick) { pause(5); bridge.poll(); }
        if (oldLive < 3) return false;
        // Let one old-plan publication reach Session::report before the mix.
        pause(45);
        phase = 1;
        bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":{"sends":[[1,1]],
            "processing":[[false,false,false]],
            "racks":[[-1,0,[["compressor",0,0,-20,1,0,100,0,0]]]]}})");
        bridge.poll();
        for (int tick = 0; tick < 400 && fresh < 3; ++tick) { pause(5); bridge.poll(); }
        bridge.stop();
        for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
        if (fresh < 3 || stale || invalid || bridge.active()) return false;
    }
    return true;
}

// Removing one route's compressor must not erase the untouched route's
// live reading once the plan is applied, and the removed rack must not
// keep reporting the old reduction. The transient Session suppression
// while a plan is pending is intentional; this pins the post-apply peer
// preservation through the real Session and bridge, not just Mixer.
bool fxCompressorPeerPreserved() {
    using fw::json::Value;
    int phase = 0;
    unsigned bothLive = 0, peerLive = 0, removedEmpty = 0, invalid = 0;
    fw::StudioBridge bridge([&](std::wstring_view text) {
        if (text.find(L"levels") == text.npos) return;
        const auto data = Value::parse(text);
        const auto* fx = data.find(L"fxCompressor");
        if (!fx || fx->array().size() != 3) { ++invalid; return; }
        const auto& first = fx->array().at(0).array().at(0).array();
        const auto& second = fx->array().at(1).array().at(1).array();
        struct Reading { bool ok; bool live; double db; };
        const auto liveDb = [&](const Value::Array& rack) {
            if (rack.size() != 1) return Reading{false, false, 0.0};
            const auto& entry = rack.at(0).array();
            if (entry.size() != 3 || !std::isfinite(entry.at(0).number()) ||
                entry.at(0).number() > 0.0 || entry.at(0).number() < -60.0 ||
                (!entry.at(1).boolean() && entry.at(0).number() != 0.0))
                return Reading{false, false, 0.0};
            return Reading{true, entry.at(1).boolean(), entry.at(0).number()};
        };
        if (!phase) {
            const auto a = liveDb(first), b = liveDb(second);
            if (a.ok && b.ok && a.live && b.live && a.db < -10.0 && b.db < -10.0) ++bothLive;
            return;
        }
        if (first.empty()) ++removedEmpty;
        const auto peer = liveDb(second);
        // A not-live peer during the pending window is the intended
        // suppression; only a malformed entry or a live reading that
        // lost its reduction counts as misattribution.
        if (!peer.ok) ++invalid;
        else if (peer.live && peer.db < -10.0) ++peerLive;
        else if (peer.live) ++invalid;
    }, {}, true);
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x","y"],"outputs":["a","b"],
        "plan":{"sends":[[1,1],[0,0],[0,0],[1,1]],"processing":[[false,false,false],[false,false,false]],
        "racks":[[0,0,[["compressor",0,0,-50,20,0,1,0,0]]],[1,1,[["compressor",0,0,-50,20,0,1,0,0]]]]}})");
    if (!bridge.active()) return false;
    for (int tick = 0; tick < 400 && bothLive < 3; ++tick) { pause(5); bridge.poll(); }
    if (bothLive < 3) return false;
    phase = 1;
    bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":{"sends":[[1,1],[0,0],[0,0],[1,1]],
        "processing":[[false,false,false],[false,false,false]],
        "racks":[[1,1,[["compressor",0,0,-50,20,0,1,0,0]]]]}})");
    for (int tick = 0; tick < 400 && (peerLive < 3 || removedEmpty < 3); ++tick) { pause(5); bridge.poll(); }
    bridge.stop();
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { pause(5); bridge.poll(); }
    return peerLive >= 3 && removedEmpty >= 3 && !invalid && !bridge.active();
}
int main() {
    int failures = 0;
    fw::StudioBridge bridge([&](std::wstring_view message) {
        if (message.find(L"rejected") != message.npos) ++failures;
    }, {}, true);
    const std::wstring start = LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[1,1]],"processing":[[false,false,false]],"racks":)";
    for (const auto invalid : {
        LR"(null)", LR"([[]])", LR"([[0,0,[]]])",
        LR"([[1,0,[["swap",0,0]]]])", LR"([[-2,0,[["swap",0,0]]]])",
        LR"([[0,1,[["swap",0,0]]]])", LR"([[-0.5,0,[["swap",0,0]]]])",
        LR"([[0,0,[["invert",0,0]]],[0,0,[["mono",0,0]]]])",
        LR"([[0,0,[["gain",0,0,"-3"]]]])", LR"([[0,0,[["gain",0,0,13]]]])",
        LR"([[0,0,[["silence",0,0,1]]]])", LR"([[0,0,[["mono",0,0],["swap",0,0]]]])",
        LR"([[-1,0,[["mix",0,1,0,0]]]])", LR"([[0,0,[["unknown",0,0]]]])",
        LR"([[0,0,[["compressor",0,0,-20,3,1,100,0,19]]]])",
        LR"([[0,0,[["compressor",0,0,-20,3,1,100,0,18,0]]]])",
        LR"([[0,0,[["voiceColor",0,0,0.51,1]]]])",
        LR"([[0,0,[["voiceColor",0,0,0,"0.1"]]]])",
        LR"([[0,0,[["delay",0,0,25,90,20]]]])",
        LR"([[0,0,[["dualEcho",0,0,120,210,46,15,20]]]])",
        LR"([[-1,0,[["dualEcho",0,0,120,210,30,15]]]])",
        LR"([[-1,0,[["shortIR",0,0,18,"external.wav"]]]])",
        LR"([[-1,0,[["shortIR",0,0,{"taps":[]}]]]])",
        LR"([[-1,0,[["delay",0,0,25,10,20],["delay",1,0,25,10,20],["delay",2,0,25,10,20],
            ["delay",3,0,25,10,20],["delay",4,0,25,10,20],["delay",5,0,25,10,20],
            ["delay",6,0,25,10,20],["delay",7,0,25,10,20],["chorus",8,0,1,3,20]]]])"
    }) {
        const auto before = failures;
        bridge.request(start + invalid + L"}}");
        if (failures != before + 1 || bridge.active()) return 1;
    }
    const auto rejected = failures;
    bridge.request(start + LR"([[0,0,[["swap",0,0],["invert",0,0],["mix",1,2,0,-3],["compressor",3,0,-20,3,1,100,0,6]]],
        [-1,0,[["highpass",0,0,80],["delay",1,0,25,40,20],["dualEcho",2,0,120,210,30,15,20],["shortIR",3,0,18]]]]}})");
    if (!bridge.active() || failures != rejected) return 2;
    bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":{"sends":[[1,1]],"processing":[[false,false,false]],
        "racks":[[0,0,[["voiceColor",0,0,-0.15,0.25],["denoise",1,0,-45,9],["gate",2,0,-42,9,50,170,-44]]],[-1,0,[["silence",0,0]]]]}})");
    if (!bridge.active() || failures != rejected) return 3;
    // A failed update stops the session. Never replace the failed rack with a dry route.
    bridge.request(LR"({"action":"mix","run":1,"revision":2,"plan":{"sends":[[1,1]],"processing":[[false,false,false]],"racks":[[0,0,[["gain",1,0,0]]]]}})");
    for (int i = 0; i < 400 && bridge.active(); ++i) { pause(5); bridge.poll(); }
    if (bridge.active() || failures != rejected + 1) return 4;
    if (!fxCompressorLevels()) return 5;
    if (!fxCompressorPlanSwitch()) return 6;
    if (!fxCompressorPeerPreserved()) return 7;
    std::cout << "Synthetic bridge effects validation and fail-closed edits passed.\n";
}
