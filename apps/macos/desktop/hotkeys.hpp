// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <Carbon/Carbon.h>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace fw::desktop {

// System-wide shortcuts. macOS reports only the registered combinations, so no
// keyboard monitoring and no accessibility permission is involved.
class Hotkeys {
public:
    struct System {
        OSStatus (*install)(UInt32 code, UInt32 modifiers, UInt32 id, EventHotKeyRef* out);
        OSStatus (*remove)(EventHotKeyRef);
        bool listen = true; // Tests call press() themselves.
    };
    static const System carbon;
    struct Chord {
        UInt32 modifiers = 0, code = 0;
        static Chord parse(std::wstring_view label) noexcept; // No modifiers if unsupported.
    };

    Hotkeys(System system, std::function<void(const std::wstring&)> pressed) : api(system), act(std::move(pressed)) {}
    ~Hotkeys() { release(); }
    Hotkeys(const Hotkeys&) = delete;
    Hotkeys& operator=(const Hotkeys&) = delete;

    void bind(const std::vector<std::wstring>& labels); // Throws for an unsupported label.
    void release() noexcept;
    std::vector<std::wstring> active() const;
    unsigned count() const noexcept { return static_cast<unsigned>(bindings.size()); }
    void press(UInt32 id);
private:
    struct Binding { std::wstring label; UInt32 id; EventHotKeyRef handle; };
    const System api;
    const std::function<void(const std::wstring&)> act;
    std::vector<Binding> bindings;
    EventHandlerRef listener = nullptr;
    UInt32 next = 1; // Never reused, so a late event cannot reach a newer key.
};
} // namespace fw::desktop
