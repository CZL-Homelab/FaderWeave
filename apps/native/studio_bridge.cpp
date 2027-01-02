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
const wchar_t* faultName(Fault fault) {
    constexpr const wchar_t* faults[] = { L"",L"initError",L"captureError",L"renderError",L"deviceBusy",
        L"denied",L"lostDevice",L"processGone",L"formatError",L"streamError",L"streamStall" };
    return faults[static_cast<unsigned>(fault)];
}
Value message(const wchar_t* type) {
    Value out;
    out.set(L"type", type);
    return out;
}

Value programmeMessage(const ProgrammeReading& reading, unsigned id) {
    auto out = message(L"programme");
    out.set(L"run", id);
    out.set(L"epoch", reading.epoch);
    out.set(L"ticks", double(reading.ticks));
    out.set(L"incomplete", reading.incomplete);
    const auto db = [](std::optional<double> value) {
        return value ? Value(std::round(*value * 100) / 100) : Value{};
    };
    out.set(L"sample", db(reading.sample));
    out.set(L"truePeak", db(reading.truePeak));
    out.set(L"momentary", db(reading.momentary));
    out.set(L"shortTerm", db(reading.shortTerm));
    out.set(L"integrated", db(reading.integrated));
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

fx::Draft decodeInsert(const Value& rows) {
    expect(rows.size() > 0 && rows.size() <= fx::maxLength);
    fx::Draft draft;
    for (const auto& row : rows.array()) {
        expect(row.size() >= 3 && row.size() <= 3 + fx::maxParams);
        std::array<double, fx::maxParams> params{};
        for (unsigned p = 3; p < row.size(); ++p) params[p - 3] = row.at(p).number();
        expect(draft.append(row.at(0).string(), row.at(1).number(), row.at(2).number(),
                            std::span(params).first(row.size() - 3)));
    }
    return draft;
}

void decodeRacks(Matrix& matrix, const Value& racks) {
    expect(racks.array().size() <= fx::maxRacks);
    for (const auto& rack : racks.array()) {
        expect(rack.size() == 3);
        const double input = rack.at(0).number(), output = rack.at(1).number();
        expect(input >= -1 && input < matrix.inputs && std::floor(input) == input);
        expect(output >= 0 && output < matrix.outputs && std::floor(output) == output);
        const auto draft = decodeInsert(rack.at(2));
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
    if (const auto delays = plan.find(L"syncMs")) {
        expect(delays->array().size()==m);
        for (unsigned j=0; j<m; ++j) {
            const auto value=delays->at(j).number();
            expect(value>=0 && value<=maxSyncMs && value==std::floor(value));
            matrix.alignment[j].frames=static_cast<unsigned>(value)*(rate/1000);
        }
    }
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

// Rendering knows only independent tone slots, direct sends and local inserts.
// An extension with new signal paths needs an explicit isolation policy first.
bool knownInterviewPlan(const Value& plan) {
    try {
        for (const auto& [name,value] : plan.object()) {
            if (name == L"sends" || name == L"processing" || name == L"racks" ||
                name == L"busMono" || name == L"busSwap") continue;
            // Output alignment is downstream of the comparison tap.
            if (name != L"syncMs" || value.array().size() != 4) return false;
            for (const auto& item : value.array()) {
                const double ms = item.number();
                if (!(ms >= 0 && ms <= 250 && ms == std::floor(ms))) return false;
            }
        }
        return true;
    } catch (const std::invalid_argument&) { return false; }
}

int wetInteger(const Value& field, int min, int max) {
    const auto n = field.number();
    expect(n>=min && n<=max && n==std::floor(n));
    return static_cast<int>(n);
}

template<class Settings>
Settings decodeReturn(const Value& value, std::size_t fields) {
    Settings settings;
    const auto& sends = value[L"sends"].array();
    expect(value.size()==fields && sends.size()==settings.sends.size());
    for (unsigned i=0; i<sends.size(); ++i) settings.sends[i] = wetInteger(sends[i],-60,0);
    settings.pre = value[L"pre"].boolean();
    return settings;
}

audition::Room decodeRoom(const Value& value) {
    auto room = decodeReturn<audition::Room>(value,4);
    room.delayMs = static_cast<unsigned>(wetInteger(value[L"delayMs"],0,100));
    room.decay = static_cast<unsigned>(wetInteger(value[L"decay"],0,80));
    return room;
}

audition::Echo decodeEcho(const Value& value) {
    auto echo = decodeReturn<audition::Echo>(value,6);
    echo.sameMs = static_cast<unsigned>(wetInteger(value[L"sameMs"],20,500));
    echo.crossMs = static_cast<unsigned>(wetInteger(value[L"crossMs"],20,500));
    echo.sameFeedback = static_cast<unsigned>(wetInteger(value[L"sameFeedback"],0,45));
    echo.crossFeedback = static_cast<unsigned>(wetInteger(value[L"crossFeedback"],0,45));
    return echo;
}

audition::Submix decodeSubmix(const Value& settings) {
    audition::Submix branch;
    const auto& levels = settings[L"levels"];
    const bool explicitListener = settings.find(L"listener") != nullptr;
    const auto duck = settings.find(L"duck");
    const auto hz = settings.find(L"duckHz");
    const auto room = settings.find(L"room");
    const auto echo = settings.find(L"echo");
    const auto early = settings.find(L"early");
    expect(settings.size() == 2u + explicitListener + (duck!=nullptr) + (hz!=nullptr) +
           (room!=nullptr) + (echo!=nullptr) + (early!=nullptr) && levels.size() == branch.levels.size());
    if (room || echo || early) expect(explicitListener);
    if (room) branch.room = decodeRoom(*room);
    if (echo) branch.echo = decodeEcho(*echo);
    // Only the built-in response. No paths, coefficients or duration from the view.
    if (early) branch.early = decodeReturn<audition::EarlyRoom>(*early,2);
    if (duck) {
        expect(explicitListener);
        if (duck->boolean()) branch.duck = audition::DuckMode::full;
    }
    if (hz) {
        expect(branch.duck==audition::DuckMode::full && hz->number()==audition::VoiceBand::hz);
        branch.duck = audition::DuckMode::mid500;
    }
    if (explicitListener) branch.listener = number(settings,L"listener",4);
    branch.protect = settings[L"protect"].boolean();
    expect(!branch.protect || branch.listener == ProgrammeMeter::bus+1);
    for (unsigned i = 0; i < branch.levels.size(); ++i) {
        const auto& pair = levels.at(i);
        expect(pair.size() == 2);
        branch.levels[i] = {pair.at(0).number(),pair.at(1).number()};
    }
    return branch;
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
    unsigned fullScale = 0;
    Value::Array values;
    const auto db = [](float value) {
        return value > 0.001f ? std::min(6.0, std::round(200.0 * std::log10(value)) / 10.0) : -60.0;
    };
    for (unsigned i = 0; i < n + m; ++i) {
        const auto peak = i < n ? meter.inputs[i] : meter.outputs[i - n];
        // Compare before rounding dB. A near-full sample can round to 0.0.
        if (std::max(peak.l, peak.r) >= 1.0f) fullScale |= 1u << i;
        values.push_back(Value::Array{db(peak.l), db(peak.r), i >= n && meter.limited[i - n]});
    }
    const auto& peak = meter.capture;
    if (peak.selection) {
        const auto level = [&](Frame f) { return db(std::max(f.l,f.r)); };
        Value capture;
        capture.set(L"selection",peak.selection);
        capture.set(L"packet",peak.packet);
        capture.set(L"zero",peak.packet && peak.raw.l==0 && peak.raw.r==0);
        capture.set(L"raw",level(peak.raw));
        capture.set(L"preGate",level(peak.preGate));
        capture.set(L"processed",level(peak.processed));
        result.set(L"capture",std::move(capture));
    }
    // Read-only compressor gain reduction per input: [reduction dB, live].
    // live is false when the compressor is off, reset, or has not processed
    // audio since the previous read. The dB value is the compressor's
    // actual gain, never a peak estimate.
    Value::Array compressor;
    for (unsigned i = 0; i < n; ++i) {
        const bool live = meter.compressorLive[i];
        const float gain = meter.compressorGain[i];
        double reduction = 0.0;
        if (live) reduction = gain > 0.001f
            ? std::max(-60.0, std::round(200.0 * std::log10(gain)) / 10.0)
            : -60.0;
        compressor.push_back(Value::Array{reduction, live});
    }
    result.set(L"compressor", std::move(compressor));
    result.set(L"values", std::move(values));
    result.set(L"fullScale", fullScale);
    return result;
}

Value levels(const SessionMeters& meter, unsigned n, unsigned m, unsigned id) {
    auto result = levels(static_cast<const Meters&>(meter), n, m, id);
    const auto load = meter.load.percent();
    if (load >= 0) result.set(L"workerLoad", std::round(load * 10) / 10);
    return result;
}

// Read-only FX compressor gain reduction, addressed by rack and node
// position in the effective plan: fxCompressor[source][output] lists one
// [reduction dB, live, nodeIndex] per compressor in rack order. live is
// false when the node has not processed audio since the last plan change
// or clear. The dB value is the compressor's actual gain, never a peak
// estimate. The plan must be the Session's effective plan, whose DSP
// slots match the meters.
Value levels(const SessionMeters& meter, unsigned n, unsigned m, unsigned id, const fx::Plan& plan) {
    auto result = levels(meter, n, m, id);
    Value::Array sources;
    for (unsigned i = 0; i <= n; ++i) {
        Value::Array outputs;
        for (unsigned j = 0; j < m; ++j) {
            Value::Array rack;
            const auto nodes = plan.rack(i == n ? fx::bus : i, j);
            for (unsigned k = 0; k < nodes.size(); ++k) {
                const auto& node = nodes[k];
                if (node.kind != fx::Kind::compressor || node.slot >= fx::maxNodes) continue;
                const auto reading = meter.fxCompressor[node.slot];
                double reduction = 0.0;
                if (reading.live)
                    reduction = reading.gain > 0.001f
                        ? std::max(-60.0, std::round(200.0 * std::log10(reading.gain)) / 10.0)
                        : -60.0;
                rack.push_back(Value::Array{reduction, reading.live, static_cast<unsigned>(k)});
            }
            outputs.push_back(std::move(rack));
        }
        sources.push_back(std::move(outputs));
    }
    result.set(L"fxCompressor", std::move(sources));
    return result;
}
} // namespace

void StudioBridge::compare(const Value& request) {
    if (number(request,L"run") != runId) return;
    const auto id = number(request,L"id");
    const auto& op = request[L"op"].string();
    if (op == L"prepare") {
        if (id <= comparisonId) return;
        fx::Draft candidate;
        std::optional<audition::Submix> submix;
        if (const auto settings = request.find(L"submix")) {
            try {
                expect(request.size() == 6 && knownInterviewRoutes && request[L"revision"].number() >= 0);
                submix = decodeSubmix(*settings);
            } catch (const std::invalid_argument&) {
                discardComparison(false);
                comparisonId = id;
                return publishComparison(L"unsafe");
            }
        } else {
            if (request.size() != 6) return;
            candidate = decodeInsert(request[L"rack"]);
        }
        const auto revision = request[L"revision"].number();
        discardComparison(false);
        comparisonId = id;
        if (waiting || held || revision != version) return publishComparison(L"changed");
        if (comparing.valid()) return publishComparison(L"busy");
        try {
            const auto plan = audio.rehearsalPlan();
            if (!plan) return publishComparison(L"changed");
            comparison = std::make_shared<audition::Comparison>();
            cancelComparison = std::make_shared<std::atomic_bool>(false);
            // No bridge capture. A close can release the destination while a
            // worker is unwinding, even when there is no subsequent poll.
            comparing = std::async(std::launch::async,
                [snapshot=*plan,candidate,submix,stop=cancelComparison,dest=std::weak_ptr(comparison)] {
                    auto result = audition::render(snapshot,candidate,*stop,submix);
                    if (auto target = dest.lock()) *target = std::move(result);
                });
        } catch (...) {
            discardComparison(false);
            publishComparison(L"invalid");
        }
    } else if (id == comparisonId && comparison) {
        if (op == L"close" && request.size() == 4) discardComparison(false);
        if (op == L"select" && request.size() == 5 && !comparing.valid() &&
            comparison->select(number(request,L"side",3)-1)) publishComparison(L"ready");
    }
}

void StudioBridge::inspect(const Value& request, std::wstring_view action) {
    if (action == L"inspectInput") {
        if (!running() || request.size()!=3 || number(request,L"run")!=runId) return;
        const auto value=request[L"selection"].number();
        if (value<0 || value>2147483647 || std::floor(value)!=value) return;
        const auto selection=static_cast<unsigned>(value), slotId=selection & 15u;
        if (!selection) audio.inspect(0);
        else if (slotId && slotId<=inputs && (assignedInputs & (1u<<(slotId-1))))
            audio.inspect(blockedDiagnostic(false,slotId-1) ? 0 : selection);
    } else {
        // Resolve only a reviewed endpoint in this run. Never accept a device path.
        if (test || probe || !running() || !platform.playback || reading.valid() ||
            request.size() != 4 || number(request,L"run") != runId) return;
        readingInput = action == L"captureMute";
        readSlot = number(request,L"slot",readingInput ? inputs : outputs) - 1;
        if (blockedDiagnostic(!readingInput,readSlot)) return;
        const auto& endpoint=readingInput ? captureIds[readSlot] : playbackIds[readSlot];
        if (endpoint.empty()) return;
        readTicket = number(request,L"ticket");
        readRun = runId;
        try { reading = std::async(std::launch::async, platform.playback, endpoint); }
        catch (...) { /* A failed diagnostic times out without stopping the mix. */ }
    }
}

bool StudioBridge::blockedDiagnostic(bool output, unsigned index) const noexcept {
    return (unavailable & (1u<<((output ? maxInputs : 0)+index))) ||
        (transfer.ticket && transfer.output==output && transfer.index==index);
}

void StudioBridge::swapReply(bool reviewing, unsigned scan, unsigned ticket, const wchar_t* reason) {
    auto out = message(reviewing ? L"swapReview" : L"swapResult");
    out.set(L"run",runId);
    out.set(L"scan",scan);
    if (!reviewing && !*reason) out.set(L"buffer",replacementBuffer);
    out.set(L"ticket",ticket);
    out.set(L"why",reason);
    publish(out.text().c_str());
}

void StudioBridge::swapRequest(const Value& msg, std::wstring_view action) {
    const bool reviewing = action==L"swapReview";
    unsigned scan = 0, ticket = 0;
    try {
        scan = number(msg,L"scan");
        if (action==L"swapCommit") {
            ticket=number(msg,L"ticket");
            // A replay must not resolve an in-flight request as a failure.
            if (ticket==transfer.ticket && scan==transfer.scan) return;
        }
        expect(running() && !test && !probe && !observing && number(msg,L"run")==runId &&
               scan==scanId && !transfer.ticket);
        if (action==L"swapCancel") {
            if (msg.size()==3) review={};
            return;
        }
        expect(canSwap() && audio.supportsSwap() && !takeRun && !waiting && !held && !scanning.valid() &&
               !hold.speaking && !hold.coughing);
        if (reviewing) {
            review={};
            expect(msg.size()==8 && msg[L"revision"].number()==version);
            const bool output=msg[L"output"].boolean();
            const unsigned index=number(msg,L"slot",output ? outputs : inputs)-1;
            const auto& old=output ? bindings.outputs[index] : bindings.inputs[index];
            const auto kind=output ? Kind::output : Kind::input;
            const auto& key=msg[L"to"].string();
            expect(old.kind==kind && !old.endpoint.empty() && !old.key.empty() &&
                   msg[L"from"].string()==old.key && !key.empty());
            const auto sameKey=[&](const Device& item){return item.key==key;};
            expect(std::count_if(candidates.begin(),candidates.end(),sameKey)==1);
            const auto& dest=*std::find_if(candidates.begin(),candidates.end(),sameKey);
            expect(dest.kind==kind && !dest.endpoint.empty());
            const auto bit=1u << ((output ? maxInputs : 0)+index);
            if (key==old.key || dest.endpoint==old.endpoint)
                expect((unavailable & bit) && key==old.key && dest.endpoint==old.endpoint);
            // Loopback and render have different UI keys for the same endpoint.
            const auto check=[&](const Device& d) {
                if (&d!=&old) expect(d.key!=key && d.endpoint!=dest.endpoint);
            };
            for (const auto& d : bindings.inputs) check(d);
            for (const auto& d : bindings.outputs) check(d);
            review={scan,nextId(),version,index,output,dest,Clock::now()+std::chrono::seconds(30)};
            return swapReply(true,scan,review.ticket,L"");
        }
        expect(action==L"swapCommit" && msg.size()==4 && review.scan==scan && review.ticket==ticket &&
               review.revision==version && Clock::now()<review.expires);
        expect(audio.replace(ticket,review.output,review.index,review.candidate));
        transfer=std::move(review);
        invalidatePlanReceipt();
        if (reading.valid() && blockedDiagnostic(!readingInput,readSlot)) readRun=0;
        review={};
        scanId=0;
        candidates.clear();
    } catch (...) {
        if (scan && scan==review.scan) review={};
        if (action!=L"swapCancel") swapReply(reviewing,scan,ticket,L"rejected");
    }
}

void StudioBridge::pollSwap(const Status& status) {
    bool repeatLoss=false;
    if (status.swapTicket && status.swapTicket==transfer.ticket) {
        auto done=std::move(transfer);
        transfer={};
        invalidatePlanReceipt();
        if (status.swapFault==Fault::none) {
            auto& device=done.output ? bindings.outputs[done.index] : bindings.inputs[done.index];
            // A reconnect can fail again before the next UI poll. Repeat
            // the loss even if both polls observe the same unavailable mask.
            repeatLoss=(unavailable & (1u<<((done.output ? maxInputs : 0)+done.index)))!=0;
            binding=done.ticket;
            replacementBuffer=status.buffer;
            device=std::move(done.candidate);
            (done.output ? playbackIds[done.index] : captureIds[done.index])=device.endpoint;
        }
        swapReply(false,done.scan,done.ticket,faultName(status.swapFault));
    }
    if (status.phase!=Phase::running || (!repeatLoss && unavailable==status.unavailable)) return;
    invalidatePlanReceipt();
    review={};
    unavailable=status.unavailable;
    if (reading.valid() && blockedDiagnostic(!readingInput,readSlot)) readRun=0;
    auto out=message(L"portStatus");
    out.set(L"run",runId);
    out.set(L"unavailable",unavailable);
    if (binding) out.set(L"binding",binding);
    publish(out.text().c_str());
}

void StudioBridge::request(std::wstring_view json) noexcept {
    try {
        expect(!json.empty() && json.size() < 32768);
        const auto request = Value::parse(json);
        const auto& action = request[L"action"].string();
        if (action == L"stop") {
            stop();
        } else if (action == L"swapReview" || action == L"swapCommit" || action == L"swapCancel") {
            // A rejected device request never enters the engine fail-stop path.
            swapRequest(request,action);
        } else if (action == L"media") {
            try { mediaRequest(request); } catch (const std::invalid_argument&) { return; }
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
                review = {};
                if (test || !canReview() || transfer.ticket || (unavailable & (1u<<(maxInputs+bus))) ||
                    !(assignedOutputs & (1u << bus)))
                    publishRecording({RecordPhase::failed, RecordError::unavailable});
                else publishRecording({RecordPhase::selecting});
            }
        } else if (action == L"audition") {
            if (!rehearsal || !probing()) return;
            try { compare(request); }
            catch (const std::invalid_argument&) { return; }
        } else if (action == L"programme") {
            // Only the local five-input interview probe can opt in. No slot
            // selector, gain parameters or access to hardware or recordings.
            if (!rehearsal || !probing() || request.size() != 4) return;
            try {
                if (number(request, L"run") != runId) return;
                const unsigned next = number(request, L"epoch");
                if (next <= meterEpoch) return;
                if (!audio.measureProgramme(request[L"enabled"].boolean() ? next : 0)) return;
                meterEpoch = next;
                meterTick = 0;
                meterFailed = false;
            } catch (const std::invalid_argument&) {
                return; // A bad optional meter command cannot stop a mix.
            }
        } else if (action == L"language") {
            zh = request[L"zh"].boolean();
        } else if (action == L"hold") {
            holdRequest(request);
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
        } else if (action == L"application") {
            if (test || probe || !running() || number(request,L"run") != runId) return;
            const unsigned index = number(request,L"slot",inputs)-1;
            if (!(appMask & (1u << index))) return;
            const auto& op = request[L"op"].string();
            const bool pick = op == L"pick";
            if (request.size() != (pick ? 6u : 4u)) return;
            if (auto control = audio.application(index))
                control->request(op,pick ? number(request,L"review") : 0,pick ? number(request,L"choice",16) : 0);
        } else if (action == L"inspectInput" || action == L"playback" || action == L"captureMute") {
            // A malformed optional diagnostic must not tear down a running mix.
            try { inspect(request,action); } catch (const std::invalid_argument&) { return; }
        } else if (action == L"devices") {
            expect(!test && platform.scan && !observing);
            // Browsing never changes the catalog used to authorize a start.
            // Drain a late request after stop without interrupting another run.
            const auto* run = request.find(L"run");
            try {
                if (scanning.valid() || request.size()!=(active()?2u:1u) ||
                    (active() && (!running() || probe || !run || run->number()!=runId)))
                    return publish(LR"({"type":"scanFailed"})");
            } catch (const std::invalid_argument&) { return publish(LR"({"type":"scanFailed"})"); }
            browsing=active();
            browseRun=runId;
            review={};
            scanId=0;
            candidates.clear();
            if (!browsing) devices.clear();
            try { scanning = std::async(std::launch::async, platform.scan); }
            catch (...) { publish(LR"({"type":"scanFailed"})"); }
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
            rehearsal = request.find(L"rehearsal") && request[L"rehearsal"].boolean();
            expect(!rehearsal || (probe && inputs == 5 && outputs == 4));
            comparisonId = 0;
            meterEpoch = 0;
            meterTick = 0;
            meterFailed = false;
            const auto settings = decode(request[L"plan"], inputs, outputs);
            knownInterviewRoutes = rehearsal && knownInterviewPlan(request[L"plan"]);
            const Patch patch = probe ? Patch{} : patchFrom(devices, ins, outs);
            holdEpoch = assignedInputs = 0;
            for (unsigned i=0; i<inputs; ++i)
                if (probe || patch.inputs[i].kind!=Kind::empty) assignedInputs |= 1u << i;
            mediaSlot = mediaReview = 0;
            sentMedia = {};
            mediaUrl.clear();
            for (unsigned i=0; i<inputs; ++i) {
                if (patch.inputs[i].kind != Kind::media) continue;
                expect(!mediaSlot);
                mediaSlot=i+1;
            }
            appMask = 0;
            for (unsigned i = 0; i < inputs; ++i)
                if (patch.inputs[i].kind == Kind::app) appMask |= 1u << i;
            for (unsigned i=0; i<inputs; ++i)
                if (patch.inputs[i].kind==Kind::input || patch.inputs[i].kind==Kind::loopback)
                    captureIds[i]=patch.inputs[i].endpoint;
            devices.clear();
            assignedOutputs = 0;
            for (unsigned j = 0; j < outputs; ++j)
                if (probe || patch.outputs[j].kind == Kind::output) assignedOutputs |= 1u << j;
            for (unsigned j = 0; j < outputs; ++j) playbackIds[j] = patch.outputs[j].endpoint;
            binding=0;
            bindings=patch;
            unavailable=0;
            audio.start(patch, settings, probe);
            current = settings;
            stopping = false;
            epoch = 0;
            runId = lastRun = id;
            version = 0;
            invalidatePlanReceipt();
            last = Phase::idle;
        } else if (action == L"mix") {
            if (!active() || stopping || number(request,L"run") != runId) return;
            const auto revision = number(request,L"revision");
            if (revision <= version) return;
            current = decode(request[L"plan"], inputs, outputs);
            knownInterviewRoutes = rehearsal && knownInterviewPlan(request[L"plan"]);
            updateAudio(true, revision);
            version = revision;
        } else if (action == L"planReceipt") {
            // A bad optional diagnostic must not tear down a running mix.
            try { planReceiptRequest(request); } catch (...) { return; }
        } else if (action == L"panelLoad") {
            // An invalid optional display request must never interrupt audio.
            try {
                if (request.size() == 3 && running() && number(request,L"run") == runId)
                    audio.measureLoad(request[L"enabled"].boolean());
            } catch (const std::invalid_argument&) { return; }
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

void StudioBridge::mediaRequest(const Value& request) {
    if (test || probe || !mediaSlot || !running() || number(request,L"run") != runId ||
        number(request,L"slot",inputs) != mediaSlot) return;
    const auto& op=request[L"op"].string();
    if (request.size() != (op==L"url" ? 5u : 4u)) return;
    auto* player=audio.player();
    if (!player) return;
    if (op==L"stop") {
        mediaReview=0;
        mediaUrl.clear();
        player->command(op);
    } else if (op==L"pause" || (op==L"resume" && canSwap())) {
        player->command(op);
    } else if ((op==L"file" || op==L"url") && canSwap() && !mediaReview && !inReview && !transfer.ticket) {
        const auto phase=player->status().state;
        if (phase!=MediaState::idle && phase!=MediaState::ended && phase!=MediaState::failed) return;
        if (op==L"url") {
            const auto& url=request[L"url"].string();
            if (url.empty() || url.size()>2048) return;
            mediaUrl=url;
        }
        mediaReview=runId;
    }
}

void StudioBridge::pollMedia(bool background) {
    if (inReview) return;
    if (!running() || !mediaSlot) { mediaReview=0; mediaUrl.clear(); return; }
    if (mediaReview) {
        const auto id=mediaReview;
        std::wstring url;
        url.swap(mediaUrl);
        if (canSwap() && !transfer.ticket && id==runId) {
            // Never show a modal dialog from WebMessageReceived. Stop, a new
            // session or focus loss inside its message loop cancels approval.
            inReview=true;
            auto location=reviewMedia(mediaSlot,zh,url);
            inReview=false;
            if (mediaReview==id && running() && runId==id && canSwap() && !transfer.ticket && !location.empty())
                if (auto* player=audio.player()) player->play(std::move(location),!url.empty());
        }
        mediaReview=0;
    }
    if (!running()) return;
    auto* player=audio.player();
    if (!player) return;
    const auto status=player->status();
    if (background || sentMedia==status) return;
    sentMedia=status;
    constexpr const wchar_t* states[]={L"idle",L"loading",L"playing",L"paused",L"stopping",L"ended",L"failed"};
    auto out=message(L"media");
    out.set(L"run",runId);
    out.set(L"slot",mediaSlot);
    out.set(L"state",states[static_cast<unsigned>(status.state)]);
    out.set(L"seconds",status.seconds);
    publish(out.text().c_str());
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
        if (test || !canReview() || !(assignedOutputs & (1u << takeSlot)) ||
            (unavailable & (1u<<(maxInputs+takeSlot)))) {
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
    invalidatePlanReceipt();
    mediaReview=0;
    mediaUrl.clear();
    review={};
    candidates.clear();
    scanId=0;
    discardComparison(false);
    stopRecording();
    stopping = true;
    resetHold();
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

void StudioBridge::updateAudio(bool rendererMix, unsigned revision) {
    // An approval opened for an earlier set of sends cannot start playback
    // after a concurrent shortcut, remote gain edit or routing change.
    mediaReview=0;
    mediaUrl.clear();
    review={};
    const bool safe = (held && slot) || hold.closed();
    const bool genuine = rendererMix && !safe && !transfer.ticket && unavailable == 0;
    std::uint64_t serial = 0;
    if (safe) {
        auto gated = current;
        if (held && slot) gated.sends[slot-1] = {};
        if (hold.closed()) gated.sends[hold.slot-1] = {};
        serial = audio.apply(gated);
    } else {
        serial = audio.apply(current);
    }
    // A serial is only a submission acknowledgement. It becomes an
    // applied receipt only when a later poll observes both Session
    // receipts exactly equal to it for this run, revision and binding.
    if (genuine && serial != 0)
        planReceipt = {true, false, runId, revision, binding, serial};
    else
        invalidatePlanReceipt();
    discardComparison(true);
}

void StudioBridge::updatePlanReceipt(const Status& status) {
    if (!planReceipt.present) return;
    // Re-judge confirmation from this poll's exact status on every call:
    // a `confirmed` from an earlier poll must never stick across a phase
    // change, a lost receipt or a superseded accepted serial. Only an
    // opening or running status whose accepted receipt still maps exactly
    // to the recorded serial keeps the receipt at all; closing, terminal
    // or idle phases, an identity mismatch, an unknown (0) accepted
    // receipt, or an accepted receipt that has moved on all invalidate it.
    // `opening` may stay pending while the worker catches up. In
    // `running`, confirmation requires both receipts exactly equal to
    // the recorded serial: a lagging applied receipt only un-confirms
    // (the receipt stays pending), while a running status with no
    // applied receipt at all (0) has lost the receipt and invalidates.
    // Confirmation is cache-only state; it changes no audio, swap or
    // recording path.
    if (status.phase != Phase::opening && status.phase != Phase::running) {
        invalidatePlanReceipt();
        return;
    }
    if (planReceipt.run != runId || planReceipt.revision != version || planReceipt.binding != binding ||
        planReceipt.serial == 0 || status.planAccepted == 0 || status.planAccepted != planReceipt.serial) {
        invalidatePlanReceipt();
        return;
    }
    if (status.phase == Phase::running && status.planApplied == 0) {
        invalidatePlanReceipt();
        return;
    }
    planReceipt.confirmed = status.phase == Phase::running && status.planApplied == planReceipt.serial;
}

std::optional<OwnerIssuedObservation> StudioBridge::issueOwnerObservation() noexcept {
    if (ownerId_ == 0 || nextObservationNonce_ == 0 ||
        nextObservationNonce_ == std::numeric_limits<std::uint64_t>::max())
        return std::nullopt;
    if (!running() || !canSwap() || !canReview() || transfer.ticket != 0 || unavailable != 0 ||
        (held && slot) || hold.closed())
        return std::nullopt;
    if (!planReceipt.present || !planReceipt.confirmed || planReceipt.serial == 0 ||
        planReceipt.run != runId || planReceipt.revision != version ||
        planReceipt.binding != binding)
        return std::nullopt;
    const PlanReceiptSnapshot receipt = audio.planReceiptSnapshot();
    if (receipt.phase != Phase::running || receipt.sessionId == 0 || receipt.runEpoch == 0 ||
        receipt.planAccepted == 0 || receipt.planApplied == 0 ||
        receipt.planAccepted != receipt.planApplied ||
        receipt.planAccepted != planReceipt.serial)
        return std::nullopt;
    const std::uint64_t nonce = nextObservationNonce_++;
    return OwnerIssuedObservation{ownerId_, receipt.sessionId, nonce, runId, version, binding,
                                  receipt.runEpoch, receipt.planAccepted, running(), canSwap(),
                                  canReview(), planReceipt.present, planReceipt.confirmed, true,
                                  false, false, false};
}

std::optional<MockConsent> StudioBridge::beginMockConsent(unsigned run, unsigned revision,
                                                          unsigned binding) noexcept {
    if (nextConsentNonce_ == 0 || nextConsentNonce_ == std::numeric_limits<std::uint64_t>::max())
        return std::nullopt;
    auto eligibility = issueOwnerObservation();
    if (!eligibility.has_value() || eligibility->run_ != run || eligibility->revision_ != revision ||
        eligibility->binding_ != binding)
        return std::nullopt;
    // Only a successful begin opens a review: it supersedes every
    // earlier handle, whose decide now fails closed. A failed
    // begin above returns before this point and changes nothing.
    const std::uint64_t nonce = nextConsentNonce_++;
    activeConsentNonce_ = nonce;
    return MockConsent{ownerId_, eligibility->sessionId_, nonce, run, revision,
                       binding, eligibility->epoch_, eligibility->serial_};
}

std::optional<OwnerIssuedObservation> StudioBridge::decideMockConsent(MockConsent consent,
                                                                       MockConsentDecision decision) noexcept {
    if (!consent.issued()) return std::nullopt;
    // Only the live (latest successful) begin may be decided.
    // A superseded handle fails closed and, crucially, does not
    // clear the current review: its rejection or cancellation
    // cannot veto a newer begin. Deciding the live handle
    // consumes it by move, so clear the slot before deciding.
    if (consent.nonce_ != activeConsentNonce_) return std::nullopt;
    activeConsentNonce_ = 0;
    if (decision != MockConsentDecision::approved) return std::nullopt;
    auto live = issueOwnerObservation();
    if (!live.has_value() || live->ownerId_ != consent.ownerId_ || live->sessionId_ != consent.sessionId_ ||
        live->run_ != consent.run_ || live->revision_ != consent.revision_ ||
        live->binding_ != consent.binding_ || live->epoch_ != consent.epoch_ ||
        live->serial_ != consent.serial_)
        return std::nullopt;
    return live;
}

std::optional<OwnerIssuedObservation> StudioBridge::requestOwnerConsent(unsigned run, unsigned revision,
                                                                          unsigned binding) noexcept {
    // One prompt at a time: a modal dispatch that re-enters the
    // bridge must not open a second review over the live one.
    if (consentPending_) return std::nullopt;
    auto consent = beginMockConsent(run, revision, binding);
    if (!consent.has_value()) return std::nullopt; // Prompt never runs.
    consentPending_ = true;
    const OwnerConsentOutcome outcome = reviewConsent(OwnerConsentRequest{run, revision, binding});
    consentPending_ = false;
    // Consume the review through the same decide path for every
    // outcome, so non-approvals cannot leave a live handle
    // behind; decide re-issues and re-checks before granting.
    return decideMockConsent(std::move(*consent),
                             outcome == OwnerConsentOutcome::approved ?
                                 MockConsentDecision::approved : MockConsentDecision::cancelled);
}

OwnerObservation StudioBridge::ownerObservation() const noexcept {
    return {running(), canSwap(), canReview(), runId, version, binding,
            planReceipt.present, planReceipt.confirmed,
            planReceipt.present && planReceipt.serial != 0 && planReceipt.run == runId &&
                planReceipt.revision == version && planReceipt.binding == binding,
            transfer.ticket != 0, unavailable != 0, (held && slot) || hold.closed()};
}

void StudioBridge::planReceiptRequest(const Value& request) {
    // Read-only diagnostic. Malformed or stale requests report unknown
    // and never reach the outer fail-stop handler. The Session serial is
    // a uint64 and is deliberately not sent: only the state is reported.
    // `query` is the JS-owned bounded sequence (1..INT32_MAX, never
    // reused or wrapped by the JS cache; exhaustion fails closed
    // there). It is validated and echoed so the caller can match the
    // one outstanding response and reject old, reordered or duplicate
    // replies; the bridge keeps no query history, so a remounted
    // caller starting again at 1 is not rejected here.
    unsigned wantedRun = 0, wantedRevision = 0, wantedQuery = 0;
    bool valid = false, queryValid = false;
    if (request.size() == 4) {
        try {
            const auto take = [&](const wchar_t* key, unsigned& out, unsigned low) {
                const double n = request[key].number();
                if (!(n >= low && n <= 2147483647 && n == std::floor(n)))
                    throw std::invalid_argument("Studio request");
                out = static_cast<unsigned>(n);
            };
            take(L"run", wantedRun, 0);
            take(L"revision", wantedRevision, 0);
            take(L"query", wantedQuery, 1);
            valid = queryValid = true;
        } catch (...) { valid = queryValid = false; }
    }
    auto out = message(L"planReceipt");
    out.set(L"run", runId);
    out.set(L"revision", version);
    if (queryValid) out.set(L"query", wantedQuery);
    if (binding) out.set(L"binding", binding);
    const wchar_t* state = L"unknown";
    if (valid && wantedRun == runId && wantedRevision == version && planReceipt.present &&
        planReceipt.run == runId && planReceipt.revision == version && planReceipt.binding == binding)
        state = planReceipt.confirmed ? L"applied" : L"pending";
    out.set(L"state", state);
    publish(out.text().c_str());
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
    return background && running() && !waiting && !hold.speaking && !hold.coughing ? 250 : 35;
}

void StudioBridge::poll(bool background) {
    pollHold();
    if (waiting && Clock::now() >= deadline) {
        stop();
        publish(LR"({"type":"shortcutTimeout"})");
    }
    if (reading.valid() && reading.wait_for(0ms) == std::future_status::ready) {
        auto result = Playback::unknown;
        try { result = reading.get(); } catch (...) {}
        if (running() && runId == readRun) {
            auto out = message(readingInput ? L"captureMute" : L"playback");
            out.set(L"run", readRun);
            out.set(L"slot", readSlot + 1);
            out.set(L"ticket", readTicket);
            constexpr const wchar_t* states[] = {L"unknown", L"muted", L"unmuted", L"denied", L"unsupported", L"inactive"};
            out.set(L"state", states[static_cast<unsigned>(result)]);
            publish(out.text().c_str());
        }
    }
    if (scanning.valid() && scanning.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        try {
            auto results = scanning.get();
            auto out = message(L"catalog");
            Value::Array entries;
            for (const auto& device : results) {
                Value item;
                item.set(L"key", device.key);
                item.set(L"title", device.title);
                if (device.preferred) item.set(L"preferred",true);
                if (device.hz && device.channels) {
                    item.set(L"hz",device.hz);
                    item.set(L"channels",device.channels);
                }
                entries.push_back(std::move(item));
            }
            if (!browsing && !active()) devices=std::move(results);
            if (browsing && browseRun==runId && running() && canSwap() && !transfer.ticket &&
                !takeRun && !probe && !test && audio.supportsSwap() && results.size()<=4096) {
                candidates=std::move(results);
                scanId=nextId();
                out.set(L"scan",scanId);
                out.set(L"run",runId);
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
        if (review.ticket && (!canSwap() || Clock::now()>=review.expires)) review={};
        pollSwap(status);
        updatePlanReceipt(status);
        if (status.phase != last) {
            last = status.phase;
            if (last != Phase::running) { resetHold(); resetKeys(); }
            constexpr const wchar_t* phases[] = { L"idle",L"opening",L"running",L"closing",L"stopped",L"failed" };
            auto out = message(L"engine");
            out.set(L"run", runId);
            out.set(L"state", phases[static_cast<unsigned>(last)]);
            out.set(L"why", faultName(status.fault));
            out.set(L"slot", status.slot);
            out.set(L"detail", status.detail);
            out.set(L"buffer", status.buffer);
            out.set(L"output", status.output);
            publish(out.text().c_str());
            if (last == Phase::failed || last == Phase::stopped) {
                invalidatePlanReceipt();
                runId = 0;
                mediaSlot = 0;
                bindings={};
                review=transfer={};
                unavailable=scanId=0;
                candidates.clear();
                playbackIds = {};
                captureIds = {};
            }
        }
        if (appMask && running()) {
            for (unsigned i = 0; i < inputs; ++i) {
                if (!(appMask & (1u << i))) continue;
                auto* app = audio.application(i);
                AppNotice notice;
                if (!app || !app->poll(notice)) continue;
                auto out = message(L"application");
                out.set(L"run",runId);
                out.set(L"slot",i+1);
                out.set(L"state",notice.state);
                out.set(L"enabled",notice.enabled);
                out.set(L"waiting",notice.waiting);
                out.set(L"review",notice.review);
                Value::Array choices;
                for (const auto& title : notice.choices) choices.emplace_back(title);
                out.set(L"choices",std::move(choices));
                publish(out.text().c_str());
            }
        }
        if (!background && running() && status.updated) {
            auto packet=levels(status.meters, inputs, outputs, runId, audio.effectivePlan().effects);
            if (binding) packet.set(L"binding",binding);
            publish(packet.text().c_str());
        }
        if (rehearsal && !background && running()) {
            const auto& programme = status.programme;
            if (programme.epoch && programme.epoch == meterEpoch && !meterFailed &&
                (programme.incomplete || programme.ticks > meterTick)) {
                meterTick = programme.ticks;
                meterFailed = programme.incomplete;
                publish(programmeMessage(programme, runId).text().c_str());
            }
        }
    }
    pollComparison(background);
    if (mediaSlot || mediaReview) pollMedia(background);
    pollRecording();
    if (observing) pollObserver();
}
} // namespace fw
