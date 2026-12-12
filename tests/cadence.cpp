// SPDX-License-Identifier: GPL-2.0-or-later
#include "measurement.hpp"
#include "marker.hpp"
#include "audio_sync.hpp"
#include "audio_session.hpp"
#include "render_sync_math.hpp"
#include "live_trace_core.hpp"
#include <iostream>
#define CHECK(x) do { if(!(x)) { std::cerr << "Failed: " #x << '\n'; return 1; } } while(0)
int main() {
    nuyox::Cadence ideal;
    for(auto id:{1,3,5,7,9,11}) ideal.push(id);
    CHECK(ideal.steps==5 && ideal.anomalies()==0);
    nuyox::Cadence uneven;
    for(auto id:{1,3,6,7,9,11}) uneven.push(id);
    CHECK(uneven.duplicates==0 && uneven.shortSteps==1 && uneven.longSteps==1);
    nuyox::Cadence repeated;
    for(auto id:{1,3,3,7}) repeated.push(id);
    CHECK(repeated.duplicates==1 && repeated.longSteps==1);
    repeated.push(0); CHECK(repeated.resets==1);
    nuyox::Timing t;
    t.push(1000000000); t.push(1016666667); t.push(1033333333);
    CHECK(t.count==3 && std::abs(t.fps()-60)<0.001);
    t.push(1033333333); CHECK(t.discontinuities==1);
    for(uint32_t id:{0U,1U,123456U,0xffffffffU}) {
        auto word=nuyox::encode(id);
        auto read=[&](unsigned x,unsigned y){return ((word>>(63-y*8-x))&1)?235:16;};
        CHECK(nuyox::decode(read)==id);
        CHECK(!nuyox::decode([&](unsigned x,unsigned y){return (x==7&&y==7)?251-read(x,y):read(x,y);}));
    }
    nuyox::MarkerStats m;
    for(uint32_t id:{1,3,6,7,9}) m.push(id);
    CHECK(m.steps[1]==1 && m.steps[2]==2 && m.steps[3]==1);
    m.push({}); m.push(100); CHECK(m.steps[9]==0);
    std::vector<uint64_t> v,a;
    for(uint64_t i=0;i<50;++i){v.push_back(1000000000ULL+i*2000000000ULL);a.push_back(v.back()+72000000ULL);}
    auto sr=nuyox::pairPulses(v,a);
    CHECK(sr.valid && sr.pairs==50 && std::abs(sr.median-72)<0.001);
    CHECK(nuyox::recommendedMs(0,sr.median)==-72);
    CHECK(nuyox::recommendedMs(-50000000,22)==-72);
    a.resize(3);CHECK(!nuyox::pairPulses(v,a).valid);
    CHECK(sr.events.size()==50 && sr.mad<0.001 && std::abs(sr.p90-72)<0.001);
    a.clear();for(auto ts:v)a.push_back(ts+72000000ULL);
    a.front()=v.front()-9000000ULL;
    auto unstable=nuyox::pairPulses(v,a);
    CHECK(!unstable.valid && unstable.pairs==50 && unstable.minimum<0);
    std::vector<uint64_t> v3{1000000000ULL,3000000000ULL,5000000000ULL},a3{1070000000ULL,3072000000ULL,5071000000ULL};
    auto three=nuyox::pairPulses(v3,a3);
    CHECK(three.hasEstimate() && three.canTrial() && !three.valid && nuyox::recommendedMs(0,three.median)==-71);
    CHECK(!nuyox::pairPulses(v3,{}).hasEstimate());
    CHECK(!nuyox::pairPulses(v3,{1070000000ULL}).canTrial());
    CHECK(std::abs(three.robustDelay-71)<0.001 && three.trimmedEachSide==0);
    std::vector<uint64_t> vx,ax;
    for(uint64_t i=0;i<20;++i){vx.push_back(1000000000ULL+i*2000000000ULL);ax.push_back(vx.back()+72000000ULL);}
    ax[0]=vx[0]+2000000ULL;ax[1]=vx[1]+3000000ULL;ax[18]=vx[18]+180000000ULL;ax[19]=vx[19]+200000000ULL;
    auto robust=nuyox::pairPulses(vx,ax);
    CHECK(robust.pairs==20 && robust.trimmedEachSide==2 && std::abs(robust.robustDelay-72)<0.001);
    CHECK(std::abs(robust.mean-72)>1 && !robust.valid && robust.events.size()==20);
    CHECK(nuyox::recommendedMs(0,robust.robustDelay)==-72);
    nuyox::ToneDetector td;unsigned pulses=0;
    for(unsigned i=0;i<9600;++i){uint64_t event=0;float value=i<2400?0.0f:float(0.2*std::sin(6.283185307179586*i/48)); if(td.sample(value,1000000000ULL+uint64_t(i)*1000000000ULL/48000,event))++pulses;}
    CHECK(pulses==1);
    nuyox::ToneDetector partial;unsigned falsePulses=0;
    for(unsigned i=0;i<4800;++i){uint64_t event=0;if(partial.sample(float(0.2*std::sin(6.283185307179586*i/48)),1000000000ULL+uint64_t(i)*1000000000ULL/48000,event))++falsePulses;}
    CHECK(falsePulses==0);
    using nuyox::AudioFinish;
    nuyox::AudioSession session;
    auto sec=nuyox::AudioSession::second;
    session.start(100*sec);
    CHECK(session.tick(102*sec,1)==AudioFinish::none);
    CHECK(session.tick(109*sec,1)==AudioFinish::none);
    CHECK(session.tick(110*sec,1)==AudioFinish::signalEnded);
    session.start(200*sec);
    CHECK(session.tick(219*sec,0)==AudioFinish::none);
    CHECK(session.tick(220*sec,0)==AudioFinish::noSignal);
    session.start(300*sec);
    for(uint64_t i=2;i<120;i+=2) CHECK(session.tick((300+i)*sec,size_t(i/2))==AudioFinish::none);
    CHECK(session.tick(420*sec,60)==AudioFinish::duration);
    session.start(500*sec);
    CHECK(session.pairs==0 && session.tick(502*sec,1)==AudioFinish::none);
    CHECK(nuyox::delayFrames(72,1000.0/60)==4);
    CHECK(nuyox::delayFrames(72,1000.0/120)==9);
    CHECK(nuyox::delayFrames(-30,1000.0/60)==0);
    CHECK(nuyox::responseMatches(72,-28,6,1000.0/60));
    CHECK(!nuyox::responseMatches(72,65,6,1000.0/60));
    CHECK(nuyox::residualAcceptable(5.3,1000.0/60));
    CHECK(!nuyox::residualAcceptable(35,1000.0/60));
    nuyox::LiveQueue<2> q;
    CHECK(q.push({1000000000,1000000000}));
    CHECK(q.push({1016666667,1016666667}));
    CHECK(!q.push({1033333333,1033333333})&&q.dropped()==1);
    nuyox::LiveEvent e; nuyox::LiveDelta delta;
    CHECK(q.pop(e)&&!delta.push(e).arrivalValid);
    CHECK(q.pop(e));auto lp=delta.push(e);
    CHECK(lp.arrivalValid&&lp.mediaValid&&std::abs(lp.arrival-16.666667)<0.001);
    CHECK(!q.pop(e));q.reset();CHECK(q.dropped()==0&&q.push({1,1}));
    auto backwards=delta.push({1016666666,1});CHECK(!backwards.arrivalValid&&!backwards.mediaValid);
    nuyox::LiveDelta phase;
    CHECK(phase.push({1000000000,2000000000,3000000000,1}).phaseValid);
    auto early=phase.push({1016666667,2008333333,3016666667,1});
    CHECK(early.errorValid&&std::abs(early.error+8.333334)<0.001);
    auto recovered=phase.push({1033333334,2033333333,3033333334,1});
    CHECK(std::abs(recovered.error-8.333333)<0.001&&std::abs(recovered.phase)<0.001);
    auto changed=phase.push({1050000000,3000000000,3050000000,2});
    CHECK(!changed.errorValid&&changed.phaseValid&&changed.phase==0);
    std::cout << "Engine timing core tests passed\n";
}
