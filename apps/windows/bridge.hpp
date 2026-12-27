// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "hydra.hpp"
#include <functional>
#include <future>

namespace fw {

class Bridge {
public:
    using Sender = std::function<void(const wchar_t*)>;
    explicit Bridge(Sender reply, bool isolated = false) : publish(std::move(reply)), test(isolated) {}
    void request(std::wstring_view json) noexcept;
    void poll();
    void stop();
    bool active() const noexcept { return runId != 0; }
private:
    Sender publish;
    bool test = false;
    Session audio;
    Hydra observer;
    std::future<Catalog> scanning;
    Catalog devices;
    unsigned runId = 0, lastRun = 0, version = 0, observing = 0;
    unsigned inputs = 0, outputs = 0;
    Phase last = Phase::idle;
};
} // namespace fw
