// Synthetic, device-free checks for fw::LatencyAlignment.
#include "audio/latency_alignment.hpp"
#include <cassert>
#include <iostream>
#include <tuple>
#include <vector>

using namespace fw;
using LA = LatencyAlignment;
using Node = LA::Node;
using NodeClass = LA::NodeClass;
static Node nd(unsigned id, NodeClass k, unsigned proc = 0, unsigned creative = 0,
               unsigned rate = 48000, unsigned domain = 1, bool bypass = false) {
    return Node{id, k, LA::Clock{rate, domain}, proc, creative, bypass};
}
static unsigned findComp(const LA::Plan& p, unsigned from, unsigned to) {
    for (const auto& c : p.compensations) if (c.from == from && c.to == to) return c.frames;
    return 0; // Absence means zero compensation.
}
// Pulse through one branch: impulse delayed by hard latency + compensation.
static unsigned pulsePeak(unsigned hardLatency, unsigned compensation) {
    return hardLatency + compensation; // Peak sample index in a zeroed buffer.
}
static void checkJoinAligned(const LA::Plan& p, const std::vector<std::tuple<unsigned, unsigned, unsigned>>& branches) {
    assert(p.ok());
    unsigned peak = pulsePeak(std::get<1>(branches[0]), findComp(p, std::get<0>(branches[0]), std::get<2>(branches[0])));
    for (const auto& b : branches) {
        const auto v = pulsePeak(std::get<1>(b), findComp(p, std::get<0>(b), std::get<2>(b)));
        assert(v <= peak + 1 && peak <= v + 1); // §四: deviation <= 1 sample.
    }
}
int main() {
    // Dry vs one hard-processing branch: dry gets the full compensation.
    {
        auto p = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 37),
                              nd(3, NodeClass::passthrough)},
                             {{1, 3}, {2, 3}});
        checkJoinAligned(p, {{1, 0, 3}, {2, 37, 3}});
        assert(findComp(p, 1, 3) == 37 && findComp(p, 2, 3) == 0);
    }
    // Unequal multi-branch join.
    {
        auto p = LA::compute({nd(1, NodeClass::processing, 10), nd(2, NodeClass::processing, 200),
                              nd(3, NodeClass::passthrough), nd(4, NodeClass::passthrough)},
                             {{1, 4}, {2, 4}, {3, 4}});
        checkJoinAligned(p, {{1, 10, 4}, {2, 200, 4}, {3, 0, 4}});
        assert(findComp(p, 1, 4) == 190 && findComp(p, 3, 4) == 200);
    }
    // Chained joins: first join aligns, second aligns against aligned output.
    {
        auto p = LA::compute({nd(1, NodeClass::processing, 50), nd(2, NodeClass::passthrough),
                              nd(3, NodeClass::passthrough), nd(4, NodeClass::processing, 30),
                              nd(5, NodeClass::passthrough)},
                             {{1, 3}, {2, 3}, {3, 5}, {4, 5}});
        checkJoinAligned(p, {{1, 50, 3}, {2, 0, 3}});
        assert(findComp(p, 2, 3) == 50);
        // Node 3 output latency is 50; branch 4 arrives at 30 -> +20 at join 5.
        assert(findComp(p, 4, 5) == 20 && findComp(p, 3, 5) == 0);
    }
    // Creative echo delay is excluded: dry is not delayed to chase it.
    {
        auto p = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::creative, 0, 15120),
                              nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}});
        assert(p.ok() && p.compensations.empty());
    }
    // Bypassed processing contributes no hard latency.
    {
        auto p = LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 240, 0, 48000, 1, true),
                              nd(3, NodeClass::passthrough)}, {{1, 3}, {2, 3}});
        assert(p.ok() && p.compensations.empty());
    }
    // Rejections: mixed clock, cycle, overflow, unknown, dangling, invalid, duplicate, empty.
    assert(!LA::compute({nd(1, NodeClass::passthrough, 0, 0, 48000), nd(2, NodeClass::passthrough, 0, 0, 44100)},
                        {{1, 2}}).ok());
    assert(LA::compute({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)}, {{1, 2}, {2, 1}}).problem == LA::Problem::cycle);
    assert(LA::compute({nd(1, NodeClass::processing, 48000), nd(2, NodeClass::processing, 48000)}, {{1, 2}}).problem == LA::Problem::invalidLatency);
    assert(!LA::compute({nd(1, NodeClass::unknown)}, {}).ok());
    assert(!LA::compute({nd(1, NodeClass::passthrough)}, {{1, 9}}).ok());
    assert(!LA::compute({nd(1, NodeClass::processing, 48001)}, {}).ok());
    assert(!LA::compute({nd(1, NodeClass::passthrough), nd(1, NodeClass::passthrough)}, {}).ok());
    assert(LA::compute({}, {}).problem == LA::Problem::empty);
    // Holder: a failed update keeps the previous valid plan untouched.
    {
        LA::Holder h;
        assert(h.update({nd(1, NodeClass::passthrough), nd(2, NodeClass::processing, 12), nd(3, NodeClass::passthrough)},
                        {{1, 3}, {2, 3}}));
        assert(findComp(h.current(), 1, 3) == 12);
        assert(!h.update({nd(1, NodeClass::passthrough), nd(2, NodeClass::passthrough)}, {{1, 2}, {2, 1}}));
        assert(findComp(h.current(), 1, 3) == 12 && h.current().compensations.size() == 1);
    }
    std::cout << "latency_alignment_tests: ok\n";
    return 0;
}
