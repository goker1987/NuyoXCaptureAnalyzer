// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "audio_sync.hpp"
namespace nuyox {
inline int delayFrames(double ms,double frameMs) {
    return frameMs>0?std::clamp(int(std::lround(ms/frameMs)),0,int(std::floor(250.0/frameMs))):0;
}
inline bool responseMatches(double baseline,double probe,int frames,double frameMs) {
    return frameMs>0 && std::abs((baseline-probe)-frames*frameMs)<=frameMs+8;
}
inline bool residualAcceptable(double residual,double frameMs) {
    return frameMs>0 && std::abs(residual)<=frameMs/2+8;
}
inline bool stageUsable(const SyncResult &r,double frameMs) {
    return r.pairs>=6 && r.p90-r.p10<=2*frameMs+10;
}
}
