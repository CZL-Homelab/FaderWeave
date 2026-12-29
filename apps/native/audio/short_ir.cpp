// SPDX-License-Identifier: AGPL-3.0-only
#include "short_ir.hpp"

namespace fw::audition {
ResponseView earlyReflections() noexcept {
    return {rate,2,2,fx::earlyFrames,fx::earlyTaps};
}

void ShortConvolution::clearHistory() noexcept {
    history.fill({});
    head=0;
}

void ShortConvolution::invalidate() noexcept {
    count=0;
    clearHistory();
}

bool ShortConvolution::load(ResponseView ir) noexcept {
    invalidate();
    if (ir.hz!=rate || ir.inputs!=2 || ir.outputs!=2 ||
        !fx::validReflections(ir.frames,ir.taps)) return false;
    std::copy(ir.taps.begin(),ir.taps.end(),taps.begin());
    count=static_cast<unsigned>(ir.taps.size());
    return true;
}

bool ShortConvolution::process(std::span<Frame> frames) noexcept {
    const auto fail=[&] {
        std::fill(frames.begin(),frames.end(),Frame{});
        invalidate();
        return false;
    };
    if (!ready() || frames.empty() || frames.size()>period) return fail();
    // The three eligible voice inserts are individually bounded at 65536.
    for (const auto s : frames)
        if (!(std::abs(s.l)<=196608 && std::abs(s.r)<=196608)) return fail();

    const unsigned n=static_cast<unsigned>(frames.size());
    const auto first=std::min(n,capacity-head);
    std::copy_n(frames.data(),first,history.data()+head);
    std::copy_n(frames.data()+first,n-first,history.data());
    fx::convolve(frames,history,head,capacity,std::span(taps).first(count));
    head=(head+n)%capacity;
    return true;
}
} // namespace fw::audition
