// SPDX-License-Identifier: AGPL-3.0-only
// Standalone synthetic tests for fw::listener_provenance. No devices,
// permissions, files or audio: compile directly with g++ -std=c++20.
#include "audio/listener_provenance.hpp"

#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace {
using namespace fw::listener_provenance;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkEq(unsigned got, unsigned want, const char* message) {
    if (got != want) throw std::runtime_error(message);
}

void checkEq(std::uint64_t got, std::uint64_t want, const char* message) {
    if (got != want) throw std::runtime_error(message);
}

using Source = fw::listener_provenance::Source;
using In = InputId;

static_assert(!std::is_copy_constructible_v<ListenerClock>, "clock cannot be copied");
static_assert(!std::is_copy_assignable_v<ListenerClock>, "clock cannot be copy-assigned");
static_assert(!std::is_move_constructible_v<ListenerClock>, "clock cannot be moved");
static_assert(!std::is_move_assignable_v<ListenerClock>, "clock cannot be move-assigned");

ListenerConfig trusted(unsigned listener) { return ListenerConfig{listener, true, true}; }

// JS reference preview, remapped from n1..n8 to ids 0..7:
//   n1 sum(in1,in2)  n2 sum(n1,in3)  n3 delay(n2)  n4 sum(n3,in4)
//   n5 shared(n4)    n6 duck(in5, key n2)          n7 sum(n5,n6)
//   n8 meter(n7)
Graph preview() {
    Graph graph;
    check(graph.add(Node::sum(0, Source::fromInput(In::HostMic), Source::fromInput(In::PhoneMic))), "add n1");
    check(graph.add(Node::sum(1, Source::node(0), Source::fromInput(In::TabletMic))), "add n2");
    check(graph.add(Node::delay(2, Source::node(1))), "add n3");
    check(graph.add(Node::sum(3, Source::node(2), Source::fromInput(In::ObsReturn))), "add n4");
    check(graph.add(Node::shared(4, Source::node(3))), "add n5");
    check(graph.add(Node::duck(5, Source::fromInput(In::PlayerTrack), Source::node(1))), "add n6");
    check(graph.add(Node::sum(6, Source::node(4), Source::node(5))), "add n7");
    check(graph.add(Node::meter(7, Source::node(6))), "add n8");
    return graph;
}

bool closedContains(const TraceResult& result, unsigned id) {
    for (unsigned i = 0; i < result.closedCount; ++i)
        if (result.closed[i] == id) return true;
    return false;
}

void provenanceAndExclusions() {
    static_assert(static_cast<unsigned>(In::HostMic) == 0, "HostMic bit 0");
    static_assert(static_cast<unsigned>(In::PhoneMic) == 1, "PhoneMic bit 1");
    static_assert(static_cast<unsigned>(In::TabletMic) == 2, "TabletMic bit 2");
    static_assert(static_cast<unsigned>(In::ObsReturn) == 3, "ObsReturn bit 3");
    static_assert(static_cast<unsigned>(In::PlayerTrack) == 4, "PlayerTrack bit 4");
    check(excludedMaskFor(1) == std::optional<unsigned>(0), "L1 excludes nothing");
    check(excludedMaskFor(2) == std::optional<unsigned>(inputBit(In::PlayerTrack)), "L2 excludes PlayerTrack");
    check(excludedMaskFor(3) == std::optional<unsigned>(inputBit(In::TabletMic) | inputBit(In::PlayerTrack)),
          "L3 excludes TabletMic+PlayerTrack");
    check(excludedMaskFor(4) == std::optional<unsigned>(inputBit(In::ObsReturn) | inputBit(In::PlayerTrack)),
          "L4 excludes ObsReturn+PlayerTrack");
    check(!excludedMaskFor(0).has_value() && !excludedMaskFor(5).has_value(), "bad listener has no exclusion");

    const Graph graph = preview();
    // L1, all sends open: nothing blocked, shared passes, duck triggers on voices.
    const auto l1 = traceGraph(graph, trusted(1), 31, 6);
    check(l1.valid, "L1 trace valid");
    checkEq(l1.audio, 31, "L1 hears all inputs");
    checkEq(l1.triggers, 7, "L1 duck triggers are host+phone+tablet");
    checkEq(l1.closedCount, 0, "L1 closes nothing");

    // L2: PlayerTrack excluded, so the duck target is blocked and the
    // shared branch still passes the remaining inputs.
    const auto l2 = traceGraph(graph, trusted(2), 31, 6);
    check(l2.valid, "L2 trace valid");
    checkEq(l2.audio, 15, "L2 audio excludes PlayerTrack");
    checkEq(l2.triggers, 0, "L2 inactive duck target has no detector");
    checkEq(l2.closedCount, 0, "L2 shared branch stays open");

    // Guest rebuild: L3 loses TabletMic (and PlayerTrack), L4 loses
    // ObsReturn (and PlayerTrack). The private branch rebuilds from the
    // allowed inputs; the premixed shared branch closes.
    const auto g3 = traceGraph(graph, trusted(3), 31, 3);
    check(g3.valid, "L3 n4 valid");
    checkEq(g3.audio, 11, "L3 n4 rebuilds without TabletMic: host+phone+obs");
    const auto g3out = traceGraph(graph, trusted(3), 31, 6);
    check(g3out.valid, "L3 output valid");
    checkEq(g3out.audio, 0, "L3 output zeroed by closed shared branch");
    checkEq(g3out.triggers, 0, "L3 output triggers zeroed");
    check(closedContains(g3out, 4), "L3 records shared node as closed");

    const auto g4 = traceGraph(graph, trusted(4), 31, 3);
    check(g4.valid, "L4 n4 valid");
    checkEq(g4.audio, 7, "L4 n4 rebuilds without ObsReturn: host+phone+tablet");
    const auto g4out = traceGraph(graph, trusted(4), 31, 6);
    check(g4out.valid, "L4 output valid");
    check(closedContains(g4out, 4), "L4 records shared node as closed");

    // A blocked input does not zero a non-shared node.
    checkEq(g3.audio, 11, "blocked tablet does not zero delay/sum audio");
    // Every send closed: shared closes even for L1.
    const auto closedAll = traceGraph(graph, trusted(1), 0, 6);
    check(closedAll.valid, "empty mask trace still valid");
    checkEq(closedAll.audio, 0, "empty mask hears nothing");
    check(closedContains(closedAll, 4), "empty mask closes shared");

    // Fail closed: bad listener, non-probe, non-rehearsal, wide mask.
    check(!traceGraph(graph, ListenerConfig{0, true, true}, 31, 6).valid, "listener 0 rejected");
    check(!traceGraph(graph, ListenerConfig{5, true, true}, 31, 6).valid, "listener 5 rejected");
    check(!traceGraph(graph, ListenerConfig{3, false, true}, 31, 6).valid, "non-probe rejected");
    check(!traceGraph(graph, ListenerConfig{3, true, false}, 31, 6).valid, "non-rehearsal rejected");
    check(!traceGraph(graph, trusted(3), 32, 6).valid, "openMask outside 5 bits rejected");
    const auto bad = traceGraph(graph, ListenerConfig{3, false, true}, 31, 6);
    checkEq(bad.audio, 0, "rejection returns no partial audio");
    checkEq(bad.closedCount, 0, "rejection returns no partial closed list");
}

void duckFollowsOpenMask() {
    const Graph graph = preview();
    // L1 has no exclusions: for every 5-bit mask the duck target hears
    // only the player bit, and triggers follow the open voice bits,
    // never entering the audio sum.
    for (unsigned mask = 0; mask < 32; ++mask) {
        const auto result = traceGraph(graph, trusted(1), mask, 5);
        check(result.valid, "duck mask trace valid");
        checkEq(result.audio, mask & 16, "duck audio is player only");
        checkEq(result.triggers, (mask & 16) != 0 ? (mask & 7) : 0, "duck triggers follow open voices");
    }
    // With L3, tablet is excluded from the key mask even when open.
    const auto l3 = traceGraph(graph, trusted(3), 31, 5);
    check(l3.valid, "L3 duck valid");
    checkEq(l3.audio, 0, "L3 duck target (player) excluded");
    checkEq(l3.triggers, 0, "L3 duck triggers gated by inactive target");
    // A duck whose key is blocked still propagates blocked, but the
    // target audio itself is preserved (non-shared nodes are not zeroed).
    Graph keyed;
    check(keyed.add(Node::duck(0, Source::fromInput(In::HostMic), Source::fromInput(In::PlayerTrack))), "keyed duck");
    const auto keyBlocked = traceGraph(keyed, trusted(2), 1, 0); // player closed, host open
    check(keyBlocked.valid, "key-blocked duck valid");
    checkEq(keyBlocked.audio, 1, "duck keeps target audio when key blocked");
    check(keyBlocked.triggers == 0, "duck triggers masked by open mask");
}

void graphRejection() {
    const auto invalid = [](const Graph& graph, unsigned output = 6) {
        const auto result = traceGraph(graph, trusted(3), 31, output);
        check(!result.valid && result.audio == 0 && result.triggers == 0 && result.closedCount == 0,
              "invalid graph fails closed");
    };
    // Meter as input, as key, and as the output itself.
    {
        Graph graph = preview();
        check(graph.add(Node::sum(8, Source::node(7), Source::fromInput(In::PhoneMic))), "meter-as-input node");
        invalid(graph, 8);
    }
    {
        Graph graph = preview();
        check(graph.add(Node::duck(8, Source::fromInput(In::PlayerTrack), Source::node(7))), "meter-as-key node");
        invalid(graph, 8);
    }
    invalid(preview(), 7); // Meter as output.
    // Disconnected cycle and cycle through a detector key.
    {
        Graph graph;
        check(graph.add(Node::delay(0, Source::node(1))), "cycle a");
        check(graph.add(Node::delay(1, Source::node(0))), "cycle b");
        check(graph.add(Node::sum(2, Source::fromInput(In::HostMic), Source::fromInput(In::PhoneMic))), "output");
        invalid(graph, 2);
    }
    {
        Graph graph;
        check(graph.add(Node::duck(0, Source::fromInput(In::PlayerTrack), Source::node(1))), "duck cycle");
        check(graph.add(Node::delay(1, Source::node(0))), "key cycle");
        invalid(graph, 0);
    }
    {
        Graph graph;
        check(graph.add(Node::delay(0, Source::node(0))), "self cycle");
        invalid(graph, 0);
    }
    // Missing output, duplicate ids, >16 nodes, malformed nodes.
    invalid(preview(), 15);
    invalid(preview(), 99);
    {
        Graph graph;
        check(graph.add(Node::delay(0, Source::fromInput(In::HostMic))), "first node");
        check(graph.add(Node::delay(0, Source::fromInput(In::PhoneMic))), "duplicate id added to graph");
        invalid(graph, 0);
    }
    {
        Graph graph;
        for (unsigned i = 0; i < 16; ++i)
            check(graph.add(Node::delay(i, Source::fromInput(In::HostMic))), "fill to 16");
        check(!graph.add(Node::delay(15, Source::fromInput(In::PhoneMic))), "17th node refused by builder");
        checkEq(graph.count, 16, "builder caps at 16");
        graph.count = 17; // Malformed representation, as from untrusted data.
        invalid(graph, 0);
    }
    {
        Graph graph;
        Node bad = Node::delay(0, Source::fromInput(In::HostMic));
        bad.kind = static_cast<NodeKind>(99);
        check(graph.add(bad), "unknown kind node");
        invalid(graph, 0);
    }
    {
        Graph graph;
        check(graph.add(Node::sum(0, Source::fromInput(In::HostMic), Source::fromInput(In::PhoneMic))), "sum ok");
        Node bad = Node::delay(1, Source::fromInput(In::HostMic));
        bad.inputCount = 2; // Arity mismatch.
        check(graph.add(bad), "arity mismatch node");
        invalid(graph, 0);
    }
    {
        Graph graph;
        Node bad = Node::delay(0, Source::fromInput(In::HostMic));
        bad.hasKey = true; // Only duck may carry a key.
        check(graph.add(bad), "keyed delay");
        invalid(graph, 0);
    }
    {
        Graph graph;
        Node bad = Node::duck(0, Source::fromInput(In::PlayerTrack), Source::fromInput(In::HostMic));
        bad.hasKey = false; // Duck without a key.
        check(graph.add(bad), "keyless duck");
        invalid(graph, 0);
    }
    {
        Graph graph;
        check(graph.add(Node::delay(0, Source::fromInput(static_cast<InputId>(99)))), "unknown input");
        invalid(graph, 0);
    }
    {
        Graph graph;
        check(graph.add(Node::delay(0, Source::node(9))), "dangling node source");
        invalid(graph, 0);
    }
    // A trace must not mutate the caller's graph.
    Graph graph = preview();
    const Graph before = graph;
    check(traceGraph(graph, trusted(3), 31, 6).valid, "immutability trace");
    check(graph.count == before.count, "graph count unchanged");
    for (unsigned i = 0; i < graph.count; ++i)
        check(graph.nodes[i].id == before.nodes[i].id && graph.nodes[i].kind == before.nodes[i].kind &&
                  graph.nodes[i].inputCount == before.nodes[i].inputCount &&
                  graph.nodes[i].hasKey == before.nodes[i].hasKey,
              "graph node unchanged");
}

void duckKeysUseOnlyEligibleVoices() {
    // L1 excludes nothing, so the unverified OBS return (bit 3) and the
    // player track (bit 4) are observable audio. They must still never
    // become duck detector triggers: only the three voice inputs may.
    Graph returnAndVoice;
    check(returnAndVoice.add(Node::sum(1, Source::fromInput(In::ObsReturn),
                                       Source::fromInput(In::HostMic))),
          "return+host key");
    check(returnAndVoice.add(Node::duck(0, Source::fromInput(In::PlayerTrack),
                                        Source::node(1))),
          "player target keyed by return+host");
    const auto r1 = traceGraph(returnAndVoice, trusted(1), 31, 0);
    check(r1.valid, "return+host key trace valid");
    checkEq(r1.audio, 16, "duck audio stays the player target only");
    checkEq(r1.triggers, 1, "only the host voice in the key triggers");

    Graph nonVoiceKey;
    check(nonVoiceKey.add(Node::sum(1, Source::fromInput(In::ObsReturn),
                                    Source::fromInput(In::PlayerTrack))),
          "OBS+player key");
    check(nonVoiceKey.add(Node::duck(0, Source::fromInput(In::PlayerTrack),
                                     Source::node(1))),
          "player target keyed by OBS+player");
    const auto r2 = traceGraph(nonVoiceKey, trusted(1), 31, 0);
    check(r2.valid, "non-voice key trace valid");
    checkEq(r2.audio, 16, "non-voice key leaves target audio intact");
    checkEq(r2.triggers, 0, "OBS return and player never trigger");

    // The same provenance survives a listener clock query and a clean reset
    // while the old generation remains retired.
    ListenerClock clock(1, true, true);
    const auto generation = clock.begin();
    const auto current = clock.query(generation, nonVoiceKey, 31, 0);
    check(current.valid && current.triggers == 0, "clock current generation excludes non-voice trigger");
    const auto next = clock.reset();
    check(next != generation, "reset starts a new generation");
    check(!clock.query(generation, nonVoiceKey, 31, 0).valid, "old clock generation stays retired");
    const auto fresh = clock.query(next, returnAndVoice, 31, 0);
    check(fresh.valid && fresh.triggers == 1, "new generation keeps only the voice trigger");

    // L2 excludes the player target entirely, so the detector stays empty.
    const auto l2 = traceGraph(returnAndVoice, trusted(2), 31, 0);
    check(l2.valid, "L2 trace valid");
    checkEq(l2.audio, 0, "L2 excludes the player target");
    checkEq(l2.triggers, 0, "inactive L2 target has no detector");
}

void clockAccept() {
    ListenerClock clock(3, true, true);
    check(!clock.active(), "clock inactive before begin");
    check(!clock.accept(ListenerClock::Ticket{}, 0, 4, 31), "accept before begin refused");
    const auto ticket = clock.begin();
    check(ticket.valid(), "begin issues a valid owner-bound ticket");
    check(clock.active(), "clock active after begin");
    checkEq(clock.nextFrame(), 0, "begin resets nextFrame to 0");
    check(clock.accept(ticket, 0, 4, 31), "contiguous first range accepted");
    checkEq(clock.nextFrame(), 4, "accept advances nextFrame");
    check(clock.hasAccepted() && clock.lastAcceptedMask() == 31, "accepted mask recorded");
    checkEq(clock.acceptedRanges(), 1, "one accepted range");
    check(clock.accept(ticket, 4, 4, 0), "contiguous second range accepted");
    checkEq(clock.nextFrame(), 8, "second range advances");
    // Gap, duplicate and backward ranges are refused without advancing.
    check(!clock.accept(ticket, 9, 1, 31), "gap refused");
    check(!clock.accept(ticket, 4, 4, 31), "duplicate refused");
    check(!clock.accept(ticket, 0, 1, 31), "backward refused");
    check(!clock.accept(ticket, 8, 0, 31), "empty range refused");
    check(!clock.accept(ticket, 8, 1, 32), "wide input mask refused");
    checkEq(clock.nextFrame(), 8, "refusals do not advance");
    checkEq(clock.acceptedRanges(), 2, "refusals do not record ranges");
    checkEq(clock.lastAcceptedMask(), 0, "refusals do not overwrite mask");
    check(clock.accept(ticket, 8, 2, 7), "clock still accepts after refusals");
    // Overflow: a range ending past the frame space is refused.
    ListenerClock overflow(1, true, true);
    const auto overflowTicket = overflow.begin();
    check(overflow.accept(overflowTicket, 0, std::numeric_limits<std::uint64_t>::max(), 31), "max-size first range");
    check(!overflow.accept(overflowTicket, std::numeric_limits<std::uint64_t>::max(), 1, 31), "overflow past max refused");
    checkEq(overflow.nextFrame(), std::numeric_limits<std::uint64_t>::max(), "overflow refusal does not advance");
    ListenerClock overflow2(1, true, true);
    const auto overflow2Ticket = overflow2.begin();
    check(overflow2.accept(overflow2Ticket, 0, 10, 31), "overflow2 seed");
    check(!overflow2.accept(overflow2Ticket, 10, std::numeric_limits<std::uint64_t>::max() - 9, 31), "summing overflow refused");
    checkEq(overflow2.nextFrame(), 10, "summing overflow does not advance");
    // Untrusted clocks never accept.
    ListenerClock untrusted(3, true, false);
    const auto untrustedTicket = untrusted.begin();
    check(!untrusted.accept(untrustedTicket, 0, 1, 31), "non-rehearsal clock refuses");
    ListenerClock badListener(5, true, true);
    const auto badListenerTicket = badListener.begin();
    check(!badListener.accept(badListenerTicket, 0, 1, 31), "bad listener clock refuses");
}

void clockResetAndGeneration() {
    const Graph graph = preview();
    ListenerClock clock(3, true, true);
    const auto oldGeneration = clock.begin();
    check(clock.accept(oldGeneration, 0, 4, 31), "old generation accepts");
    const auto traced = clock.query(oldGeneration, graph, 31, 6);
    check(traced.valid && traced.closedCount == 1, "current generation query records closed");
    checkEq(clock.closedHistoryCount(), 1, "closed history has shared node");
    checkEq(clock.closedHistory()[0], 4, "closed history entry is shared id");

    const auto newGeneration = clock.reset();
    check(newGeneration != oldGeneration, "reset starts a new generation");
    checkEq(clock.nextFrame(), 0, "reset returns to frame 0");
    check(!clock.hasAccepted(), "reset clears accepted history");
    checkEq(clock.lastAcceptedMask(), 0, "reset clears accepted mask");
    checkEq(clock.acceptedRanges(), 0, "reset clears accepted range count");
    checkEq(clock.closedHistoryCount(), 0, "reset clears closed history");

    // Stale generation query fails closed and records nothing.
    const auto stale = clock.query(oldGeneration, graph, 31, 6);
    check(!stale.valid, "stale generation query invalid");
    checkEq(stale.audio, 0, "stale generation returns no audio");
    checkEq(stale.triggers, 0, "stale generation returns no triggers");
    checkEq(stale.closedCount, 0, "stale generation returns no closed list");
    checkEq(clock.closedHistoryCount(), 0, "stale query records no history");

    // Old ticket and old frame positions are no longer acceptable; the
    // fresh ticket accepts from frame 0.
    check(!clock.accept(oldGeneration, 0, 4, 31), "stale ticket refused even at frame 0");
    check(!clock.accept(newGeneration, 4, 4, 31), "pre-reset frame position refused");
    check(clock.accept(newGeneration, 0, 4, 31), "new generation accepts from frame 0");
    const auto fresh = clock.query(newGeneration, graph, 31, 6);
    check(fresh.valid, "new generation query valid");
    checkEq(clock.closedHistoryCount(), 1, "new generation records closed again");

    // begin() also starts a new generation and clears history.
    const auto third = clock.begin();
    check(third != newGeneration, "begin starts a new generation");
    checkEq(clock.closedHistoryCount(), 0, "begin clears closed history");
    check(!clock.query(newGeneration, graph, 31, 6).valid, "previous generation now stale");
    check(clock.query(third, graph, 31, 6).valid, "latest generation query valid");

    // Querying before any begin fails closed.
    ListenerClock cold(3, true, true);
    check(!cold.query(ListenerClock::Ticket{}, graph, 31, 6).valid, "unbegun clock query fails closed");
    check(!cold.query(ListenerClock::Ticket{1, 1}, graph, 31, 6).valid,
          "unbegun clock rejects any generation");
}

void clockOwnerBoundTickets() {
    const Graph graph = preview();
    ListenerClock a(3, true, true), b(3, true, true);
    const auto ticketA = a.begin();
    const auto ticketB = b.begin();
    check(ticketA.valid() && ticketB.valid(), "independent clocks issue valid tickets");
    checkEq(ticketA.generation, 1, "clock A starts at generation 1");
    checkEq(ticketB.generation, 1, "clock B also starts at generation 1");
    check(ticketA.owner != 0 && ticketB.owner != 0 && ticketA.owner != ticketB.owner,
          "independent clocks have distinct non-zero owners");
    check(ticketA != ticketB, "owner makes same-generation tickets distinct");

    // Foreign owner tickets are refused and record or advance nothing.
    const auto foreign = b.query(ticketA, graph, 31, 6);
    check(!foreign.valid && foreign.audio == 0 && foreign.triggers == 0 &&
              foreign.closedCount == 0,
          "foreign ticket query fails closed with empty result");
    checkEq(b.closedHistoryCount(), 0, "foreign query records no history");
    check(!b.accept(ticketA, 0, 4, 31), "foreign ticket accept refused");
    checkEq(b.nextFrame(), 0, "foreign accept does not advance");
    check(!b.hasAccepted(), "foreign accept records nothing");

    // Both owners continue normally with their own tickets.
    check(b.accept(ticketB, 0, 2, 31), "owner B own accept works after foreign refusal");
    check(b.query(ticketB, graph, 31, 6).valid, "owner B own query works");
    checkEq(b.closedHistoryCount(), 1, "owner B records its own closed history");
    check(a.accept(ticketA, 0, 4, 31), "owner A own accept works");
    check(a.query(ticketA, graph, 31, 6).valid, "owner A own query works");

    // Same owner reset keeps the owner but retires the old ticket.
    const auto oldTicket = ticketA;
    const auto freshTicket = a.reset();
    check(freshTicket != oldTicket && freshTicket.owner == oldTicket.owner,
          "reset keeps owner and changes generation");
    check(!a.query(oldTicket, graph, 31, 6).valid, "old ticket query refused");
    check(!a.accept(oldTicket, 0, 1, 31), "old ticket accept refused even at frame 0");
    check(a.query(freshTicket, graph, 31, 6).valid, "fresh ticket query valid");
    check(a.accept(freshTicket, 0, 1, 31), "fresh ticket accepts");
}

} // namespace

int main() {
    try {
        provenanceAndExclusions();
        duckFollowsOpenMask();
        graphRejection();
        duckKeysUseOnlyEligibleVoices();
        clockAccept();
        clockResetAndGeneration();
        clockOwnerBoundTickets();
        std::cout << "listener provenance: exclusions, duck, graph rejection, clock/reset ok\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
