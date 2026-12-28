// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace fw;
using namespace std::chrono_literals;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

void ownerOnly() {
    using winrt::Windows::Data::Json::JsonObject;
    std::vector<std::wstring> reports;
    Bridge bridge([&](std::wstring_view value) {
        if (value.find(L"\"record\"") != value.npos) reports.emplace_back(value);
    }, true);
    bridge.request(LR"({"action":"start","run":1,"probe":true,"inputs":["x"],"outputs":["y"],
        "plan":{"sends":[[1,1]],"processing":[[false,false,false]]}})");
    for (unsigned i = 0; i < 500 && !bridge.running(); ++i) {
        std::this_thread::sleep_for(5ms);
        bridge.poll();
    }
    check(bridge.running(), "Isolated bridge did not start");
    for (const auto message : {
        LR"({"action":"record","op":"start","run":2,"slot":0})",
        LR"({"action":"record","op":"start","run":1,"slot":1})",
        LR"({"action":"record","op":"start","run":1,"slot":0,"path":"ignored"})",
        LR"({"action":"record","op":"start","run":1,"slot":0,"confirmed":true})",
        LR"({"action":"record","op":"resume","run":1,"slot":0})"
    }) bridge.request(message);
    check(reports.empty() && !bridge.recording(), "Invalid recording request reached approval");
    bridge.request(LR"({"action":"record","op":"start","run":1,"slot":0})");
    bridge.poll();
    check(reports.size() == 1 && !bridge.recording() && bridge.running(), "Test requested a native dialog");
    const auto result = JsonObject::Parse(reports.front());
    check(result.Size() == 6 && result.GetNamedString(L"type") == L"record" &&
        result.GetNamedNumber(L"run") == 1 && result.GetNamedNumber(L"slot") == 0 &&
        result.GetNamedNumber(L"frames") == 0 && result.GetNamedString(L"phase") == L"failed" &&
        result.GetNamedString(L"reason") == L"unavailable", "Invalid recording status envelope");
    bridge.stop();
}
} // namespace

int main() try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    ownerOnly();
    winrt::uninit_apartment();
    std::cout << "Recording requests stay local to the running Studio page.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
