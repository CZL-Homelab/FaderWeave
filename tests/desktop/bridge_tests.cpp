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

    const std::wstring prefix = LR"({"action":"start","run":2,"probe":true,"inputs":["x"],"outputs":["y"],"plan":{"sends":[[1,1]],)";
    const auto invalid = [&](const std::wstring& fields) {
        const int before = rejected;
        bridge.request(prefix + fields + L"}}");
        return rejected == before + 1 && !bridge.active();
    };
    for (const auto fields : {
        LR"("processing":[[false,false,false,true]])",
        LR"("processing":[[false,false,false,true,1]])",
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
        "busMono":[false,false,false,false,false,false,true,false],
        "busSwap":[false,false,false,false,false,false,false,true]}})");
    for (int tick = 0; tick < 400 && !levels && bridge.active(); ++tick) { Sleep(5); bridge.poll(); }
    if (!levels || rejected != failures) return 9;
    bridge.request(LR"({"action":"mix","run":2,"revision":1,"plan":{
        "sends":[[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1],[1,1]],
        "processing":[[false,false,false,false,true]]}})");
    if (!bridge.active() || rejected != failures) return 10;
    bridge.request(LR"({"action":"stop"})");
    for (int tick = 0; tick < 400 && bridge.active(); ++tick) { Sleep(5); bridge.poll(); }
    if (bridge.active()) return 11;
    std::cout << "Bridge isolation, bounds, stale updates, channel modes, gate parameters and meters passed.\n";
}
