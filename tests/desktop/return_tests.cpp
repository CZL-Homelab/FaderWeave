// SPDX-License-Identifier: AGPL-3.0-only
// Exercise the actual application return queue and session, without WASAPI.
#include "audio/follow.hpp"
#include "audio/session.hpp"
#include <array>
#include <chrono>
#include <iostream>
#include <semaphore>
#include <stdexcept>
#include <thread>

namespace fw {
struct Simulation {
    static bool pending(Session& session) {
        std::lock_guard lock(session.mutex);
        return session.controlPending.load();
    }
};
} // namespace fw

namespace {
using namespace fw;
using namespace std::chrono_literals;
using Block = std::array<Frame,period>;
constexpr unsigned cut=17, blocks=28;
using Reference = std::array<Block,blocks>;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

// The test publishes frames between pump iterations, so a control boundary
// always sees exactly the same queue contents, independent of thread speed.
struct Script final : Backend, Backend::Exchange {
    std::binary_semaphore parked{0};
    std::counting_semaphore<4> resume{0};
    ReturnAudio audio;
    Block outputs[2]{};
    PortPtr app, destination;
    unsigned drains = 0;

    void awaitBlock() { check(parked.try_acquire_for(2s), "pump timeout"); }
    void tick() { resume.release(); awaitBlock(); }
    void wait(unsigned) override { parked.release(); resume.acquire(); }
    void cancel() noexcept override { resume.release(); }
    Backend::Exchange* exchangeService() noexcept override { return this; }
    PortPtr prepare(const Device&) override { return std::make_unique<Port>(); }
    PortPtr exchange(Side side, unsigned, PortPtr next) noexcept override {
        next.swap(side==Side::input ? app : destination);
        return next;
    }
    unsigned open(Side side, unsigned slot, const Device&) override {
        if (side==Side::input) app=std::make_unique<Port>();
        else if (!slot) destination=std::make_unique<Port>();
        return side==Side::output ? period : 0;
    }
    void read(unsigned slot, Feed& feed) override {
        if (app) throw Fault::process;
        ++drains;
        audio.drain(slot,feed);
    }
    void write(unsigned slot, Feed& feed) override { feed.render(slot,outputs[slot]); }
    void enter() override {}
    void start(Side,unsigned) override {}
    void ready() override {}
    void leavePump() noexcept override {}
    void close() noexcept override { app.reset(); destination.reset(); }
};

Script* script;
std::unique_ptr<Backend> create() {
    auto backend=std::make_unique<Script>();
    script=backend.get();
    return backend;
}

enum class Change { none, swap, reopen, coalesced, both };
unsigned exercise(Change change, const char* label, Reference& reference) {
    const bool swapping=change==Change::swap || change==Change::both;
    const bool coalescing=change==Change::coalesced || change==Change::both;
    Session session(create);
    Patch patch;
    patch.inputs[0].kind=Kind::app;
    patch.outputs[0].kind=patch.outputs[1].kind=Kind::output;
    Matrix mix;
    mix.inputs=1;
    mix.outputs=2;
    mix.sends[0][0]=mix.sends[0][1]={1,1};
    if (change==Change::both) mix.alignment[0].frames=727;
    mix.alignment[1].frames=553;
    auto closed=mix;
    closed.sends[0][0]={};
    session.start(patch,mix,false);
    script->awaitBlock();
    script->tick(); // Process exit retires the original stream.
    script->audio.live=true;

    // Block 17 crosses the ring wrap. Only the unchanged output may play
    // its right-channel impulse. Left-channel watermarks must stay continuous.
    static_assert(cut*period<Timeline::capacity && (cut+1)*period>Timeline::capacity);
    const auto sample=[](unsigned n) {
        return Frame{float(1+n%251)/512,n==cut*period+303 ? -0.375f : 0.f};
    };
    unsigned leaked=0, compared=0;
    for (unsigned b=0; b<blocks; ++b) {
        Block input;
        for (unsigned k=0; k<period; ++k) input[k]=sample(b*period+k);
        script->audio.capture(0,input);
        if (change==Change::reopen && b==cut-1) session.apply(closed);
        if (b==cut && swapping) {
            check(session.replace(1,true,0,patch.outputs[0]),"swap rejected");
            const auto end=std::chrono::steady_clock::now()+2s;
            while (!Simulation::pending(session) && std::chrono::steady_clock::now()<end)
                std::this_thread::sleep_for(1ms);
            check(Simulation::pending(session),"candidate timeout");
        }
        if (b==cut && coalescing) session.apply(closed);
        if (b==cut && (coalescing || change==Change::reopen)) session.apply(mix);
        script->tick();
        if (b==cut && swapping) {
            const auto status=session.poll();
            check(status.swapTicket==1 && status.swapFault==Fault::none,"missed exchange");
        }
        if (change==Change::none) reference[b]=script->outputs[1];
        for (unsigned k=0; k<period; ++k) {
            const auto n=b*period+k;
            for (unsigned j=0; j<2; ++j) {
                const Frame actual=script->outputs[j][k];
                const auto lag=Timeline::target+mix.alignment[j].frames;
                if (j && change!=Change::none) {
                    const auto original=reference[b][k];
                    check(actual.l==original.l && actual.r==original.r,"independent output changed");
                    ++compared;
                }
                if (!j && change==Change::reopen && b==cut-1) {
                    check(!actual.l && !actual.r,"send stayed open");
                    continue;
                }
                if (!j && change!=Change::none && b>=cut) {
                    if (n<(cut+1)*period+lag) {
                        if (actual.l || actual.r) ++leaked;
                        continue;
                    }
                    if (n<(cut+2)*period+lag) {
                        check(!actual.r && actual.l>0,"missing fresh frames or stale pulse in ramp");
                        continue;
                    }
                }
                if (n<lag+period) continue;
                const auto expected=sample(n-lag);
                check(actual.l==expected.l && actual.r==expected.r,"wrong watermark or pulse");
            }
        }
    }
    check(script->drains==blocks,"extra or missing queue drain");
    std::cout<<label<<": "<<leaked<<" old frames, "<<script->drains<<" drains";
    if (compared) std::cout<<", "<<compared<<" exact independent frames";
    std::cout<<'\n';
    return leaked;
}
} // namespace

int main() try {
    Reference reference;
    unsigned leaked=exercise(Change::none,"steady",reference);
    leaked+=exercise(Change::swap,"swap",reference);
    leaked+=exercise(Change::reopen,"reopen",reference);
    leaked+=exercise(Change::coalesced,"close/reopen in one block",reference);
    leaked+=exercise(Change::both,"swap + close/reopen with delay",reference);
    check(!leaked,"queued application audio crossed a control boundary");
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
