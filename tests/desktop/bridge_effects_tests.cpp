// SPDX-License-Identifier: AGPL-3.0-only
#include "studio_bridge.hpp"
#include <iostream>

static void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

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
    std::cout << "Synthetic bridge effects validation and fail-closed edits passed.\n";
}
