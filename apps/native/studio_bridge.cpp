// SPDX-License-Identifier: AGPL-3.0-only
#include "studio_bridge.hpp"
#include <set>
#include <stdexcept>

namespace fw {
namespace {
using json::Value;
using namespace std::chrono_literals;

void expect(bool condition) { if (!condition) throw std::invalid_argument("Studio request"); }
unsigned number(const Value& request, const wchar_t* key, unsigned maximum = 2147483647) {
    const auto n = request[key].number();
    expect(n >= 1 && n <= maximum && n == std::floor(n));
    return static_cast<unsigned>(n);
}
Value message(const wchar_t* type) {
    Value out;
    out.set(L"type", type);
    return out;
}

Processing processing(const Value& row) {
    expect(row.size() == 3 || row.size() == 5 || row.size() == 6);
    Processing input{row.at(0).boolean(), row.at(1).boolean(), row.at(2).boolean()};
    if (row.size() >= 5) {
        input.mono = row.at(3).boolean();
        input.invert = row.at(4).boolean();
    }
    if (row.size() == 6) {
        const auto& gate = row.at(5);
        const auto field = [&](const wchar_t* key, double min, double max) {
            const auto value = gate[key].number();
            expect(value >= min && value <= max);
            return value;
        };
        input.shape = Gate::fromSettings(field(L"threshold", -60, -10), field(L"attack", 0, 1000),
            field(L"hold", 0, 5000), field(L"release", 0, 5000), field(L"damping", -60, -10));
    }
    return input;
}

void decodeRacks(Matrix& matrix, const Value& racks) {
    expect(racks.array().size() <= fx::maxRacks);
    for (const auto& rack : racks.array()) {
        expect(rack.size() == 3);
        const double input = rack.at(0).number(), output = rack.at(1).number();
        expect(input >= -1 && input < matrix.inputs && std::floor(input) == input);
        expect(output >= 0 && output < matrix.outputs && std::floor(output) == output);
        const auto& rows = rack.at(2);
        expect(rows.size() > 0 && rows.size() <= fx::maxLength);
        fx::Draft draft;
        for (const auto& row : rows.array()) {
            expect(row.size() >= 3 && row.size() <= 3 + fx::maxParams);
            std::array<double, fx::maxParams> params{};
            for (unsigned p = 3; p < row.size(); ++p) params[p - 3] = row.at(p).number();
            expect(draft.append(row.at(0).string(), row.at(1).number(), row.at(2).number(),
                                std::span(params).first(row.size() - 3)));
        }
        expect(matrix.effects.attach(input == -1 ? fx::bus : static_cast<unsigned>(input),
                                     static_cast<unsigned>(output), draft));
    }
}

Matrix decode(const Value& plan, unsigned n, unsigned m) {
    Matrix matrix;
    matrix.inputs = n;
    matrix.outputs = m;
    const auto &sends = plan[L"sends"], &settings = plan[L"processing"];
    expect(sends.size() == n * m && settings.size() == n);
    const auto setModes = [&](const wchar_t* key, BusMode mode) {
        if (!plan.find(key)) return;
        const auto& flags = plan[key];
        expect(flags.size() == m);
        for (unsigned j = 0; j < m; ++j) {
            if (!flags.at(j).boolean()) continue;
            expect(matrix.modes[j] == BusMode::stereo);
            matrix.modes[j] = mode;
        }
    };
    setModes(L"busMono", BusMode::mono);
    setModes(L"busSwap", BusMode::swap);
    if (plan.find(L"racks")) decodeRacks(matrix, plan[L"racks"]);
    auto gain = [](double x) {
        expect(x >= 0 && x <= 63.10); // maximum of three +12 dB stages
        return static_cast<float>(x);
    };
    for (unsigned i = 0; i < n; ++i) {
        matrix.processing[i] = processing(settings.at(i));
        for (unsigned j = 0; j < m; ++j) {
            const auto& pair = sends.at(i * m + j);
            expect(pair.size() == 2);
            matrix.sends[i][j] = {gain(pair.at(0).number()), gain(pair.at(1).number())};
        }
    }
    return matrix;
}

Patch patchFrom(const Catalog& catalog, const Value& ins, const Value& outs) {
    Patch patch;
    bool input = false, output = false;
    std::set<std::wstring> used;
    auto resolve = [&](const std::wstring& key, bool writing) -> Device {
        if (key.empty()) return {};
        auto match = std::find_if(catalog.begin(), catalog.end(), [&](const auto& item) { return item.key == key; });
        expect(match != catalog.end() && match->kind != Kind::empty && (match->kind == Kind::output) == writing);
        // Loopback and render on the same endpoint would feed the mix back into itself.
        const auto& unique = match->kind == Kind::app ? match->key : match->endpoint;
        expect(!unique.empty() && used.insert(unique).second);
        (writing ? output : input) = true;
        return *match;
    };
    for (unsigned i = 0; i < ins.size(); ++i) patch.inputs[i] = resolve(ins.at(i).string(), false);
    for (unsigned j = 0; j < outs.size(); ++j) patch.outputs[j] = resolve(outs.at(j).string(), true);
    expect(input && output);
    return patch;
}

Value levels(const Meters& meter, unsigned n, unsigned m, unsigned id) {
    auto result = message(L"levels");
    result.set(L"run", id);
    result.set(L"resyncs", meter.resyncs);
    Value::Array values;
    const auto db = [](float value) {
        return value > 0.001f ? std::min(6.0, std::round(200.0 * std::log10(value)) / 10.0) : -60.0;
    };
    for (unsigned i = 0; i < n + m; ++i) {
        const auto peak = i < n ? meter.inputs[i] : meter.outputs[i - n];
        values.push_back(Value::Array{db(peak.l), db(peak.r), i >= n && meter.limited[i - n]});
    }
    result.set(L"values", std::move(values));
    return result;
}
} // namespace

void StudioBridge::request(std::wstring_view json) noexcept {
    try {
        expect(!json.empty() && json.size() < 32768);
        const auto request = Value::parse(json);
        const auto& action = request[L"action"].string();
        if (action == L"stop") {
            stop();
        } else if (action == L"record") {
            // Only the main Studio page reaches this entry point. No raw path,
            // user text, confirmation flag or request from a control pad.
            const auto *run = request.find(L"run"), *target = request.find(L"slot"), *command = request.find(L"op");
            if (request.size() != 4 || !running() || !run || !target || !command || run->number() != runId) return;
            const auto index = target->number();
            if (!(index >= 0 && index < outputs && index == std::floor(index))) return;
            const auto bus = static_cast<unsigned>(index);
            const auto& op = command->string();
            if (op == L"stop") {
                if (takeRun == runId && takeSlot == bus) stopRecording();
            } else if (op == L"start" && !takeRun) {
                takeRun = runId;
                takeSlot = bus;
                cancelReview = false;
                if (test || !canReview() || !(assignedOutputs & (1u << bus)))
                    publishRecording({RecordPhase::failed, RecordError::unavailable});
                else publishRecording({RecordPhase::selecting});
            }
        } else if (action == L"language") {
            zh = request[L"zh"].boolean();
        } else if (action == L"hotkeys") {
            if (!running() || number(request,L"run") != runId) return;
            const auto generation = number(request,L"epoch");
            if (generation <= epoch) return;
            const auto& items = request[L"keys"].array();
            expect(items.size() <= 12);
            std::vector<std::wstring> labels;
            for (const auto& item : items) labels.push_back(item.string());
            auto name = request[L"toggle"].string();
            if (!name.empty()) expect(std::find(labels.begin(),labels.end(),name) != labels.end());
            // No previous in-flight action can be applied to a different bank.
            if (waiting) { stop(); return; }
            resetKeys();
            epoch = generation;
            toggle = std::move(name);
            slot = toggle.empty() ? 0 : number(request,L"slot",inputs);
            isMuted = request[L"muted"].boolean();
            if (!test) bindKeys(labels);
            requested = static_cast<unsigned>(labels.size());
            if (!keysPending()) publishKeys();
        } else if (action == L"keyState") {
            if (!running() || number(request,L"run") != runId || number(request,L"epoch") != epoch) return;
            const auto ack = request.find(L"serial") ? number(request,L"serial") : 0;
            if (ack != waiting) return;
            if (waiting && Clock::now() >= deadline) { stop(); return; }
            isMuted = request[L"muted"].boolean();
            waiting = 0;
            if (held) {
                held = false;
                updateAudio();
            }
        } else if (action == L"devices") {
            expect(!test && platform.scan && !active() && !observing);
            if (!scanning.valid()) scanning = std::async(std::launch::async, platform.scan);
        } else if (action == L"start") {
            // Let the previous run publish its final file status first.
            expect(!takeRun);
            const auto id = number(request, L"run");
            probe = request[L"probe"].boolean();
            zh = !request.find(L"zh") || request[L"zh"].boolean();
            expect(!active() && !observing && id > lastRun && (probe || !test));
            const auto &ins = request[L"inputs"], &outs = request[L"outputs"];
            inputs = static_cast<unsigned>(ins.array().size());
            outputs = static_cast<unsigned>(outs.array().size());
            expect(inputs && inputs <= maxInputs && outputs && outputs <= maxOutputs);
            const auto settings = decode(request[L"plan"], inputs, outputs);
            const Patch patch = probe ? Patch{} : patchFrom(devices, ins, outs);
            assignedOutputs = 0;
            for (unsigned j = 0; j < outputs; ++j)
                if (probe || patch.outputs[j].kind == Kind::output) assignedOutputs |= 1u << j;
            audio.start(patch, settings, probe);
            current = settings;
            stopping = false;
            epoch = 0;
            runId = lastRun = id;
            version = 0;
            last = Phase::idle;
        } else if (action == L"mix") {
            if (!active() || stopping || number(request,L"run") != runId) return;
            const auto revision = number(request,L"revision");
            if (revision <= version) return;
            current = decode(request[L"plan"], inputs, outputs);
            updateAudio();
            version = revision;
        } else if (action == L"observe") {
            expect(!test && !active() && !observing);
            const auto id = number(request,L"id");
            const auto& code = request[L"code"].string();
            observe(id, number(request,L"port",65535), code);
            observing = id;
        } else if (action == L"disconnect") {
            if (number(request, L"id") == observing) {
                endObserve();
                observing = 0;
            }
        } else {
            expect(false);
        }
    } catch (...) {
        stop();
        publish(LR"({"type":"rejected"})");
    }
}

void StudioBridge::publishRecording(RecordStatus state) {
    constexpr const wchar_t* phases[] = {L"idle", L"selecting", L"opening", L"recording",
        L"finishing", L"saved", L"cancelled", L"failed"};
    constexpr const wchar_t* reasons[] = {L"none", L"unavailable", L"exists", L"destination",
        L"write", L"overflow", L"limit", L"interrupted", L"empty"};
    auto out = message(L"record");
    out.set(L"run", takeRun);
    out.set(L"slot", takeSlot);
    out.set(L"phase", phases[static_cast<unsigned>(state.phase)]);
    out.set(L"reason", reasons[static_cast<unsigned>(state.reason)]);
    out.set(L"frames", state.frames);
    take = state;
    if (state.phase == RecordPhase::saved || state.phase == RecordPhase::cancelled ||
        state.phase == RecordPhase::failed) takeRun = 0;
    publish(out.text().c_str());
}

void StudioBridge::stopRecording() noexcept {
    if (!takeRun) return;
    if (take.phase == RecordPhase::selecting) cancelReview = true;
    else audio.stopRecording();
}

void StudioBridge::pollRecording() {
    if (!takeRun || inReview) return;
    if (take.phase == RecordPhase::selecting) {
        if (cancelReview || !running() || runId != takeRun) {
            publishRecording({RecordPhase::cancelled});
            return;
        }
        if (test || !canReview() || !(assignedOutputs & (1u << takeSlot))) {
            publishRecording({RecordPhase::failed, RecordError::unavailable});
            return;
        }
        // Open on the owner's timer, never from a renderer message. Modal message
        // dispatch can stop or replace the run, so check all gates again.
        inReview = true;
        auto choice = reviewRecording(takeSlot, probe, zh);
        inReview = false;
        if (cancelReview || !running() || runId != takeRun ||
            (!choice.sink && choice.error == RecordError::none)) {
            publishRecording({RecordPhase::cancelled});
        } else if (!choice.sink) {
            publishRecording({RecordPhase::failed, choice.error});
        } else if (audio.startRecording(takeSlot, std::move(choice.sink))) {
            publishRecording({RecordPhase::opening});
        } else {
            publishRecording({RecordPhase::failed, RecordError::unavailable});
        }
        return;
    }
    const auto next = audio.recordingStatus();
    if (next.phase != take.phase || next.reason != take.reason || next.frames >= take.frames + rate/4)
        publishRecording(next);
}

void StudioBridge::stop() {
    stopRecording();
    stopping = true;
    resetKeys();
    audio.stop();
    endObserve();
    observing = 0;
}

void StudioBridge::resetKeys() noexcept {
    releaseKeys();
    requested = waiting = slot = 0;
    held = false;
    toggle.clear();
}

void StudioBridge::updateAudio() {
    if (held && slot) {
        auto safe = current;
        safe.sends[slot-1] = {};
        audio.apply(safe);
    } else audio.apply(current);
}

void StudioBridge::publishKeys() {
    if (!running()) return;
    auto reply = message(L"hotkeys");
    reply.set(L"run",runId);
    reply.set(L"epoch",epoch);
    Value::Array active;
    for (auto& key : activeKeys()) active.push_back(std::move(key));
    reply.set(L"active",std::move(active));
    publish(reply.text().c_str());
}

void StudioBridge::trigger(std::wstring_view label, bool tray) {
    if (!running() || label.empty()) return;
    // Close a designated input immediately, before the renderer round trip.
    // Never re-open it until the latest action and plan have been acknowledged.
    if (label == toggle && slot) {
        held = true;
        updateAudio();
    }
    if (!waiting) deadline = Clock::now() + 1500ms;
    if (Clock::now() >= deadline) { stop(); return; }
    waiting = ++serial;
    auto event = message(L"hotkey");
    event.set(L"run", runId);
    event.set(L"epoch", epoch);
    event.set(L"serial", serial);
    event.set(L"key", label);
    event.set(L"tray", tray);
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    event.set(L"time", static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count()));
    publish(event.text().c_str());
}

void StudioBridge::observe(unsigned, unsigned, const std::wstring&) { expect(false); }

void StudioBridge::trayToggle() {
    if (muted() >= 0) trigger(toggle,true);
}

unsigned StudioBridge::timer(bool background) const noexcept {
    if (observing || scanning.valid()) return 35;
    if (!active()) return takeRun ? 35 : 0;
    return background && running() && !waiting ? 250 : 35;
}

void StudioBridge::poll(bool background) {
    if (waiting && Clock::now() >= deadline) {
        stop();
        publish(LR"({"type":"shortcutTimeout"})");
    }
    if (scanning.valid() && scanning.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        try {
            devices = scanning.get();
            auto out = message(L"catalog");
            Value::Array entries;
            for (const auto& device : devices) {
                Value item;
                item.set(L"key", device.key);
                item.set(L"title", device.title);
                entries.push_back(std::move(item));
            }
            out.set(L"devices", std::move(entries));
            publish(out.text().c_str());
        } catch (...) {
            devices.clear();
            publish(LR"({"type":"scanFailed"})");
        }
    }
    if (active()) {
        const auto status = audio.poll();
        if (status.phase != last) {
            last = status.phase;
            if (last != Phase::running) resetKeys();
            constexpr const wchar_t* phases[] = { L"idle",L"opening",L"running",L"closing",L"stopped",L"failed" };
            constexpr const wchar_t* faults[] = { L"",L"initError",L"captureError",L"renderError",L"deviceBusy",
                L"denied",L"lostDevice",L"processGone",L"formatError",L"streamError",L"streamStall" };
            auto out = message(L"engine");
            out.set(L"run", runId);
            out.set(L"state", phases[static_cast<unsigned>(last)]);
            out.set(L"why", faults[static_cast<unsigned>(status.fault)]);
            out.set(L"slot", status.slot);
            out.set(L"detail", status.detail);
            out.set(L"buffer", status.buffer);
            out.set(L"output", status.output);
            publish(out.text().c_str());
            if (last == Phase::failed || last == Phase::stopped) runId = 0;
        }
        if (!background && running() && status.updated) {
            publish(levels(status.meters, inputs, outputs, runId).text().c_str());
        }
    }
    pollRecording();
    if (observing) pollObserver();
}
} // namespace fw
