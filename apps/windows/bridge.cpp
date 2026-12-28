// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <set>
#include <chrono>

namespace fw {
namespace {
using namespace winrt::Windows::Data::Json;
using winrt::hstring;

void expect(bool condition) { if (!condition) throw E_INVALIDARG; }
unsigned number(const JsonObject& request, const wchar_t* key, unsigned maximum = 2147483647) {
    const auto n = request.GetNamedNumber(key);
    expect(n >= 1 && n <= maximum && n == std::floor(n));
    return static_cast<unsigned>(n);
}
JsonObject message(const wchar_t* type) {
    JsonObject out;
    out.SetNamedValue(L"type", JsonValue::CreateStringValue(type));
    return out;
}
void put(const JsonObject& target, const wchar_t* key, std::wstring_view value) {
    target.SetNamedValue(key, JsonValue::CreateStringValue(hstring(value)));
}
void put(const JsonObject& target, const wchar_t* key, unsigned value) {
    target.SetNamedValue(key, JsonValue::CreateNumberValue(value));
}

Processing processing(const JsonArray& row) {
    expect(row.Size() == 3 || row.Size() == 5 || row.Size() == 6);
    Processing input{row.GetBooleanAt(0), row.GetBooleanAt(1), row.GetBooleanAt(2)};
    if (row.Size() >= 5) {
        input.mono = row.GetBooleanAt(3);
        input.invert = row.GetBooleanAt(4);
    }
    if (row.Size() == 6) {
        const auto gate = row.GetObjectAt(5);
        const auto field = [&](const wchar_t* key, double min, double max) {
            const auto value = gate.GetNamedNumber(key);
            expect(value >= min && value <= max);
            return value;
        };
        input.shape = Gate::fromSettings(field(L"threshold", -60, -10), field(L"attack", 0, 1000),
            field(L"hold", 0, 5000), field(L"release", 0, 5000), field(L"damping", -60, -10));
    }
    return input;
}

void decodeRacks(Matrix& matrix, const JsonArray& racks) {
    expect(racks.Size() <= fx::maxRacks);
    for (unsigned i = 0; i < racks.Size(); ++i) {
        const auto rack = racks.GetArrayAt(i);
        expect(rack.Size() == 3);
        const double input = rack.GetNumberAt(0), output = rack.GetNumberAt(1);
        expect(input >= -1 && input < matrix.inputs && std::floor(input) == input);
        expect(output >= 0 && output < matrix.outputs && std::floor(output) == output);
        const auto rows = rack.GetArrayAt(2);
        expect(rows.Size() > 0 && rows.Size() <= fx::maxLength);
        fx::Draft draft;
        for (unsigned k = 0; k < rows.Size(); ++k) {
            const auto row = rows.GetArrayAt(k);
            expect(row.Size() >= 3 && row.Size() <= 3 + fx::maxParams);
            std::array<double, fx::maxParams> params{};
            for (unsigned p = 3; p < row.Size(); ++p) params[p - 3] = row.GetNumberAt(p);
            expect(draft.append(row.GetStringAt(0), row.GetNumberAt(1), row.GetNumberAt(2),
                                std::span(params).first(row.Size() - 3)));
        }
        expect(matrix.effects.attach(input == -1 ? fx::bus : static_cast<unsigned>(input),
                                     static_cast<unsigned>(output), draft));
    }
}

Matrix decode(const JsonObject& plan, unsigned n, unsigned m) {
    Matrix matrix;
    matrix.inputs = n;
    matrix.outputs = m;
    const auto sends = plan.GetNamedArray(L"sends"), settings = plan.GetNamedArray(L"processing");
    expect(sends.Size() == n * m && settings.Size() == n);
    const auto setModes = [&](const wchar_t* key, BusMode mode) {
        if (!plan.HasKey(key)) return;
        const auto flags = plan.GetNamedArray(key);
        expect(flags.Size() == m);
        for (unsigned j = 0; j < m; ++j) {
            if (!flags.GetBooleanAt(j)) continue;
            expect(matrix.modes[j] == BusMode::stereo);
            matrix.modes[j] = mode;
        }
    };
    setModes(L"busMono", BusMode::mono);
    setModes(L"busSwap", BusMode::swap);
    if (plan.HasKey(L"racks")) decodeRacks(matrix, plan.GetNamedArray(L"racks"));
    auto gain = [](double x) {
        expect(x >= 0 && x <= 63.10); // maximum of three +12 dB stages
        return static_cast<float>(x);
    };
    for (unsigned i = 0; i < n; ++i) {
        matrix.processing[i] = processing(settings.GetArrayAt(i));
        for (unsigned j = 0; j < m; ++j) {
            const auto pair = sends.GetArrayAt(i * m + j);
            expect(pair.Size() == 2);
            matrix.sends[i][j] = {gain(pair.GetNumberAt(0)), gain(pair.GetNumberAt(1))};
        }
    }
    return matrix;
}

Patch patchFrom(const Catalog& catalog, const JsonArray& ins, const JsonArray& outs) {
    Patch patch;
    bool input = false, output = false;
    std::set<std::wstring> used;
    auto resolve = [&](const hstring& key, bool writing) -> Device {
        if (key.empty()) return {};
        auto match = std::find_if(catalog.begin(), catalog.end(), [&](const auto& item) { return item.key == key.c_str(); });
        expect(match != catalog.end() && match->kind != Kind::empty && (match->kind == Kind::output) == writing);
        // Loopback and render on the same endpoint would feed the mix back into itself.
        const auto& unique = match->kind == Kind::app ? match->key : match->endpoint;
        expect(!unique.empty() && used.insert(unique).second);
        (writing ? output : input) = true;
        return *match;
    };
    for (unsigned i = 0; i < ins.Size(); ++i) patch.inputs[i] = resolve(ins.GetStringAt(i), false);
    for (unsigned j = 0; j < outs.Size(); ++j) patch.outputs[j] = resolve(outs.GetStringAt(j), true);
    expect(input && output);
    return patch;
}

JsonObject levels(const Meters& meter, unsigned n, unsigned m, unsigned id) {
    auto result = message(L"levels");
    put(result, L"run", id);
    put(result, L"resyncs", meter.resyncs);
    JsonArray values;
    const auto db = [](float value) {
        return JsonValue::CreateNumberValue(value > 0.001f ?
            std::min(6.0, std::round(200.0 * std::log10(value)) / 10.0) : -60);
    };
    for (unsigned i = 0; i < n + m; ++i) {
        const auto peak = i < n ? meter.inputs[i] : meter.outputs[i - n];
        JsonArray pair;
        pair.Append(db(peak.l));
        pair.Append(db(peak.r));
        pair.Append(JsonValue::CreateBooleanValue(i >= n && meter.limited[i - n]));
        values.Append(pair);
    }
    result.SetNamedValue(L"values", values);
    return result;
}

Catalog scan() {
    require(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    struct ComScope { ~ComScope() { CoUninitialize(); } } scope;
    return enumerateDevices();
}

JsonObject wire(const Packet& packet) {
    auto event = message(L"wire");
    constexpr const wchar_t* types[] = {L"text",L"binary",L"closed",L"changed",L"invalid"};
    put(event, L"id", packet.id);
    put(event, L"kind", types[static_cast<unsigned>(packet.type)]);
    if (packet.type == Packet::Type::text) put(event, L"data", packet.text);
    if (packet.type == Packet::Type::binary) {
        JsonArray bytes;
        for (auto byte : packet.bytes) bytes.Append(JsonValue::CreateNumberValue(byte));
        event.SetNamedValue(L"data", bytes);
    }
    return event;
}
} // namespace

void Bridge::request(std::wstring_view json) noexcept {
    try {
        expect(!json.empty() && json.size() < 32768);
        const auto request = JsonObject::Parse(json);
        const auto action = request.GetNamedString(L"action");
        if (action == L"stop") {
            stop();
        } else if (action == L"record") {
            // Only the main Studio page reaches this entry point. No raw path,
            // user text, confirmation flag or request from a control pad.
            if (request.Size() != 4 || !running() || request.GetNamedNumber(L"run", 0) != runId) return;
            const auto index = request.GetNamedNumber(L"slot", -1);
            if (!(index >= 0 && index < outputs && index == std::floor(index))) return;
            const auto bus = static_cast<unsigned>(index);
            const auto op = request.GetNamedString(L"op", L"");
            if (op == L"stop") {
                if (takeRun == runId && takeSlot == bus) stopRecording();
            } else if (op == L"start" && !takeRun) {
                takeRun = runId;
                takeSlot = bus;
                cancelReview = false;
                if (test || !window || !(assignedOutputs & (1u << bus)))
                    publishRecording({RecordPhase::failed, RecordError::unavailable});
                else publishRecording({RecordPhase::selecting});
            }
        } else if (action == L"language") {
            zh = request.GetNamedBoolean(L"zh");
        } else if (action == L"hotkeys") {
            if (!running() || number(request,L"run") != runId) return;
            const auto generation = number(request,L"epoch");
            if (generation <= epoch) return;
            const auto items = request.GetNamedArray(L"keys");
            expect(items.Size() <= 12);
            std::vector<std::wstring> labels;
            for (unsigned i = 0; i < items.Size(); ++i) {
                const auto label = items.GetStringAt(i);
                labels.emplace_back(label.data(),label.size());
            }
            const auto target = request.GetNamedString(L"toggle");
            std::wstring name(target.data(),target.size());
            if (!name.empty()) expect(std::find(labels.begin(),labels.end(),name) != labels.end());
            // No previous in-flight action can be applied to a different bank.
            if (waiting) { stop(); return; }
            resetKeys();
            epoch = generation;
            toggle = std::move(name);
            slot = toggle.empty() ? 0 : number(request,L"slot",inputs);
            isMuted = request.GetNamedBoolean(L"muted");
            if (!test && window) keys.replace(window,labels);
            requested = static_cast<unsigned>(labels.size());
            auto reply = message(L"hotkeys");
            put(reply,L"run",runId);
            put(reply,L"epoch",epoch);
            JsonArray active;
            for (const auto& key : keys.active()) active.Append(JsonValue::CreateStringValue(hstring(key)));
            reply.SetNamedValue(L"active",active);
            publish(reply.Stringify().c_str());
        } else if (action == L"keyState") {
            if (!running() || number(request,L"run") != runId || number(request,L"epoch") != epoch) return;
            const auto ack = request.HasKey(L"serial") ? number(request,L"serial") : 0;
            if (ack != waiting) return;
            if (waiting && GetTickCount64() >= deadline) { stop(); return; }
            isMuted = request.GetNamedBoolean(L"muted");
            waiting = 0;
            if (held) {
                held = false;
                updateAudio();
            }
        } else if (action == L"devices") {
            expect(!test && !active() && !observing);
            if (!scanning.valid()) scanning = std::async(std::launch::async, scan);
        } else if (action == L"start") {
            // Let the previous run publish its final file status first.
            expect(!takeRun);
            const auto id = number(request, L"run");
            probe = request.GetNamedBoolean(L"probe");
            zh = request.GetNamedBoolean(L"zh",true);
            expect(!active() && !observing && id > lastRun && (probe || !test));
            const auto ins = request.GetNamedArray(L"inputs"), outs = request.GetNamedArray(L"outputs");
            inputs = ins.Size();
            outputs = outs.Size();
            expect(inputs && inputs <= maxInputs && outputs && outputs <= maxOutputs);
            const auto settings = decode(request.GetNamedObject(L"plan"), inputs, outputs);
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
            current = decode(request.GetNamedObject(L"plan"), inputs, outputs);
            updateAudio();
            version = revision;
        } else if (action == L"observe") {
            expect(!test && !active() && !observing);
            const auto id = number(request,L"id");
            const auto code = request.GetNamedString(L"code");
            observer.start(id, number(request,L"port",65535), std::wstring(code.data(),code.size()));
            observing = id;
        } else if (action == L"disconnect") {
            if (number(request, L"id") == observing) {
                observer.stop();
                observing = 0;
            }
        } else {
            throw E_INVALIDARG;
        }
    } catch (...) {
        stop();
        publish(LR"({"type":"rejected"})");
    }
}

void Bridge::publishRecording(RecordStatus state) {
    constexpr const wchar_t* phases[] = {L"idle", L"selecting", L"opening", L"recording",
        L"finishing", L"saved", L"cancelled", L"failed"};
    constexpr const wchar_t* reasons[] = {L"none", L"unavailable", L"exists", L"destination",
        L"write", L"overflow", L"limit", L"interrupted", L"empty"};
    auto out = message(L"record");
    put(out, L"run", takeRun);
    put(out, L"slot", takeSlot);
    put(out, L"phase", phases[static_cast<unsigned>(state.phase)]);
    put(out, L"reason", reasons[static_cast<unsigned>(state.reason)]);
    put(out, L"frames", state.frames);
    take = state;
    if (state.phase == RecordPhase::saved || state.phase == RecordPhase::cancelled ||
        state.phase == RecordPhase::failed) takeRun = 0;
    publish(out.Stringify().c_str());
}

void Bridge::stopRecording() noexcept {
    if (!takeRun) return;
    if (take.phase == RecordPhase::selecting) cancelReview = true;
    else audio.stopRecording();
}

void Bridge::pollRecording() {
    if (!takeRun || inReview) return;
    if (take.phase == RecordPhase::selecting) {
        if (cancelReview || !running() || runId != takeRun) {
            publishRecording({RecordPhase::cancelled});
            return;
        }
        if (test || !window || !(assignedOutputs & (1u << takeSlot))) {
            publishRecording({RecordPhase::failed, RecordError::unavailable});
            return;
        }
        // Open on the owner's timer, never from a WebView event. Modal message
        // dispatch can stop or replace the run, so check all gates again.
        inReview = true;
        auto choice = reviewRecording(window, takeSlot, probe, zh);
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

void Bridge::stop() {
    stopRecording();
    stopping = true;
    resetKeys();
    audio.stop();
    observer.stop();
    observing = 0;
}

void Bridge::resetKeys() noexcept {
    keys.clear();
    requested = waiting = slot = 0;
    held = false;
    toggle.clear();
}

void Bridge::updateAudio() {
    if (held && slot) {
        auto safe = current;
        safe.sends[slot-1] = {};
        audio.apply(safe);
    } else audio.apply(current);
}

void Bridge::trigger(std::wstring_view label, bool tray) {
    if (!running() || label.empty()) return;
    // Close a designated input immediately, before the renderer round trip.
    // Never re-open it until the latest action and plan have been acknowledged.
    if (label == toggle && slot) {
        held = true;
        updateAudio();
    }
    if (!waiting) deadline = GetTickCount64() + 1500;
    if (GetTickCount64() >= deadline) { stop(); return; }
    waiting = ++serial;
    auto event = message(L"hotkey");
    put(event,L"run",runId);
    put(event,L"epoch",epoch);
    put(event,L"serial",serial);
    put(event,L"key",label);
    event.SetNamedValue(L"tray",JsonValue::CreateBooleanValue(tray));
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    event.SetNamedValue(L"time",JsonValue::CreateNumberValue(
        static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count())));
    publish(event.Stringify().c_str());
}

void Bridge::key(WPARAM id, LPARAM packed) {
    trigger(keys.lookup(id,packed),false);
}

void Bridge::trayToggle() {
    if (muted() >= 0) trigger(toggle,true);
}

unsigned Bridge::timer(bool background) const noexcept {
    if (observing || scanning.valid()) return 35;
    if (!active()) return takeRun ? 35 : 0;
    return background && running() && !waiting ? 250 : 35;
}

void Bridge::poll(bool background) {
    if (waiting && GetTickCount64() >= deadline) {
        stop();
        publish(LR"({"type":"shortcutTimeout"})");
    }
    if (scanning.valid() && scanning.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        try {
            devices = scanning.get();
            auto out = message(L"catalog");
            JsonArray entries;
            for (const auto& device : devices) {
                JsonObject item;
                put(item, L"key", device.key);
                put(item, L"title", device.title);
                entries.Append(item);
            }
            out.SetNamedValue(L"devices", entries);
            publish(out.Stringify().c_str());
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
            put(out, L"run", runId);
            put(out, L"state", phases[static_cast<unsigned>(last)]);
            put(out, L"why", faults[static_cast<unsigned>(status.fault)]);
            put(out, L"slot", status.slot);
            put(out, L"detail", static_cast<unsigned>(status.detail));
            put(out, L"buffer", status.buffer);
            out.SetNamedValue(L"output", JsonValue::CreateBooleanValue(status.output));
            publish(out.Stringify().c_str());
            if (last == Phase::failed || last == Phase::stopped) runId = 0;
        }
        if (!background && running() && status.updated) {
            publish(levels(status.meters, inputs, outputs, runId).Stringify().c_str());
        }
    }
    pollRecording();
    if (observing) {
        for (const auto& packet : observer.take()) {
            if (packet.id == observing) publish(wire(packet).Stringify().c_str());
        }
    }
}
} // namespace fw
