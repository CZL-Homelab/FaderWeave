// SPDX-License-Identifier: AGPL-3.0-only
#include "bridge.hpp"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <set>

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
            audio.stop();
        } else if (action == L"devices") {
            expect(!test && !active() && !observing);
            if (!scanning.valid()) scanning = std::async(std::launch::async, scan);
        } else if (action == L"start") {
            const auto id = number(request, L"run");
            const bool probe = request.GetNamedBoolean(L"probe");
            expect(!active() && !observing && id > lastRun && (probe || !test));
            const auto ins = request.GetNamedArray(L"inputs"), outs = request.GetNamedArray(L"outputs");
            inputs = ins.Size();
            outputs = outs.Size();
            expect(inputs && inputs <= maxInputs && outputs && outputs <= maxOutputs);
            const auto settings = decode(request.GetNamedObject(L"plan"), inputs, outputs);
            const Patch patch = probe ? Patch{} : patchFrom(devices, ins, outs);
            audio.start(patch, settings, probe);
            runId = lastRun = id;
            version = 0;
            last = Phase::idle;
        } else if (action == L"mix") {
            if (!active() || number(request,L"run") != runId) return;
            const auto revision = number(request,L"revision");
            if (revision <= version) return;
            auto next = decode(request.GetNamedObject(L"plan"), inputs, outputs);
            audio.apply(next);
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

void Bridge::stop() {
    audio.stop();
    observer.stop();
    observing = 0;
}

void Bridge::poll() {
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
        if (last == Phase::running && status.updated) {
            publish(levels(status.meters, inputs, outputs, runId).Stringify().c_str());
        }
    }
    if (observing) {
        for (const auto& packet : observer.take()) {
            if (packet.id == observing) publish(wire(packet).Stringify().c_str());
        }
    }
}
} // namespace fw
