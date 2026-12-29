// SPDX-License-Identifier: AGPL-3.0-only
// Windows, synthetic StudioBridge only. No WASAPI, WebView, capture, or recording.
#include "studio_bridge.hpp"
#include <windows.h>
#include <psapi.h>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace fw;
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr unsigned phases = 3;
constexpr const char* names[] = {"visible", "hidden", "restored"};
struct Options {
    unsigned seconds = 1;
    bool exchange = true;
    bool batch = false;
} options;

bool parse(int argc, char** argv) {
    if (argc < 3 || std::string_view(argv[1]) != "--phase-seconds") return false;
    const std::string_view value = argv[2];
    const auto end = value.data() + value.size();
    const auto [at, error] = std::from_chars(value.data(), end, options.seconds);
    if (error != std::errc{} || at != end || !options.seconds || options.seconds > 7 * 86400 / phases) return false;
    for (int i = 3; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--no-exchange") options.exchange = false;
        else if (std::string_view(argv[i]) == "--batch") options.batch = true;
        else return false;
    }
    return !options.batch || options.seconds <= 5;
}

// Pump-owned until stop joins the worker. Quarter-microsecond bins saturate
// at the 10 ms deadline. Keep the actual maximum and miss count separately.
struct Timing {
    std::array<unsigned, 40001> bins{};
    unsigned blocks = 0, late = 0;
    std::uint64_t worst = 0, total = 0;
    void add(Clock::duration work) {
        const auto ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(work).count());
        ++blocks;
        total += ns;
        worst = std::max(worst, ns);
        if (ns >= 10000000) ++late;
        ++bins[std::min<std::uint64_t>(bins.size() - 1, ns / 250)];
    }
    double quantile(unsigned percent) const {
        const auto target = (std::uint64_t(blocks) * percent + 99) / 100;
        std::uint64_t seen = 0;
        for (unsigned i = 0; i < bins.size(); ++i) if ((seen += bins[i]) >= target) return i * 0.25;
        return 0;
    }
};
std::array<Timing, phases> timings;
std::atomic<unsigned> phase{phases};
unsigned badSamples = 0;

struct Synthetic final : Backend, Backend::Exchange {
    std::array<Frame, period> block;
    HANDLE tick = nullptr;
    unsigned sequence = 0, measuring = phases;
    Clock::time_point began{};
    Backend::Exchange* exchangeService() noexcept override { return options.exchange ? this : nullptr; }
    PortPtr prepare(const Device&) override { throw Fault::device; }
    PortPtr exchange(Side, unsigned, PortPtr) noexcept override { std::terminate(); }
    void leavePump() noexcept override {}
    void enter() override {
        tick = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!tick) throw Fault::init;
    }
    unsigned open(Side side, unsigned, const Device&) override { return side == Side::output ? period : 0; }
    void start(Side, unsigned) override {}
    void ready() override {}
    void wait(unsigned) override {
        // Measure a complete service pass, excluding the synthetic wait.
        if (measuring < phases) timings[measuring].add(Clock::now() - began);
        if (!options.batch || sequence % 16 == 0) {
            LARGE_INTEGER due{};
            due.QuadPart = -100000; // Relative 10 ms, local to this process.
            if (!SetWaitableTimer(tick, &due, 0, nullptr, nullptr, FALSE) ||
                WaitForSingleObject(tick, 1000) != WAIT_OBJECT_0) throw Fault::stalled;
        }
        ++sequence;
        measuring = phase.load(std::memory_order_relaxed);
        began = Clock::now();
    }
    void read(unsigned i, Feed& feed) override {
        block.fill(i ? Frame{.125f, -.125f} : Frame{-.1f, .1f});
        feed.capture(i, block);
    }
    void write(unsigned i, Feed& feed) override {
        feed.render(i, block);
        const float expected = i ? .125f : -.1f;
        if (sequence > 4 && (block.back().l != expected || block.back().r != -expected)) ++badSamples;
    }
    void cancel() noexcept override {}
    void close() noexcept override {
        if (tick) CloseHandle(tick);
        tick = nullptr;
    }
};

struct Usage {
    Clock::time_point time;
    ULONG64 cycles;
    std::uint64_t cpu;
    SIZE_T bytes, resident;
    DWORD handles;
};
Usage sample() {
    Usage value{};
    PROCESS_MEMORY_COUNTERS_EX mem{};
    FILETIME created{}, exited{}, kernel{}, user{};
    const auto process = GetCurrentProcess();
    if (!GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem)) ||
        !GetProcessHandleCount(process, &value.handles) ||
        !GetProcessTimes(process, &created, &exited, &kernel, &user) ||
        !QueryProcessCycleTime(process, &value.cycles)) throw std::runtime_error("Process counters unavailable");
    value.time = Clock::now();
    const auto ticks = [](FILETIME t) { return (std::uint64_t(t.dwHighDateTime) << 32) + t.dwLowDateTime; };
    value.cpu = ticks(kernel) + ticks(user);
    value.bytes = mem.PrivateUsage;
    value.resident = mem.WorkingSetSize;
    return value;
}

int run() {
    unsigned packets = 0;
    bool catalog = false, error = false;
    StudioBridge host([&](std::wstring_view reply) {
        if (reply.find(L"levels") != reply.npos) ++packets;
        if (reply.find(L"catalog") != reply.npos) catalog = true;
        if (reply.find(L"rejected") != reply.npos) error = true;
    }, {[]() -> std::unique_ptr<Backend> { return std::make_unique<Synthetic>(); },
        []() -> Catalog { return {{Kind::input, L"x", L"x", L"x"}, {Kind::input, L"y", L"y", L"y"},
            {Kind::output, L"a", L"a", L"a"}, {Kind::output, L"b", L"b", L"b"}}; }});
    if (host.timer(false) || host.timer(true)) return 2;
    host.request(LR"({"action":"devices"})");
    for (int i = 0; i < 200 && !catalog; ++i) { Sleep(5); host.poll(); }
    if (!catalog) return 3;
    const auto idle = sample();
    host.request(LR"({"action":"start","run":1,"probe":false,"inputs":["x","y"],"outputs":["a","b"],"plan":{"sends":[[1,1],[0,0],[0,0],[1,1]],"processing":[[false,false,false],[false,false,false]]}})");
    for (int i = 0; i < 400 && packets < 5; ++i) { Sleep(5); host.poll(); }
    if (!host.running() || packets < 5) return 4;
    struct Window { Usage before, after; unsigned timer, reports; };
    std::array<Window, phases> windows{};
    for (unsigned p = 0; p < phases; ++p) {
        auto& w = windows[p];
        const auto initial = packets;
        const bool hidden = p == 1;
        w.timer = host.timer(hidden);
        if (!w.timer) return 5;
        w.before = sample();
        phase.store(p, std::memory_order_relaxed);
        const auto until = w.before.time + std::chrono::seconds(options.seconds);
        auto next = w.before.time + 60s;
        do {
            Sleep(w.timer);
            host.poll(hidden);
            if (!host.running() || error) return 6;
            if (Clock::now() >= next && next < until) {
                const auto s = sample();
                std::cerr << names[p] << " elapsed_s=" << std::chrono::duration_cast<std::chrono::seconds>(s.time - w.before.time).count()
                          << " private_bytes=" << s.bytes << " working_set=" << s.resident
                          << " handles=" << s.handles << " cpu_ms=" << (s.cpu - w.before.cpu) / 10000. << '\n';
                next += 60s;
            }
        } while (Clock::now() < until);
        w.after = sample();
        w.reports = packets - initial;
    }
    phase.store(phases, std::memory_order_relaxed);
    host.stop();
    for (int i = 0; i < 400 && host.active(); ++i) { Sleep(5); host.poll(); }
    if (host.active() || host.failed() || host.timer(true) || host.timer(false) || error) return 7;
    const auto stopped = sample();
    std::cout << "phase,exchange,batch,timer_ms,elapsed_ms,blocks,meters,cycles_per_block,cpu_ms,"
                 "mean_us,p50_us,p99_us,max_us,late,private_bytes,working_set,handles,idle_handles,stopped_handles,bad_samples\n"
              << std::fixed << std::setprecision(3);
    for (unsigned p = 0; p < phases; ++p) {
        const auto& t = timings[p];
        const auto& w = windows[p];
        const auto& s = w.after;
        if (!t.blocks || ((w.reports == 0) != (p == 1))) return 8;
        std::cout << names[p] << ',' << options.exchange << ',' << options.batch << ',' << w.timer << ','
                  << std::chrono::duration<double, std::milli>(s.time - w.before.time).count() << ','
                  << t.blocks << ',' << w.reports << ',' << (s.cycles - w.before.cycles) / t.blocks << ','
                  << (s.cpu - w.before.cpu) / 10000. << ',' << t.total / (1000. * t.blocks) << ','
                  << t.quantile(50) << ',' << t.quantile(99) << ',' << t.worst / 1000. << ',' << t.late << ','
                  << s.bytes << ',' << s.resident << ',' << s.handles << ',' << idle.handles << ','
                  << stopped.handles << ',' << badSamples << '\n';
    }
    return badSamples ? 9 : 0;
}
} // namespace
int main(int argc, char** argv) {
    if (!parse(argc, argv)) {
        std::cerr << "Usage: fw_session_bench --phase-seconds N [--no-exchange] [--batch]\n";
        return 1;
    }
    try { return run(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 10; }
}
