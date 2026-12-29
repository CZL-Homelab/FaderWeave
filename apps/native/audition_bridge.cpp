// SPDX-License-Identifier: AGPL-3.0-only
#include "studio_bridge.hpp"

namespace fw {
StudioBridge::~StudioBridge() {
    discardComparison(false);
}

void StudioBridge::discardComparison(bool notify) {
    if (!comparison) return;
    if (cancelComparison) cancelComparison->store(true);
    cancelComparison.reset();
    comparison.reset();
    if (notify && running()) publishComparison(L"changed");
}

void StudioBridge::pollComparison(bool background) {
    using namespace std::chrono_literals;
    if (!probing()) discardComparison(false);
    if (!comparing.valid() || (background && comparison) ||
        comparing.wait_for(0ms) != std::future_status::ready) return;
    try {
        comparing.get(); // Synchronize before inspecting any worker-owned fields.
    } catch (...) {
        if (comparison) {
            discardComparison(false);
            publishComparison(L"invalid");
        }
        return;
    }
    cancelComparison.reset();
    if (!comparison) return; // Closed, stopped or mixed again during rendering.
    using audition::Problem;
    const auto reason = comparison->problem;
    if (reason == Problem::none) return publishComparison(L"ready");
    comparison.reset();
    switch (reason) {
        case Problem::shortClip: return publishComparison(L"short");
        case Problem::silent: return publishComparison(L"silent");
        case Problem::mismatch: return publishComparison(L"mismatch");
        case Problem::noDuckPath: return publishComparison(L"noDuckPath");
        default: return publishComparison(L"invalid");
    }
}

void StudioBridge::publishComparison(const wchar_t* state) {
    json::Value out;
    out.set(L"type",L"audition").set(L"run",runId).set(L"id",comparisonId).set(L"state",state);
    if (comparison && !comparing.valid() && !comparison->bus().empty()) {
        const auto rounded = [](double n) { return std::round(n * 1000) / 1000; };
        json::Value rows, bars;
        for (const auto& clip : comparison->results()) {
            json::Value row;
            row.set(L"original",rounded(clip.original)).set(L"trim",rounded(clip.trim))
               .set(L"matched",rounded(clip.matched)).set(L"peak",rounded(clip.peak))
               .set(L"latency",clip.latency);
            if (clip.programme) {
                const auto& peaks = *clip.programme;
                json::Value info;
                info.set(L"listener",peaks.listener).set(L"excluded",peaks.excluded)
                    .set(L"input",rounded(peaks.input)).set(L"output",rounded(peaks.output))
                    .set(L"reduction",rounded(peaks.reduction));
                if (peaks.voiceKeys)
                    info.set(L"voiceKeys",peaks.voiceKeys).set(L"duckReduction",rounded(peaks.duckReduction));
                if (peaks.duckHz) info.set(L"duckHz",peaks.duckHz);
                row.set(L"programme",std::move(info));
            }
            rows.push(std::move(row));
        }
        for (auto level : comparison->results()[comparison->index()].envelope) bars.push(level);
        out.set(L"frames",static_cast<unsigned>(comparison->bus().size()))
           .set(L"side",comparison->index()+1).set(L"rows",std::move(rows)).set(L"bars",std::move(bars));
    }
    publish(out.text().c_str());
}
} // namespace fw
