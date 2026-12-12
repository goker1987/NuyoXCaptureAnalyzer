// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cmath>
#include <algorithm>

namespace nuyox {
struct Timing {
    uint64_t count=0, valid=0, discontinuities=0, first=0, previous=0;
    double mean=0, m2=0, maximum=0;
    void push(uint64_t ns) {
        if (!count++) { first=previous=ns; return; }
        if(ns<=previous) { ++discontinuities; previous=ns; return; }
        double ms=double(ns-previous)/1e6;
        previous=ns;
        ++valid;
        double d=ms-mean; mean+=d/double(valid); m2+=d*(ms-mean);
        maximum=std::max(maximum,ms);
    }
    double fps() const { return mean>0?1000/mean:0; }
    double jitter() const { return valid>1?std::sqrt(std::max(0.0,m2/double(valid-1))):0; }
};
struct Cadence {
    uint64_t previous=0, expected=2, steps=0, duplicates=0, shortSteps=0, longSteps=0, resets=0;
    bool started=false;
    explicit Cadence(uint64_t expectedStep=2):expected(expectedStep){}
    void push(uint64_t frameId) {
        if(!started) { started=true; previous=frameId; return; }
        if(frameId<previous) { ++resets; previous=frameId; return; }
        uint64_t d=frameId-previous; previous=frameId; ++steps;
        if(!d) ++duplicates;
        else if(d<expected) ++shortSteps;
        else if(d>expected) ++longSteps;
    }
    uint64_t anomalies() const { return duplicates+shortSteps+longSteps; }
};
}
