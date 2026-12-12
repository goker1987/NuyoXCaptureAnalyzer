// SPDX-License-Identifier: GPL-2.0-or-later
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <media-io/video-io.h>
#include <QWidget>
#include <QVBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QPointer>
#include <QString>
#include <atomic>
#include <mutex>
#include <array>
#include "measurement.hpp"
#include "marker.hpp"
#include <QCheckBox>
#include <unordered_map>
#include <deque>

OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_description(void) { return "NuyoX Capture Analyzer v0.1.0"; }
namespace {
struct Probe {
    nuyox::Timing media, arrival;
    uint64_t repeat=0, sampled=0;
    std::array<uint8_t, 144> last{};
    bool haveLast=false;
    nuyox::MarkerStats markers;
};
std::mutex mx;
Probe input, output;
std::atomic<bool> measuring{false};
std::atomic<unsigned> filters{0};
std::atomic<uint64_t> skipped{0};
std::atomic<bool> markerMode{false};
QCheckBox *markerCheck=nullptr;
struct Seen { uint64_t serial; bool ambiguous; };
std::unordered_map<uint32_t,Seen> seen;
std::deque<std::pair<uint32_t,uint64_t>> order;
nuyox::MarkerStats selected;
uint64_t unmatched=0, ambiguous=0, matched=0;
void remember(uint32_t id,uint64_t serial) {
    auto found=seen.find(id);
    bool repeated=found!=seen.end();
    seen[id]={serial,repeated};
    order.emplace_back(id,serial);
    if(order.size()>1024) {
        auto old=order.front(); order.pop_front();
        auto it=seen.find(old.first);
        if(it!=seen.end()&&it->second.serial==old.second) seen.erase(it);
    }
}
std::optional<uint32_t> inputMarker(const obs_source_frame *f) {
    if(!f->data[0]||f->width<8||f->height<8) return {};
    unsigned stride=1, offset=0; bool rgb=false;
    switch(f->format) {
    case VIDEO_FORMAT_NV12: case VIDEO_FORMAT_I420: case VIDEO_FORMAT_I444: break;
    case VIDEO_FORMAT_YUY2: stride=2; break;
    case VIDEO_FORMAT_UYVY: stride=2; offset=1; break;
    case VIDEO_FORMAT_BGRA: case VIDEO_FORMAT_BGRX: case VIDEO_FORMAT_RGBA: stride=4; rgb=true; break;
    default: return {};
    }
    if(uint64_t(f->width)*stride>f->linesize[0]) return {};
    return nuyox::decode([&](unsigned x,unsigned y) {
        auto *q=f->data[0]+uint64_t((2*y+1)*f->height/16)*f->linesize[0]+uint64_t((2*x+1)*f->width/16)*stride;
        return rgb?(int(q[0])+q[1]+q[2])/3:int(q[offset]);
    });
}
uint64_t beginNs=0, warmUntil=0;
uint32_t lagStart=0;
bool connected=false, calibration=false;
QPointer<QWidget> dock;
QLabel *status=nullptr,*inLabel=nullptr,*outLabel=nullptr,*detail=nullptr;
constexpr auto dockId="nuyox-capture-analyzer";
void record(Probe &p,uint64_t ts,uint64_t now) {
    p.media.push(ts); p.arrival.push(now);
}
void raw(void *,video_data *f) {
    if(!measuring.load(std::memory_order_relaxed)||!f) return;
    auto now=os_gettime_ns();
    std::unique_lock<std::mutex> lock(mx,std::try_to_lock);
    if(!lock) { ++skipped; return; }
    if(!measuring || now<warmUntil) return;
    record(output,f->timestamp,now);
    if(markerMode && f->data[0] && f->linesize[0]>=160) {
        auto id=nuyox::decode([&](unsigned x,unsigned y) {
            return int(f->data[0][((2*y+1)*90/16)*f->linesize[0]+(2*x+1)*160/16]);
        });
        output.markers.push(id);
        if(!id) selected.push({});
        else {
            auto it=seen.find(*id);
            if(it==seen.end()) { ++unmatched; selected.push({}); }
            else if(it->second.ambiguous) { ++ambiguous; selected.push({}); }
            else { ++matched; selected.push(uint32_t(it->second.serial)); }
        }
    }
    // Raw callback requests 160x90 I420. Compare only a sparse luma grid.
    if(!f->data[0] || f->linesize[0]<160) return;
    std::array<uint8_t,144> sample{};
    for(unsigned y=0;y<9;++y)
        for(unsigned x=0;x<16;++x)
            sample[y*16+x]=f->data[0][(y*10+5)*f->linesize[0]+x*10+5];
    if(output.haveLast && sample==output.last) ++output.repeat;
    output.last=sample; output.haveLast=true; ++output.sampled;
}
const char *filterName(void *) { return "NuyoX Input Timing"; }
void *makeFilter(obs_data_t *,obs_source_t *) { ++filters; return new int(0); }
void destroyFilter(void *p) { --filters; delete static_cast<int*>(p); }
obs_source_frame *filterVideo(void *,obs_source_frame *f) {
    if(!measuring.load(std::memory_order_relaxed)||!f||filters!=1) return f;
    auto now=os_gettime_ns();
    std::unique_lock<std::mutex> lock(mx,std::try_to_lock);
    if(!lock) { ++skipped; return f; }
    if(measuring && now>=warmUntil) {
        record(input,f->timestamp,now);
        if(markerMode) {
            auto id=inputMarker(f);
            input.markers.push(id);
            if(id) remember(*id,input.media.count);
        }
    }
    return f;
}
void stop() {
    measuring=false;
    if(connected) { obs_remove_raw_video_callback(raw,nullptr); connected=false; }
}
void start(bool timed) {
    stop();
    obs_video_info vi{};
    if(!obs_get_video_info(&vi)) { status->setText("OBS video unavailable"); return; }
    {
        std::lock_guard<std::mutex> lock(mx);
        input={}; output={}; skipped=0; calibration=timed;
        markerMode=markerCheck->isChecked(); seen.clear(); order.clear(); selected={};
        matched=unmatched=ambiguous=0;
        beginNs=os_gettime_ns(); warmUntil=beginNs+(timed?10000000000ULL:0);
        lagStart=obs_get_lagged_frames();
    }
    video_scale_info conv{};
    conv.format=VIDEO_FORMAT_I420; conv.width=160; conv.height=90;
    conv.colorspace=VIDEO_CS_DEFAULT; conv.range=VIDEO_RANGE_DEFAULT;
    obs_add_raw_video_callback(&conv,raw,nullptr); connected=true;
    measuring=true;
    status->setText(timed?"Stabilizing (10 s)":"Live measurement");
}
QString metrics(const Probe &p) {
    if(!p.media.valid) return QString("Awaiting frames (%1 observed)").arg(qulonglong(p.media.count));
    return QString("Frames: %1 | media: %2 FPS | arrival: %3 FPS\n"
                   "Media interval: %4 ms | media jitter: %5 ms\n"
                   "Arrival jitter: %6 ms | max arrival interval: %7 ms | non-monotonic: %8")
        .arg(qulonglong(p.media.count)).arg(p.media.fps(),0,'f',3)
        .arg(p.arrival.fps(),0,'f',3).arg(p.media.mean,0,'f',4)
        .arg(p.media.jitter(),0,'f',4).arg(p.arrival.jitter(),0,'f',4)
        .arg(p.arrival.maximum,0,'f',3).arg(qulonglong(p.media.discontinuities));
}
void refresh() {
    if(!dock) return;
    auto now=os_gettime_ns();
    if(measuring && calibration && now>=warmUntil+120000000000ULL) {
        stop(); status->setText("120 s measurement complete");
    } else if(measuring && calibration) {
        if(now<warmUntil) status->setText("Stabilizing (10 s)");
        else status->setText(QString("Calibration: %1 / 120 s").arg((now-warmUntil)/1e9,0,'f',1));
    }
    Probe a,b; nuyox::MarkerStats sel; uint64_t ok,miss,amb;
    { std::lock_guard<std::mutex> lock(mx); a=input; b=output; sel=selected; ok=matched; miss=unmatched; amb=ambiguous; }
    inLabel->setText(filters==1?metrics(a):"Add exactly one NuyoX Input Timing filter to an async capture source.");
    outLabel->setText(metrics(b));
    const auto lag=obs_get_lagged_frames();
    QString report=QString("Sampled luma repeats: %1 / %2 (not verified duplicates)\n"
                           "OBS lagged frames: %3 | analyzer lock misses: %4\n"
                           "Audio calibration: not implemented")
        .arg(qulonglong(b.repeat)).arg(qulonglong(b.sampled))
        .arg(qulonglong(lag>=lagStart?lag-lagStart:0)).arg(qulonglong(skipped.load()));
    if(markerMode) {
        auto histogram=[](const nuyox::MarkerStats &s) {
            QString h;
            for(unsigned i=0;i<10;++i) if(s.steps[i])
                h+=QString("  +%1: %2").arg(i==9?QString("9+"):QString::number(i)).arg(qulonglong(s.steps[i]));
            return h.isEmpty()?QString("N/A"):h;
        };
        report+=QString("\n\nReference IDs decoded: input %1/%2 | output %3/%4"
                        "\nInput ID steps: %5\nOutput ID steps: %6"
                        "\nMatched input frame positions: %7 | unmatched: %8 | ambiguous: %9"
                        "\nOBS source selection steps: %10")
            .arg(qulonglong(a.markers.decoded)).arg(qulonglong(a.media.count))
            .arg(qulonglong(b.markers.decoded)).arg(qulonglong(b.media.count))
            .arg(histogram(a.markers)).arg(histogram(b.markers))
            .arg(qulonglong(ok)).arg(qulonglong(miss)).arg(qulonglong(amb)).arg(histogram(sel));
        if(skipped.load() || filters!=1) report+="\nWARNING: incomplete probe data; do not treat steps as conclusive.";
    }
    detail->setText(report);
}
void onEvent(enum obs_frontend_event e,void *) {
    if(e==OBS_FRONTEND_EVENT_EXIT) stop();
}
}
bool obs_module_load(void) {
    obs_source_info info{};
    info.id="nuyox_input_timing"; info.type=OBS_SOURCE_TYPE_FILTER;
    info.output_flags=OBS_SOURCE_ASYNC_VIDEO;
    info.get_name=filterName; info.create=makeFilter; info.destroy=destroyFilter;
    info.filter_video=filterVideo;
    obs_register_source(&info);
    auto *w=new QWidget; dock=w;
    auto *layout=new QVBoxLayout(w);
    layout->addWidget(new QLabel("NuyoX Capture Analyzer | 0.1.0"));
    status=new QLabel("Idle"); layout->addWidget(status);
    auto *live=new QPushButton("Start Live Analysis");
    auto *cal=new QPushButton("120-second measurement");
    auto *end=new QPushButton("Stop");
    markerCheck=new QCheckBox("Reference ID test (full-screen grid, no overlays)");
    layout->addWidget(markerCheck);
    layout->addWidget(live); layout->addWidget(cal); layout->addWidget(end);
    layout->addWidget(new QLabel("Capture input (async filter)"));
    inLabel=new QLabel; inLabel->setWordWrap(true); layout->addWidget(inLabel);
    layout->addWidget(new QLabel("OBS raw output"));
    outLabel=new QLabel; outLabel->setWordWrap(true); layout->addWidget(outLabel);
    detail=new QLabel; detail->setWordWrap(true); layout->addWidget(detail);
    layout->addStretch();
    QObject::connect(live,&QPushButton::clicked,w,[]{start(false);});
    QObject::connect(cal,&QPushButton::clicked,w,[]{start(true);});
    QObject::connect(end,&QPushButton::clicked,w,[]{stop();status->setText("Stopped");});
    auto *timer=new QTimer(w); QObject::connect(timer,&QTimer::timeout,w,[]{refresh();});
    if(!obs_frontend_add_dock_by_id(dockId,"NuyoX Capture Analyzer",w)) { delete w; return false; }
    timer->start(500);
    obs_frontend_add_event_callback(onEvent,nullptr);
    return true;
}
void obs_module_unload(void) {
    stop(); obs_frontend_remove_event_callback(onEvent,nullptr);
    if(dock) obs_frontend_remove_dock(dockId);
}
