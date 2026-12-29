// SPDX-License-Identifier: AGPL-3.0-only
#include "studio_bridge.hpp"
#include <stdexcept>

namespace fw {
namespace {
bool allowed(std::wstring_view label) {
    return label.empty() || label==L"Ctrl+F2" || label==L"Ctrl+F3" || label==L"Ctrl+F6" ||
        label==L"Ctrl+F7" || label==L"Ctrl+F9" || label==L"Ctrl+F10" || label==L"Ctrl+F11";
}
} // namespace

void StudioBridge::resetHold() noexcept {
    releaseHold();
    hold = {};
}

void StudioBridge::holdRequest(const json::Value& request) {
    if (!running() || request[L"run"].number()!=runId) return;
    const auto& op = request[L"op"].string();
    const auto id = request[L"epoch"].number();
    if (id<1 || id>2147483647 || std::floor(id)!=id) return;
    if (op==L"arm") {
        if (request.size()!=8 || hold.slot || id<=holdEpoch) return;
        const auto index = request[L"slot"].number();
        if (index<1 || index>inputs || std::floor(index)!=index ||
            !(assignedInputs & (1u << (static_cast<unsigned>(index)-1)))) return;
        const auto &talk=request[L"talk"].string(), &cough=request[L"cough"].string();
        if (talk==cough || !allowed(talk) || !allowed(cough)) return;
        hold.slot=static_cast<unsigned>(index);
        holdEpoch=static_cast<unsigned>(id);
        hold.talk=talk;
        hold.cough=cough;
        hold.global=request[L"global"].boolean();
        if (hold.global) {
            std::vector<std::wstring> labels;
            if (!talk.empty()) labels.push_back(talk);
            if (!cough.empty()) labels.push_back(cough);
            hold.conflict = test || !bindHold(labels);
            if (hold.conflict) releaseHold();
        }
        publishHold();
    } else if (hold.slot && id==holdEpoch) {
        if (op==L"clear") {
            // Removing a gate must never create a live route. The local
            // editor commits a hard mute first, including on rebind.
            for (const auto pair : current.sends[hold.slot-1]) if (pair.l || pair.r) return;
            resetHold();
            publishHold();
        } else if (op==L"lost") {
            loseHold();
        } else if (op==L"key" && !hold.global && request.size()==6) {
            holdKey(request[L"key"].string(),request[L"down"].boolean());
        }
    }
}

void StudioBridge::publishHold() {
    updateAudio();
    json::Value event;
    event.set(L"type",L"hold");
    event.set(L"run",runId);
    event.set(L"epoch",holdEpoch);
    event.set(L"slot",hold.slot);
    event.set(L"closed",hold.closed());
    event.set(L"conflict",hold.conflict);
    event.set(L"latched",hold.latched);
    publish(event.text().c_str());
}

void StudioBridge::holdKey(std::wstring_view key,bool down) {
    if (!running() || !hold.slot || hold.conflict || key.empty()) return;
    const bool talk = key==hold.talk;
    if (!talk && key!=hold.cough) return;
    auto& flag = talk ? hold.speaking : hold.coughing;
    if (flag==down) return;
    if (down && talk && !stillPressed(key)) return;
    flag=down;
    if (down && talk) hold.until=Clock::now()+std::chrono::seconds(30);
    if (down && !talk) hold.latched=false;
    publishHold();
}

void StudioBridge::loseHold() {
    if (!running() || (!hold.speaking && !hold.coughing)) return;
    if (hold.coughing) hold.latched=true;
    hold.speaking=hold.coughing=false;
    publishHold();
}

void StudioBridge::pollHold() {
    if (!running()) return;
    if (hold.speaking && (Clock::now()>=hold.until || !stillPressed(hold.talk))) holdKey(hold.talk,false);
    if (hold.coughing && !stillPressed(hold.cough)) holdKey(hold.cough,false);
}
} // namespace fw
