// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
namespace nuyox {
struct SyncResult {
    size_t pairs=0, missingVideo=0, missingAudio=0;
    double median=0, minimum=0, maximum=0, drift=0,p10=0,p90=0,mad=0;
    double mean=0, robustDelay=0;
    size_t trimmedEachSide=0;
    struct Event {double seconds,delta;};
    std::vector<Event> events;
    bool valid=false;
    bool hasEstimate() const { return pairs>0; }
    bool canTrial() const { return pairs>=3; }
};
inline SyncResult pairPulses(const std::vector<uint64_t>& video,const std::vector<uint64_t>& audio,double spread=40) {
    SyncResult r; std::vector<double> d,x;
    size_t j=0;
    for(auto v:video) {
        while(j<audio.size() && double(audio[j])-double(v)<-400e6) { ++r.missingVideo; ++j; }
        if(j==audio.size() || double(audio[j])-double(v)>400e6) { ++r.missingAudio; continue; }
        if(j+1<audio.size() && double(audio[j+1])-double(v)<=400e6) { ++r.missingAudio; continue; }
        d.push_back((double(audio[j++])-double(v))/1e6); x.push_back(double(v)/60e9);
    }
    r.missingVideo+=audio.size()-j; r.pairs=d.size();
    if(d.empty()) return r;
    for(size_t k=0;k<d.size();++k)r.events.push_back({(x[k]-x.front())*60,d[k]});
    double sx=0,sy=0,sxx=0,sxy=0;
    for(size_t i=0;i<d.size();++i) { double t=x[i]-x.front(); sx+=t;sy+=d[i];sxx+=t*t;sxy+=t*d[i]; }
    double n=double(d.size()),den=n*sxx-sx*sx; if(den>0) r.drift=(n*sxy-sx*sy)/den;
    std::sort(d.begin(),d.end()); r.minimum=d.front();r.maximum=d.back();
    r.median=d.size()%2?d[d.size()/2]:(d[d.size()/2-1]+d[d.size()/2])/2;
    r.mean=std::accumulate(d.begin(),d.end(),0.0)/double(d.size());
    // Short measurements use the median. Longer measurements average the central 80%.
    // All original samples remain in events and in the full-range quality checks.
    r.trimmedEachSide=d.size()/10;
    if(r.trimmedEachSide) {
        auto first=d.begin()+r.trimmedEachSide, last=d.end()-r.trimmedEachSide;
        r.robustDelay=std::accumulate(first,last,0.0)/double(last-first);
    } else r.robustDelay=r.median;
    auto percentile=[](const std::vector<double>& z,double q){
        double idx=q*(z.size()-1);auto lo=size_t(idx),hi=std::min(lo+1,z.size()-1);
        return z[lo]+(idx-lo)*(z[hi]-z[lo]);
    };
    r.p10=percentile(d,0.1);r.p90=percentile(d,0.9);
    std::vector<double> dev;for(auto n:d)dev.push_back(std::abs(n-r.median));
    std::sort(dev.begin(),dev.end());r.mad=percentile(dev,0.5);
    // Do not hide outliers or present an unstable offset as calibrated.
    r.valid=r.pairs>=20 && r.missingVideo<=2 && r.missingAudio<=2 && r.maximum-r.minimum<=spread && std::abs(r.drift)<=5;
    return r;
}
inline int64_t recommendedMs(int64_t currentNs,double residualMs) {
    return std::llround(double(currentNs)/1e6-residualMs);
}
struct ToneDetector {
    unsigned n=0; double i=0,q=0,energy=0; uint64_t start=0,last=0;
    bool high=false,armed=false;
    // 5ms quadrature window, 1kHz / 48kHz. Timestamp is the window start.
    bool sample(float value,uint64_t ts,uint64_t &event) {
        if(!n) start=ts;
        const double phase=6.283185307179586*double(n)/48.0;
        i+=value*std::cos(phase);q+=value*std::sin(phase);energy+=value*value;
        if(++n!=240) return false;
        const double power=i*i+q*q;
        bool tone=2*std::sqrt(power)/240>0.018 && energy>0 && 2*power/(240*energy)>0.65;
        if(!tone)armed=true;
        bool edge=armed&&tone&&!high&&(!last||(start>last&&start-last>500000000ULL));
        if(edge) event=last=start;
        high=tone; n=0;i=q=energy=0;
        return edge;
    }
};
}
