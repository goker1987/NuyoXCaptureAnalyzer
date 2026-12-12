// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <array>
#include <atomic>
#include <cmath>
#include <algorithm>
namespace nuyox {
enum class LiveLane : unsigned { selected, tick, output, count };
constexpr unsigned laneCount=unsigned(LiveLane::count);
struct LiveEvent { uint64_t now=0, media=0; };
struct LivePoint { uint64_t now=0; double arrival=0, media=0; bool arrivalValid=false,mediaValid=false; };
struct LiveDelta {
    LiveEvent last{};
    LivePoint push(LiveEvent e) {
        LivePoint p{};p.now=e.now;
        if(last.now&&e.now>last.now){p.arrival=double(e.now-last.now)/1e6;p.arrivalValid=true;}
        if(last.now&&e.media&&last.media&&e.media>last.media){p.media=double(e.media-last.media)/1e6;p.mediaValid=true;}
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
