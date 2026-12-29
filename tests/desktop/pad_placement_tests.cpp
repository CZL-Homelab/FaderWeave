// SPDX-License-Identifier: AGPL-3.0-only
#include "pad_placement.hpp"

using fw::desktop::PadPlacement;

namespace {
bool same(RECT a, RECT b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}
} // namespace

// Geometry only. No HWND, monitor enumeration or desktop changes.
int main() {
    constexpr RECT work{0,40,1920,1080};
    constexpr RECT left{-2560,-120,0,1320};
    const PadPlacement pad{{1496,40,1920,952},work,96};
    if (!same(pad.fit(work,96),pad.bounds)) return 1;
    if (!same(pad.fit(work,96,{316,224}),{1604,40,1920,264})) return 2;
    if (!same(pad.fit(left,144),{-636,-120,0,1248})) return 3;
    if (!same(pad.fit(left,192),{-848,-120,0,1320})) return 4;

    const PadPlacement centered{{-1580,300,-980,900},left,192};
    if (!same(centered.fit(work,96),{810,410,1110,710})) return 5;
    const PadPlacement lost{{-600,-200,-300,20},work,96};
    if (!same(lost.fit(work,96),{0,40,300,260})) return 6;
    const PadPlacement beyond{{1800,900,2100,1120},work,96};
    if (!same(beyond.fit(work,96),{1620,860,1920,1080})) return 7;
    const PadPlacement full{work,work,96};
    if (!same(full.fit(work,96,{316,224}),{0,40,316,264})) return 8;
    return 0;
}
