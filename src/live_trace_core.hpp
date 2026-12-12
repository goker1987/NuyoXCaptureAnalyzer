// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <array>
#include <atomic>
#include <cmath>
#include <algorithm>
namespace nuyox {
enum class LiveLane : unsigned { selected, tick, output, stream, profiler, recording, count };
constexpr unsigned laneCount=unsigned(LiveLane::count);
struct LiveEvent { uint64_t now=0, media=0, engine=0, generation=0; double a=0,b=0,c=0,d=0; };
struct LivePoint { uint64_t now=0,generation=0; double aux=-1,aux2=-1; double arrival=0, media=0; bool arrivalValid=false,mediaValid=false; double phase=0,error=0; bool phaseValid=false,errorValid=false; };
struct LiveDelta {
    LiveEvent last{},anchor{};
    LivePoint push(LiveEvent e) {
        LivePoint p{};p.now=e.now;p.generation=e.generation;
        if(e.generation!=last.generation){last={};anchor={};}
        if(!anchor.now&&e.media&&e.engine)anchor=e;
        if(last.now&&e.now>last.now){p.arrival=double(e.now-last.now)/1e6;p.arrivalValid=true;}
        if(last.now&&e.media&&last.media&&e.media>=last.media){p.media=double(e.media-last.media)/1e6;p.mediaValid=true;}
        if(e.media&&e.engine&&anchor.now&&e.media>=anchor.media&&e.engine>=anchor.engine){
            p.phase=(double(e.media-anchor.media)-double(e.engine-anchor.engine))/1e6;p.phaseValid=true;}
        if(p.mediaValid&&last.engine&&e.engine>last.engine){p.error=p.media-double(e.engine-last.engine)/1e6;p.errorValid=true;}
        if(last.media&&e.media<last.media){anchor=e;p.phaseValid=false;}
        last=e;return p;
    }
};
// Single producer, single consumer; no allocations or waiting in callbacks.
template<size_t N> class LiveQueue {
    std::array<LiveEvent,N> data{};
    std::atomic<uint64_t> head{0},tail{0},lost{0};
public:
    bool push(LiveEvent e){
        auto h=head.load(std::memory_order_relaxed);
        if(h-tail.load(std::memory_order_acquire)>=N){++lost;return false;}
        data[h%N]=e;head.store(h+1,std::memory_order_release);return true;
    }
    bool pop(LiveEvent &e){
        auto t=tail.load(std::memory_order_relaxed);
        if(t==head.load(std::memory_order_acquire))return false;
        e=data[t%N];tail.store(t+1,std::memory_order_release);return true;
    }
    uint64_t dropped()const{return lost.load();}
    void reset(){head=0;tail=0;lost=0;} // Only after callbacks and consumer stopped.
};
}
