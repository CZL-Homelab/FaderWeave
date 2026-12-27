// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"
#include <iostream>
#include <winrt/base.h>

int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    int rejected = 0, levels = 0;
    fw::Bridge bridge([&](std::wstring_view value) {
        if (value.find(L"rejected") != value.npos) ++rejected;
        if (value.find(L"levels") != value.npos) ++levels;
    }, true);
    bridge.request(LR"({"action":"devices"})");
    bridge.request(LR"({"action":"start","run":1,"probe":false})");
    bridge.request(LR"({"action":"observe","id":1})");
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[500,1]],"processing":[[false,false,false]]}})");
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[],"processing":[[false,false,false]]}})");
    if (rejected != 5 || bridge.active()) return 1;
    constexpr auto start = LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})";
    bridge.request(start);
    if (!bridge.active()) return 2;
    for (int tick = 0; tick < 400 && levels < 2; ++tick) { Sleep(5); bridge.poll(); }
    if (!levels) return 3;
    bridge.request(LR"({"action":"mix","run":1,"revision":2,"plan":{"sends":[[0,0]],"processing":[[false,true,false]]}})");
    bridge.request(LR"({"action":"mix","run":1,"revision":1,"plan":null})");
    bridge.request(LR"({"action":"mix","run":2,"revision":1,"plan":null})");
    if (rejected != 5) return 4;
    bridge.request(LR"({"action":"stop"})");
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { Sleep(5); bridge.poll(); }
    if (bridge.active()) return 5;
    bridge.request(start);
    if (bridge.active() || rejected != 6) return 6;
    std::cout << "Bridge isolation, bounds, stale updates, session IDs and meters passed.\n";
}
