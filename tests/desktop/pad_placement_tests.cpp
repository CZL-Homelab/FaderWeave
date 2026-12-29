// SPDX-License-Identifier: AGPL-3.0-only
// Studio includes COM declarations (and the SDK's "small" macro) before Pad.
#include <unknwn.h>
#include "pad_placement.hpp"
#include <cstdio>

using fw::desktop::PadPlacement;
using fw::desktop::PadPositions;

namespace {
bool same(RECT a, RECT b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// Synthetic caption and borders in physical pixels. PadPlacement holds the
// outer GetWindowRect, while the requested compact size is the client area.
constexpr RECT primary{0,0,1920,1080}, leftWork{-1920,0,0,1080};
constexpr RECT leftClient{-1884,48,-1404,348}, primaryClient{24,32,344,232};
constexpr RECT border96{8,30,8,8}, border144{12,45,12,12};
// The non-client metrics are individually rounded, not scaled copies.
constexpr RECT border120{10,38,10,10}, border168{14,52,14,14};
unsigned measurements=0;
bool insets(UINT dpi, RECT& result) noexcept {
    ++measurements;
    switch (dpi) {
    case 96: result=border96; break;
    case 120: result=border120; break;
    case 144: result=border144; break;
    case 168: result=border168; break;
    case 192: result={16,60,16,16}; break;
    default: return false;
    }
    return true;
}
constexpr RECT client(RECT frame, RECT border) {
    return {frame.left+border.left,frame.top+border.top,frame.right-border.right,frame.bottom-border.bottom};
}
bool expect(const char* step, RECT result, RECT target) {
    if (same(result,target)) return true;
    std::fprintf(stderr,"%s: (%ld,%ld)-(%ld,%ld), expected (%ld,%ld)-(%ld,%ld)\n",step,
        result.left,result.top,result.right,result.bottom,target.left,target.top,target.right,target.bottom);
    return false;
}
bool fractional() {
    // Same logical client offset (24,40) and size (320,200), both work
    // areas inset from the desktop origin, one above and one to the left.
    constexpr PadPlacement west{{-2556,85,-2136,383},{-2576,73,-16,1513},120};
    constexpr PadPlacement east{{1948,-1062,2536,-646},{1920,-1080,4480,360},168};
    const auto result=west.fit(east.work,east.dpi,{},true,insets);
    if (!expect("125% client",client(west.bounds,border120),{-2546,123,-2146,373}) ||
        !expect("125% to 175% client",client(result,border168),{1962,-1010,2522,-660})) return false;

    // Expected outer frames computed independently from the same client.
    constexpr PadPlacement sites[]{
        {{16,10,352,248},primary,96}, west, {{-1896,15,-1392,372},leftWork,144}, east,
        {{3872,60,4544,536},{3840,40,7680,2200},192}
    };
    constexpr PadPlacement normal{{-636,715,-16,1513},west.work,120};
    for (const auto& start : sites) for (const auto& end : sites) {
        PadPositions slots{normal,start};
        PadPlacement live{start.bounds,end.work,end.dpi};
        measurements=0;
        live.bounds=slots.rescue(true,live,true,insets);
        if (measurements!=(start.dpi==end.dpi ? 0u : 2u)) return false;
        if (!expect("detached compact",live.bounds,end.bounds) ||
            !expect("repeat rescue",slots.rescue(true,live,true,insets),end.bounds)) return false;
        slots.at(true)=live;
        if (!expect("return to source",slots.compact.fit(start.work,start.dpi,{},true,insets),start.bounds) ||
            !expect("reopen normal",slots.normal.fit(east.work,168,{},true,insets),{3612,-756,4480,360}))
            return false;
    }
    // On a connected display use fractional travel. At the same DPI a
    // moved taskbar should not force a detached-screen inset calculation.
    const PadPlacement middle{{400,150,600,350},{0,0,1000,500},120};
    if (!expect("connected travel",middle.fit({-2000,30,0,930},120,{},false,insets),
                {-1100,380,-900,580})) return false;
    if (!expect("clip to work area",west.fit({60,-380,330,-120},168,{},true,insets),
                {60,-380,330,-120})) return false;
    // A missing target metric must not mix a client size with a frame size.
    return expect("missing metrics",west.fit(primary,216,{},true,insets),west.fit(primary,216,{},true));
}
bool delayedDpi() {
    constexpr RECT destination{100,-600,1000,0};
    const PadPlacement saved{{-1096,100,-424,576},leftWork,192};
    PadPositions slots{{},saved};
    PadPlacement live{saved.bounds,destination,192};
    live.bounds=slots.rescue(true,live,true,insets);
    if (!expect("clipped at source DPI",live.bounds,{328,-500,1000,-24})) return false;
    // Reusing this intermediate frame would move the window 152 px right.
    if (saved.canSaveRescue(live.dpi)) slots.at(true)=live;
    live.dpi=96;
    live.bounds=slots.rescue(true,live,true,insets);
    if (!expect("delayed DPI notification",live.bounds,{512,-550,848,-312}) ||
        !saved.canSaveRescue(live.dpi)) return false;
    slots.at(true)=live;
    return expect("settled rescue",slots.rescue(true,live,false,insets),live.bounds);
}
bool removal() {
    constexpr PadPositions onLeft{{{-1800,144,-1050,1044},leftWork,144},
                                  {{-1896,3,-1392,360},leftWork,144}};
    constexpr PadPositions onPrimary{{{80,96,580,696},primary,96},{{16,2,352,240},primary,96}};
    constexpr PadPositions peer{{{1496,0,1920,912},primary,96},{{1584,842,1920,1080},primary,96}};
    PadPositions first=peer, second=onLeft;
    const auto& saved=second.compact;
    if (!expect("left compact",client(saved.fit(leftWork,144),border144),leftClient)) return false;

    // A display change can precede the new DPI. Never infer the old work
    // area from the nearest remaining monitor, or rescale the interim frame.
    PadPlacement live{saved.bounds,primary,144};
    live.bounds=second.rescue(true,live,true,insets);
    if (!expect("before DPI notification",live.bounds,{24,3,528,360})) return false;
    live.dpi=96;
    live.bounds=second.rescue(true,live,true,insets);
    if (!expect("after DPI notification",client(live.bounds,border96),primaryClient)) return false;
    live.bounds=saved.bounds;
    if (!expect("stale frame at new DPI",second.rescue(true,live,true,insets),onPrimary.compact.bounds)) return false;
    live.bounds=onPrimary.compact.bounds;
    if (!expect("already moved",second.rescue(true,live,true,insets),live.bounds)) return false;
    const PadPlacement shifted{{500,120,836,358},primary,96};
    if (!expect("connected peer moved",first.rescue(true,shifted,false,insets),shifted.bounds) ||
        !expect("work area inset",client(saved.fit({0,40,1280,720},96,{},true,insets),border96),
                {24,72,344,272})) return false;

    // Closing while compact still reopens normal. Exercise both saved
    // slots on two independent pads, in both directions, at exact ratios.
    for (int round=0; round<16; ++round) {
        for (const auto& destination : {onPrimary,onLeft}) {
            for (const bool isCompact : {false,true}) {
                const auto& expected=isCompact ? destination.compact : destination.normal;
                auto& slot=second.at(isCompact);
                const RECT next=slot.fit(expected.work,expected.dpi,{},true,insets);
                if (!expect(isCompact ? "restore compact" : "reopen normal",next,expected.bounds)) return false;
                slot={next,expected.work,expected.dpi};
                if (!expect("restore again",slot.fit(slot.work,slot.dpi),next) ||
                    !expect("rescue again",second.rescue(isCompact,slot,false,insets),next)) return false;
                const auto& other=first.at(isCompact);
                if (!expect("other pad",first.rescue(isCompact,other,false,insets),
                            isCompact ? peer.compact.bounds : peer.normal.bounds)) return false;
            }
            const auto frame=second.compact.bounds;
            if (destination.compact.dpi==96) {
                if (!expect("primary client",client(frame,border96),primaryClient)) return false;
            } else if (!expect("negative client",client(frame,border144),leftClient)) return false;
        }
    }
    // A small destination must still contain the entire frame. Respect
    // work-area origins and right/bottom attachment on a larger display.
    return expect("small work area",second.compact.fit({10,40,310,240},96,{},true,insets),{10,40,310,240}) &&
        expect("edge attachment",first.compact.fit({-3000,60,0,1680},144,{},true,insets),{-504,1323,0,1680});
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
    if (!removal()) return 9;
    if (!fractional()) return 10;
    if (!delayedDpi()) return 11;
    std::printf("Pad placement passed: 96/120/144/168/192 DPI, 25 pairs, 2 pads, 16 round trips, "
                "%zu bytes per pad (was %zu).\n",
                sizeof(PadPositions),2*sizeof(PadPlacement));
    return 0;
}
