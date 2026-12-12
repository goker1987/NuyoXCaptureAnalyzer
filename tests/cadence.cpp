// SPDX-License-Identifier: GPL-2.0-or-later
#include "measurement.hpp"
#include "marker.hpp"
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
    std::cout << "Cadence core tests passed\n";
}
