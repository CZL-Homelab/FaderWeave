// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"
#include <iostream>
#include <winrt/base.h>

int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    int failures = 0;
    fw::Bridge bridge([&](std::wstring_view message) {
        if (message.find(L"rejected") != message.npos) ++failures;
    }, true);
    const std::wstring start = LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[1,1]],"processing":[[false,false,false]],"racks":)";
    for (const auto invalid : {
        LR"(null)", LR"([[]])", LR"([[0,0,[]]])",
        LR"([[1,0,[["swap",0,0]]]])", LR"([[-2,0,[["swap",0,0]]]])",
        LR"([[0,1,[["swap",0,0]]]])", LR"([[-0.5,0,[["swap",0,0]]]])",
        LR"([[0,0,[["invert",0,0]]],[0,0,[["mono",0,0]]]])",
        LR"([[0,0,[["gain",0,0,"-3"]]]])", LR"([[0,0,[["gain",0,0,13]]]])",
        LR"([[0,0,[["silence",0,0,1]]]])", LR"([[0,0,[["mono",0,0],["swap",0,0]]]])",
        LR"([[-1,0,[["mix",0,1,0,0]]]])", LR"([[0,0,[["unknown",0,0]]]])"
    }) {
        const auto before = failures;
        bridge.request(start + invalid + L"}}");
        if (failures != before + 1 || bridge.active()) return 1;
    }
    const auto rejected = failures;
    bridge.request(start + LR"([[0,0,[["swap",0,0],["invert",0,0],["mix",1,2,0,-3]]],[-1,0,[["highpass",0,0,80]]]]}})");
    if (!bridge.active() || failures != rejected) return 2;
    bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":{"sends":[[1,1]],"processing":[[false,false,false]],"racks":[[-1,0,[["silence",0,0]]]]}})");
    if (!bridge.active() || failures != rejected) return 3;
    // A failed update stops the session. Never replace the failed rack with a dry route.
    bridge.request(LR"({"action":"mix","run":1,"revision":2,"plan":{"sends":[[1,1]],"processing":[[false,false,false]],"racks":[[0,0,[["gain",1,0,0]]]]}})");
    for (int i = 0; i < 400 && bridge.active(); ++i) { Sleep(5); bridge.poll(); }
    if (bridge.active() || failures != rejected + 1) return 4;
    std::cout << "Synthetic bridge effects validation and fail-closed edits passed.\n";
}
