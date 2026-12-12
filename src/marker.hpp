// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <algorithm>
namespace nuyox {
constexpr uint16_t preamble=0xA69C;
inline uint16_t crc(uint32_t id) {
    uint16_t c=0xffff;
    for(int i=3;i>=0;--i) {
        c ^= uint16_t((id>>(i*8))&255)<<8;
        for(int j=0;j<8;++j) c=uint16_t((c<<1)^((c&0x8000)?0x1021:0));
    }
    return c;
}
inline uint64_t encode(uint32_t id) { return (uint64_t(preamble)<<48)|(uint64_t(id)<<16)|crc(id); }
template<class Read> std::optional<uint32_t> decode(Read read) {
    std::array<int,64> samples{};
    int low=255,high=0;
    for(unsigned i=0;i<64;++i) {
        samples[i]=read(i%8,i/8);
        if(i<16) {
            if((preamble>>(15-i))&1) high=std::max(high,samples[i]);
            else low=std::min(low,samples[i]);
        }
    }
    if(high-low<80) return {};
    uint64_t word=0;
    for(auto v:samples) word=(word<<1)|uint64_t(v>(low+high)/2);
    if((word>>48)!=preamble) return {};
    auto id=uint32_t(word>>16);
    if(uint16_t(word)!=crc(id)) return {};
    return id;
}
struct MarkerStats {
    uint64_t decoded=0, invalid=0, repeated=0, gaps=0;
    std::array<uint64_t,10> steps{}; // 0..8, 9 = >=9
    bool have=false;
    uint32_t last=0;
    void push(std::optional<uint32_t> id) {
        if(!id) { ++invalid; have=false; return; }
        ++decoded;
        if(have) {
            uint32_t delta=*id-last;
            if(delta>0x7fffffffU) ++gaps;
            else { ++steps[std::min<uint32_t>(delta,9)]; if(!delta) ++repeated; }
        }
        last=*id; have=true;
    }
};
}
