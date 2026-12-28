// SPDX-License-Identifier: AGPL-3.0-only
#include "hotkeys.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace fw::desktop {
namespace {
constexpr OSType signature = 'FwKy';

OSStatus handle(EventHandlerCallRef, EventRef event, void* context) {
    EventHotKeyID id{};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(id), nullptr, &id) ||
        id.signature != signature) return eventNotHandledErr;
    static_cast<Hotkeys*>(context)->press(id.id);
    return noErr;
}
} // namespace

const Hotkeys::System Hotkeys::carbon{
    [](UInt32 code, UInt32 modifiers, UInt32 id, EventHotKeyRef* out) {
        return RegisterEventHotKey(code, modifiers, {signature, id}, GetApplicationEventTarget(), kEventHotKeyExclusive, out);
    }, UnregisterEventHotKey, true};

Hotkeys::Chord Hotkeys::Chord::parse(std::wstring_view label) noexcept {
    // Physical keys, like the labels. The same set as on Windows.
    constexpr std::array<UInt32, 26> letters{kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F, kVK_ANSI_G,
        kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L, kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q,
        kVK_ANSI_R, kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X, kVK_ANSI_Y, kVK_ANSI_Z};
    constexpr std::array<UInt32, 10> digits{kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4,
        kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9};
    constexpr std::wstring_view prefix = L"Ctrl+Shift+";
    if (label.size() == prefix.size() + 1 && label.starts_with(prefix)) {
        const auto c = label.back();
        if (c >= L'0' && c <= L'9') return {controlKey | shiftKey, digits[static_cast<unsigned>(c - L'0')]};
        if (c >= L'A' && c <= L'X' && c != L'S') return {controlKey | shiftKey, letters[static_cast<unsigned>(c - L'A')]};
        return {};
    }
    constexpr std::array<std::pair<std::wstring_view, UInt32>, 8> functions{{{L"Ctrl+F2", kVK_F2}, {L"Ctrl+F3", kVK_F3},
        {L"Ctrl+F6", kVK_F6}, {L"Ctrl+F7", kVK_F7}, {L"Ctrl+F8", kVK_F8}, {L"Ctrl+F9", kVK_F9},
        {L"Ctrl+F10", kVK_F10}, {L"Ctrl+F11", kVK_F11}}};
    for (const auto& [name, code] : functions) if (label == name) return {controlKey, code};
    return {};
}

void Hotkeys::bind(const std::vector<std::wstring>& labels) {
    if (labels.size() > 12) throw std::invalid_argument("Shortcut count");
    for (auto label = labels.begin(); label != labels.end(); ++label)
        if (!Chord::parse(*label).modifiers || std::find(labels.begin(), label, *label) != label)
            throw std::invalid_argument("Invalid shortcut");
    release();
    if (labels.empty()) return;
    bindings.reserve(labels.size());
    if (api.listen) {
        const EventTypeSpec type{kEventClassKeyboard, kEventHotKeyPressed};
        if (InstallEventHandler(GetApplicationEventTarget(), handle, 1, &type, this, &listener)) return;
    }
    for (const auto& label : labels) {
        const auto chord = Chord::parse(label);
        Binding binding{label, next++, nullptr};
        if (!api.install(chord.code, chord.modifiers, binding.id, &binding.handle)) bindings.push_back(std::move(binding));
    }
}
void Hotkeys::release() noexcept {
    for (const auto& binding : bindings) api.remove(binding.handle);
    bindings.clear();
    if (listener) RemoveEventHandler(std::exchange(listener, nullptr));
}
std::vector<std::wstring> Hotkeys::active() const {
    std::vector<std::wstring> result;
    for (const auto& binding : bindings) result.push_back(binding.label);
    return result;
}
void Hotkeys::press(UInt32 id) {
    const auto found = std::find_if(bindings.begin(), bindings.end(), [&](const auto& b) { return b.id == id; });
    if (found == bindings.end()) return;
    const auto label = found->label; // The action may release the bindings.
    act(label);
}
} // namespace fw::desktop
