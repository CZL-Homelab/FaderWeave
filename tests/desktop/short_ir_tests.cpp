// SPDX-License-Identifier: AGPL-3.0-only
#include "audio/audition.hpp"
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using namespace fw;
using namespace fw::audition;
using Block=std::array<Frame,period>;
using Samples=std::vector<Frame>;
constexpr unsigned out=1;
void check(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}

bool silent(std::span<const Frame> s) {
    return std::all_of(s.begin(),s.end(),[](Frame x){return x.l==0 && x.r==0;});
}

Samples process(Samples input) {
    ShortConvolution ir;
    check(ir.load(earlyReflections()),"load fixture");
    auto left=std::span(input);
    constexpr unsigned blocks[]{480,1,97,13,479};
    for (unsigned i=0; !left.empty(); ++i) {
        auto part=left.first(std::min<std::size_t>(left.size(),blocks[i%std::size(blocks)]));
        check(ir.process(part),"valid partial block");
        left=left.subspan(part.size());
    }
    return input;
}

void linearity() {
    const auto ir=earlyReflections();
    check(ir.frames==4096 && ir.taps.size()==64,"fixture bounds");
    for (bool right : {false,true}) {
        Samples input(3*ir.frames);
        input[0]=right ? Frame{0,1} : Frame{1,0};
        auto output=process(input);
        Samples expected(output.size());
        for (auto tap : ir.taps) expected[tap.delay]=right ? tap.fromRight : tap.fromLeft;
        for (unsigned n=0;n<output.size();++n)
            check(output[n].l==expected[n].l && output[n].r==expected[n].r,"matrix impulse mismatch");
        check(silent(std::span(output).first(right ? 1601 : 1423)) &&
              silent(std::span(output).subspan(ir.frames)),"zero-delay copy or infinite tail");
    }

    Samples x(15017),y(x.size()),mix(x.size());
    for (unsigned n=0;n<x.size();++n) {
        x[n]={float(int(n*197%997)-498)/512,float(int(n*59%431)-215)/256};
        y[n]={float(int(n*67%241)-120)/128,float(int(n*109%521)-260)/512};
        mix[n]={0.5f*x[n].l-0.25f*y[n].l,0.5f*x[n].r-0.25f*y[n].r};
    }
    const auto a=process(x), b=process(y), result=process(mix);
    fx::Plan inserts;
    fx::Draft room;
    check(room.append(L"shortIR",0,0,std::array{100.}) && inserts.attach(fx::bus,0,room),"live room");
    auto engine=std::make_unique<fx::Engine>();
    auto live=mix;
    for (auto rest=std::span(live); !rest.empty();) {
        const auto part=rest.first(std::min<std::size_t>(rest.size(),347));
        engine->process(inserts.rack(fx::bus,0),part);
        rest=rest.subspan(part.size());
    }
    for (std::size_t n=0;n<live.size();++n)
        check(std::abs(live[n].l-result[n].l)<1e-6 && std::abs(live[n].r-result[n].r)<1e-6,
              "live and private room responses differ");
    double error=0,linear=0;
    for (unsigned n=0;n<x.size();++n) {
        double l=0,r=0;
        for (const auto& tap : ir.taps) if (tap.delay<=n) {
            const auto s=mix[n-tap.delay];
            l+=double(s.l)*tap.fromLeft.l+double(s.r)*tap.fromRight.l;
            r+=double(s.l)*tap.fromLeft.r+double(s.r)*tap.fromRight.r;
        }
        const auto test=[&](double actual,double left,double right,double expected) {
            check(std::isfinite(actual),"nonfinite");
            error=std::max(error,std::abs(actual-expected));
            linear=std::max(linear,std::abs(actual-(0.5*left-0.25*right)));
        };
        test(result[n].l,a[n].l,b[n].l,l);
        test(result[n].r,a[n].r,b[n].r,r);
    }
    check(error<1e-6 && linear<1e-6,"reference or superposition");
    std::cout << "Max double-reference error " << error << ", linearity error " << linear << '\n';
}

void invalid() {
    ShortConvolution ir;
    auto good=earlyReflections();
    auto reject=[&](ResponseView bad) {
        Block b{};
        b[0]={1,1};
        check(ir.load(good) && ir.process(b) && silent(b),"failed to prime");
        check(!ir.load(bad) && !ir.ready(),"invalid IR accepted");
        b.fill({1,1});
        check(!ir.process(b) && silent(b),"invalid IR dry fallback");
        check(ir.load(good),"recovery");
        for (unsigned i=0;i<10;++i) check(ir.process(b) && silent(b),"old tail after reload");
    };
    for (auto bad : {ResponseView{44100,2,2,4096,good.taps},ResponseView{rate,1,2,4096,good.taps},
                     ResponseView{rate,2,3,4096,good.taps},ResponseView{rate,2,2,4097,good.taps},
                     ResponseView{rate,2,2,4095,good.taps},ResponseView{rate,2,2,4096,{}}}) reject(bad);
    std::array<Reflection,65> excess{};
    for (unsigned i=0;i<excess.size();++i) excess[i]={i+1,{0.01f,0},{0,0.01f}};
    reject({rate,2,2,4096,excess});
    const auto nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    for (auto first : {Reflection{0,{1,0},{}},Reflection{2,{1,0},{}},Reflection{3,{1,0},{}},
                       Reflection{1,{0,0},{}},Reflection{1,{nan,0},{}},Reflection{1,{0,0},{0,-inf}},
                       Reflection{1,{-0.5f,0},{0.4f,0}}}) {
        const std::array taps{first,Reflection{2,{0.2f,0},{0,0.2f}}};
        reject({rate,2,2,4,taps});
    }
    std::array<Frame,period+1> big{};
    big.fill({1,1});
    check(!ir.process(big) && silent(big) && !ir.ready(),"oversized block");
    check(ir.load(good) && !ir.process({}) && !ir.ready(),"empty block");
    for (auto invalidSample : {nan,-inf,200000.f}) {
        Block b{};
        b.back()={0,invalidSample};
        check(ir.load(good) && !ir.process(b) && !ir.ready() && silent(b),"invalid input latched on");
    }
    // Accept a short response without holding a pointer to its author.
    std::array<Reflection,1> taps{{{1,{0.5f,0},{0,0.25f}}}};
    check(ir.load({rate,2,2,2,taps}),"one-frame delay");
    taps[0]={};
    Block b{};
    b[0]={1,1};
    check(ir.process(b) && b[1].l==0.5f && b[1].r==0.25f && !b[0].l,"stale caller storage");
}

Matrix interview() {
    Matrix mix;
    mix.inputs=5;
    mix.outputs=4;
    for (unsigned i=0;i<5;++i) mix.sends[i][out]={0.5f,0.5f};
    return mix;
}

enum Path : unsigned { room=1, echo=2, early=4 };
Samples response(unsigned mode,bool pre=false,double target=0) {
    const auto a=interview();
    auto b=a;
    Submix branch;
    branch.levels[0].target=target;
    check(branch.apply(b),"fader");
    Ambience r,e,c;
    if (mode&room) check(r.prepare(a,b,2,Room{{0,-60,-60},0,50,false}),"room");
    if (mode&echo) check(e.prepareEcho(a,b,2,Echo{{0,-60,-60}}),"echo");
    if (mode&early) check(c.prepareEarly(a,b,2,EarlyRoom{{0,-60,-60},pre}),"IR");
    auto mix=std::make_unique<Mixer>();
    mix->apply(b);
    Samples result;
    result.reserve(rate);
    for (unsigned n=0;n<106;++n) {
        Block block{};
        if (n==4) block[0]={1,0};
        mix->capture(0,block);
        block.fill({});
        for (unsigned i=1;i<5;++i) mix->capture(i,block);
        if (mode) check(mix->renderPreview(out,block,nullptr,mode&room ? &r : nullptr,
                       mode&echo ? &e : nullptr,mode&early ? &c : nullptr),"render");
        else mix->render(out,block);
        if (n>=6) result.insert(result.end(),block.begin(),block.end());
    }
    const auto meters=mix->readMeters();
    check(!meters.resyncs && !meters.limited[out],"impulse limiter or drift");
    return result;
}

void compare() {
    const auto d=response(0),r=response(room),e=response(echo),c=response(early),all=response(room|echo|early);
    check(d[0].l==0.5f && all[0].l==d[0].l && !all[0].r && silent(std::span(d).subspan(1)),"duplicate dry");
    const auto pre=response(early,true,-12),post=response(early,false,-12);
    check(std::abs(c[1423].l-0.16)<1e-6 && std::abs(c[1867].r-0.09)<1e-6 &&
          std::abs(c[1423].l-pre[1423].l)<1e-6 &&
          std::abs(20*std::log10(pre[1423].l/post[1423].l)-12)<0.0001,"gain or timing");
    double error=0;
    for (unsigned i=0;i<rate;++i) {
        error=std::max({error,std::abs(double(all[i].l)-r[i].l-e[i].l-c[i].l+2*d[i].l),
                        std::abs(double(all[i].r)-r[i].r-e[i].r-c[i].r+2*d[i].r)});
    }
    check(error<1e-6,"wet returns cascaded or dry repeated");
    std::cout << "Parallel sum max error " << error << '\n';
    for (const auto* result : {&r,&c}) {
        unsigned firstL=rate,firstR=rate,last=0;
        double total=0, tail=0;
        for (unsigned i=1;i<rate;++i) {
            const auto [l,right]=(*result)[i];
            if (l && firstL==rate) firstL=i;
            if (right && firstR==rate) firstR=i;
            if (std::max(std::abs(l),std::abs(right))>=0.0001f) last=i;
            const double energy=double(l)*l+double(right)*right;
            total+=energy;
            if (i>=4096) tail+=energy;
        }
        check(firstL==1423 && firstR==1867 && (result==&r ? tail>0 : tail==0),"tail bound or stereo path");
        std::cout << (result==&r ? "Algorithm" : "IR") << " first L/R " << firstL << '/' << firstR
                  << " last >= -80 dBFS " << last << ", late energy fraction " << tail/total << '\n';
    }
}

void controller() {
    auto a=interview(),b=a;
    Ambience ir;
    check(ir.prepareEarly(a,b,2,EarlyRoom{}),"control");
    auto mixer=std::make_unique<Mixer>();
    mixer->apply(b);
    Block data{};
    for (unsigned n=0;n<8;++n) {
        data[0]={1,0};
        mixer->capture(0,data);
        data.fill({});
        for (unsigned i=1;i<5;++i) mixer->capture(i,data);
        check(mixer->renderPreview(out,data,nullptr,nullptr,nullptr,&ir),"control start");
        data.fill({});
    }
    check(ir.reading().peak>0,"controller never carried audio");
    auto refused=[&](unsigned bus){
        data.fill({1,1});
        check(!mixer->renderPreview(bus,data,nullptr,nullptr,nullptr,&ir) && silent(data) &&
              !ir.reading().mask,"failed controller retained proof");
    };
    refused(2);
    refused(out);
    // A response already in use cannot move to another mixer or return.
    for (bool wrongSlot : {false,true}) {
        Ambience bound;
        check(bound.prepareEarly(a,b,2,EarlyRoom{}) &&
              mixer->renderPreview(out,data,nullptr,nullptr,nullptr,&bound),"bind IR");
        auto other=std::make_unique<Mixer>();
        other->apply(b);
        data.fill({1,1});
        const bool rendered=wrongSlot ? mixer->renderPreview(out,data,nullptr,&bound)
                                      : other->renderPreview(out,data,nullptr,nullptr,nullptr,&bound);
        check(!rendered && !bound.reading().mask && silent(data) &&
              !mixer->renderPreview(out,data,nullptr,nullptr,nullptr,&bound),"controller migrated");
    }
    for (unsigned source : {1u,3u}) {
        auto guest=a;
        guest.sends[0][2]={1,1};
        Ambience monitor;
        check(monitor.prepareEarly(guest,guest,3,EarlyRoom{}),"guest IR");
        mixer->apply(guest);
        check(mixer->renderPreview(2,data,nullptr,nullptr,nullptr,&monitor),"guest start");
        guest.sends[source][2]={1,1};
        mixer->apply(guest);
        data.fill({1,1});
        check(!mixer->renderPreview(2,data,nullptr,nullptr,nullptr,&monitor) && silent(data) &&
              !monitor.reading().mask,"unsafe listener edit");
    }
    mixer->apply(b);
    Ambience fresh;
    check(fresh.prepareEarly(a,b,2,EarlyRoom{}),"fresh");
    fresh.invalidateResponse();
    data.fill({1,1});
    check(!mixer->renderPreview(out,data,nullptr,nullptr,nullptr,&fresh) && silent(data),"lost response");
    const std::atomic_bool running{false};
    Submix branch;
    branch.early=EarlyRoom{{-15,1,-60}};
    check(render(a,{},running,branch).problem==Problem::noEarlyPath,"invalid native send");
    branch.early=EarlyRoom{{-60,-60,-60}};
    check(render(a,{},running,branch).problem==Problem::noEarlyPath,"closed sends");
    branch.early=EarlyRoom{{0,-60,-60},true};
    fx::Draft gain;
    check(gain.append(L"gain",0,0,std::array{-6.}) && a.effects.attach(0,out,gain),"insert");
    check(render(a,{},running,branch).problem==Problem::noEarlyPath,"pre-insert accepted");
    branch.early->pre=false;
    check(render(a,{},running,branch).problem==Problem::none,"recovery");
}

// Separate processes let a local harness observe the whole test's high water.
void memory(bool enabled) {
    Submix branch;
    branch.duck=DuckMode::mid500;
    branch.room.emplace();
    branch.echo.emplace();
    branch.protect=true;
    if (enabled) branch.early.emplace();
    const std::atomic_bool running{false};
    auto result=render(interview(),{},running,branch);
    check(result.problem==Problem::none && result.select(2) && result.bus().size()==length,"memory comparison");
    std::cout << "B peak " << result.results()[2].peak << " dBTP\n";
}
} // namespace

int main(int argc,char** argv) {
    try {
        std::cout << std::fixed << std::setprecision(10);
        if (argc==2) {
            const std::string_view arg=argv[1];
            check(arg=="--memory-off" || arg=="--memory-on","unknown flag");
            memory(arg=="--memory-on");
            return 0;
        }
        linearity();
        invalid();
        compare();
        controller();
        std::cout << "Controller bytes " << sizeof(Ambience) << ", processor " << sizeof(ShortConvolution)
                  << ", fixed IR " << earlyReflections().taps.size_bytes() << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
