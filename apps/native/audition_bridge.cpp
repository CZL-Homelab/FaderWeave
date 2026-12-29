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
        case Problem::noRoomPath: return publishComparison(L"noRoomPath");
        case Problem::noEchoPath: return publishComparison(L"noEchoPath");
        case Problem::noEarlyPath: return publishComparison(L"noEarlyPath");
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
                const auto wetResult = [&](const auto& wet) {
                    const auto& settings = wet.settings;
                    json::Value result, sends;
                    for (auto db : settings.sends) sends.push(db);
                    result.set(L"sends",std::move(sends)).set(L"mask",wet.mask).set(L"pre",settings.pre)
                        .set(L"truncated",wet.truncated)
                        .set(L"peakDb",wet.peak>0 ? json::Value(rounded(20*std::log10(double(wet.peak)))) : json::Value{});
                    return result;
                };
                if (peaks.room) {
                    const auto& s = peaks.room->settings;
                    auto room = wetResult(*peaks.room);
                    room.set(L"delayMs",s.delayMs).set(L"decay",s.decay);
                    info.set(L"room",std::move(room));
                }
                if (peaks.echo) {
                    const auto& s = peaks.echo->settings;
                    auto echo = wetResult(*peaks.echo);
                    echo.set(L"sameMs",s.sameMs).set(L"crossMs",s.crossMs)
                        .set(L"sameFeedback",s.sameFeedback).set(L"crossFeedback",s.crossFeedback);
                    info.set(L"echo",std::move(echo));
                }
                if (peaks.early) {
                    const auto ir = audition::earlyReflections();
                    auto early = wetResult(*peaks.early);
                    early.set(L"hz",ir.hz).set(L"frames",ir.frames).set(L"taps",static_cast<unsigned>(ir.taps.size()));
                    info.set(L"early",std::move(early));
                }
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
