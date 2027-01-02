// SPDX-License-Identifier: AGPL-3.0-only
// Exercise the actual application return queue and session, without WASAPI.
#include "audio/return_audio.hpp"
#include "audio/session.hpp"
#include <array>
#include <chrono>
#include <iostream>
#include <semaphore>
#include <stdexcept>
#include <thread>
#include <vector>

namespace fw {
struct Simulation {
    static bool pending(Session& session) {
        std::lock_guard lock(session.mutex);
        return session.controlPending.load();
    }
    static bool reserved(const Session& session) { return session.branchStorage.get(0,0)!=nullptr; }
};
} // namespace fw

namespace {
using namespace fw;
using namespace std::chrono_literals;
using Block = std::array<Frame,period>;
constexpr unsigned cut=17, resumeVoice=cut+26, blocks=resumeVoice+9;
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
unsigned exercise(Change change, const char* label, Reference& reference, unsigned processing) {
    const bool swapping=change==Change::swap || change==Change::both;
    const bool coalescing=change==Change::coalesced || change==Change::both;
    Session session(create);
    Patch patch;
    patch.inputs[0].kind=Kind::app;
    patch.outputs[0].kind=patch.outputs[1].kind=Kind::output;
    Matrix mix;
    mix.inputs=1;
    mix.outputs=2;
    mix.processing[0].highPass=processing!=0;
    mix.processing[0].compressor=mix.processing[0].gate=processing>=2;
    const bool space=processing==3;
    if (space) {
        fx::Draft echo, room;
        check(echo.append(L"dualEcho",0,0,std::array{120.,210.,30.,15.,20.}) &&
              room.append(L"shortIR",0,0,std::array{18.}),"effect plan");
        for (unsigned j=0;j<2;++j)
            check(mix.effects.attach(0,j,echo) && mix.effects.attach(fx::bus,j,room),"insert limits");
    }
    mix.sends[0][0]=mix.sends[0][1]={1,1};
    if (change==Change::both) mix.alignment[0].frames=727;
    mix.alignment[1].frames=553;
    auto closed=mix;
    closed.sends[0][0]={};
    session.start(patch,mix,false);
    script->awaitBlock();
    check(Simulation::reserved(session)==(processing!=0),"unexpected storage");
    script->tick(); // Process exit retires the original stream.
    script->audio.live=true;

    // Block 17 crosses the ring wrap. Only the unchanged output may play
    // its right-channel impulse. Left-channel watermarks must stay continuous.
    static_assert(cut*period<Timeline::capacity && (cut+1)*period>Timeline::capacity);
    const auto sample=[processing,space](unsigned n) {
        // Wait past the far tap before resuming. Any signal from the
        // reopened output during this interval is a leaked tail.
        if (space && n>=(cut+1)*period && n<resumeVoice*period) return Frame{};
        const auto pulse=cut*period+(processing ? period-1 : 303);
        return Frame{float(1+n%251)/512,n==pulse ? -0.375f : 0.f};
    };
    unsigned leaked=0, compared=0, disturbed=0, fresh=0, pulse=0;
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
                    if (actual.l!=original.l || actual.r!=original.r) ++disturbed;
                    ++compared;
                }
                if (j && std::abs(actual.r)>0.01f) ++pulse;
                if (!j && change==Change::reopen && b==cut-1) {
                    check(!actual.l && !actual.r,"send stayed open");
                    continue;
                }
                if (!j && change!=Change::none && b>=cut) {
                    if (n<(space ? resumeVoice : cut+1)*period+lag) {
                        if (actual.l || actual.r) ++leaked;
                        continue;
                    }
                    if (processing) {
                        if ((!space || n<resumeVoice*period+lag+1423) && actual.r!=0) ++leaked;
                        if (std::abs(actual.l)>0.01f) ++fresh;
                        continue;
                    }
                    if (n<(cut+2)*period+lag) {
                        check(!actual.r && actual.l>0,"missing fresh frames or stale pulse in ramp");
                        continue;
                    }
                }
                if (processing || n<lag+period) continue;
                const auto expected=sample(n-lag);
                check(actual.l==expected.l && actual.r==expected.r,"wrong watermark or pulse");
            }
        }
    }
    const auto drains=script->drains;
    check(drains==blocks,"extra or missing queue drain");
    session.stop();
    for (unsigned n=0;n<2000 && session.poll().phase!=Phase::stopped;++n)
        std::this_thread::sleep_for(1ms);
    check(!Simulation::reserved(session) && session.poll().phase==Phase::stopped,"storage retained at stop");
    check(pulse && (!processing || change==Change::none || fresh>period),"pulse or fresh frames missing");
    std::cout<<label<<" processing "<<processing<<": "<<leaked<<" old frames, "<<drains<<" drains";
    if (compared) std::cout<<", "<<disturbed<<" changed out of "<<compared<<" independent frames";
    std::cout<<'\n';
    return leaked+disturbed;
}

// Compare each output of a shared source against a dedicated one-output
// mixer undergoing only that output's cuts, including the last free slot.
void splitClocks() {
    constexpr unsigned rounds=56;
    std::vector<std::array<Block,maxOutputs>> actual(rounds);
    for (unsigned pass=0;pass<=maxOutputs;++pass) {
        InputBranches pool;
        auto mixer=std::make_unique<Mixer>(&pool);
        Matrix mix;
        mix.inputs=1;
        mix.outputs=pass ? 1 : maxOutputs;
        for (unsigned j=0;j<mix.outputs;++j) mix.sends[0][j]={1,1};
        pool.prepare(mix);
        check(!pool.get(0,0),"reserved when bypassed");
        mix.processing[0].highPass=true;
        if (!pass) {
            auto sparse=mix;
            for (unsigned j=1;j<maxOutputs;++j) sparse.sends[0][j]={};
            pool.prepare(sparse);
            check(!pool.get(0,0),"reserved for one send");
            sparse.sends[0][7]={1,1};
            pool.prepare(sparse);
            check(pool.get(0,0) && !pool.get(0,1),"reserved for inactive destinations");
        }
        pool.prepare(mix);
        mixer->apply(mix);
        const auto listener=[pass](unsigned j) { return pass ? pass-1 : j; };
        for (unsigned b=0;b<rounds;++b) {
            if (b>=5 && b<21) {
                const auto target=b<13 ? b-5 : 20-b;
                for (unsigned j=0;j<mix.outputs;++j)
                    if (listener(j)==target) mixer->replacePort(j,true);
            }
            if (b==21 || b==48) {
                auto closed=mix, pending=mix;
                for (unsigned j=0;j<mix.outputs;++j)
                    if (listener(j)<6) closed.sends[0][j]={};
                pending.replace(closed);
                pending.replace(mix);
                mixer->apply(pending);
            }
            if (b==22 || b==44) {
                mix.processing[0].highPass=b==44;
                mixer->apply(mix);
            }
            if (b==49 || b==51) {
                for (unsigned j=0;j<mix.outputs;++j) if (listener(j)<6) {
                    if (b==49) mixer->disconnectOutput(j);
                    else mixer->replacePort(j,true);
                }
                mixer->apply(mix);
            }
            if (b==50) mixer->replacePort(0,false);
            Block input;
            for (unsigned k=0;k<period;++k) {
                const auto n=b*period+k;
                input[k]={float(n%167+1)/512,-float(n%229+1)/512};
            }
            mixer->capture(0,input);
            for (unsigned j=0;j<mix.outputs;++j) {
                Block output;
                mixer->render(j,output);
                if (listener(j)<6 && (b==49 || b==50))
                    for (auto frame:output) check(!frame.l && !frame.r,"disconnected output audible");
                auto& shared=actual[b][listener(j)];
                if (!pass) shared=output;
                else for (unsigned k=0;k<period;++k)
                    check(output[k].l==shared[k].l && output[k].r==shared[k].r,"per-output history changed");
            }
            if (!pass) {
                unsigned used=0;
                for (unsigned n=0;n<maxOutputs-1;++n) if (pool.get(0,n)->destinations) ++used;
                if (b==11) check(used==maxOutputs-1,"did not exercise all branches");
                if (b==21) check(used<=2,"one boundary allocated multiple histories");
                if (b==43) check(!used,"identical filters did not rejoin");
                if (b==48) check(used==1,"simultaneous reopens not shared");
                if (b==49 || b==50) check(!used,"detached output still running a filter");
            }
        }
    }
    std::cout<<rounds*period*maxOutputs<<" isolated frames, "<<sizeof(InputBranch)<<" bytes per spare history\n";
}
} // namespace

int main() try {
    Reference reference;
    unsigned errors=0;
    for (unsigned effect=0;effect<4;++effect) {
        errors+=exercise(Change::none,"steady",reference,effect);
        errors+=exercise(Change::swap,"swap",reference,effect);
        errors+=exercise(Change::reopen,"reopen",reference,effect);
        errors+=exercise(Change::coalesced,"close/reopen in one block",reference,effect);
        errors+=exercise(Change::both,"swap + close/reopen with delay",reference,effect);
    }
    check(!errors,"old audio crossed a boundary or an independent output changed");
    splitClocks();
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
