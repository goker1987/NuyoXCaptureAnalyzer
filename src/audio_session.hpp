// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstddef>
namespace nuyox {
enum class AudioFinish { none, duration, signalEnded, noSignal };
struct AudioSession {
    static constexpr uint64_t second=1000000000ULL;
    static constexpr uint64_t duration=120*second;
    uint64_t began=0,lastPairAt=0;
    size_t pairs=0;
    void start(uint64_t now){began=lastPairAt=now;pairs=0;}
    AudioFinish tick(uint64_t now,size_t observed){
        if(observed>pairs){pairs=observed;lastPairAt=now;}
        if(now<began)return AudioFinish::none;
        if(now-began>=duration)return AudioFinish::duration;
        if(!pairs&&now-began>=20*second)return AudioFinish::noSignal;
        if(pairs&&now>=lastPairAt&&now-lastPairAt>=8*second)return AudioFinish::signalEnded;
        return AudioFinish::none;
    }
};
}
