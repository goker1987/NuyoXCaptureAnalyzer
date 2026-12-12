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
#include <QTabWidget>
#include <QGroupBox>
#include <QScrollArea>
#include <QProgressBar>
#include <QHBoxLayout>
#include <QSpinBox>
#include <QClipboard>
#include <QApplication>
#include <unordered_map>
#include <deque>
#include "render_sync_filter.hpp"
#include "live_trace.hpp"
#include <QFileInfo>

OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_description(void) { return "NuyoX Capture Analyzer v0.2.1"; }
namespace {
struct Probe {
    nuyox::Timing media, arrival;
    uint64_t repeat=0, sampled=0;
    std::array<uint8_t, 144> last{};
    bool haveLast=false;
    nuyox::MarkerStats markers;
};
std::mutex mx;
nuyox::LiveTrace liveTrace;
nuyox::LiveGraph *liveGraph=nullptr;
QLabel *liveInfo=nullptr;
QPushButton *openLogs=nullptr;
bool tickConnected=false;
std::atomic<bool> liveSession{false};
std::mutex liveSourceGate;
void traceTick(void*,float){if(liveSession.load(std::memory_order_relaxed))liveTrace.event(nuyox::LiveLane::tick,os_gettime_ns(),obs_get_video_frame_time());}
Probe input, output;
std::atomic<bool> measuring{false};
std::atomic<unsigned> filters{0};
std::atomic<uint64_t> skipped{0};
std::atomic<bool> markerMode{false};
QLabel *videoSummary=nullptr;
QProgressBar *progress=nullptr;
QTabWidget *tabs=nullptr;
QSpinBox *expectedStep=nullptr;
QLabel *resultLabel=nullptr;
unsigned expected=2;
uint32_t lagEnd=0;
uint64_t endNs=0;
bool hasRun=false;

unsigned captureConfigured=120;
QSpinBox *captureRate=nullptr;
QPointer<QWidget> dock;
QPushButton *startVideo=nullptr,*startLive=nullptr,*stopButton=nullptr,*resetButton=nullptr;
bool preparing=false;
void controls(bool busy,bool setup=false) {
    if(!dock||!startVideo)return;
    startVideo->setEnabled(!busy);startLive->setEnabled(!busy);
    stopButton->setEnabled(busy&&!setup);resetButton->setEnabled(!setup);
    expectedStep->setEnabled(!busy);captureRate->setEnabled(!busy);
}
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

QLabel *status=nullptr,*inLabel=nullptr,*outLabel=nullptr,*detail=nullptr;
constexpr auto dockId="nuyox-capture-analyzer";
void record(Probe &p,uint64_t ts,uint64_t now) {
    p.media.push(ts); p.arrival.push(now);
}
void raw(void *,video_data *f) {
    if(!measuring.load(std::memory_order_relaxed)||!f) return;
    auto now=os_gettime_ns();
    if(liveSession.load(std::memory_order_relaxed))liveTrace.event(nuyox::LiveLane::output,now,f->timestamp);
    std::unique_lock<std::mutex> lock(mx,std::try_to_lock);
    if(!lock) { ++skipped; return; }
    if(!measuring || now<warmUntil || (calibration && now>=warmUntil+120000000000ULL)) return;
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
    if(liveSession.load(std::memory_order_relaxed))return; // No image sampling in live diagnostics.
    if(!f->data[0] || f->linesize[0]<160) return;
    std::array<uint8_t,144> sample{};
    for(unsigned y=0;y<9;++y)
        for(unsigned x=0;x<16;++x)
            sample[y*16+x]=f->data[0][(y*10+5)*f->linesize[0]+x*10+5];
    if(output.haveLast && sample==output.last) ++output.repeat;
    output.last=sample; output.haveLast=true; ++output.sampled;
}
const char *filterName(void *) { return "NuyoX Input Timing"; }
obs_properties_t *filterProps(void *) {auto *props=obs_properties_create();obs_properties_add_text(props,"info","Optional source-side cadence probe. No intentional delay or frame modification. Not needed for Audio Sync. Use only for Video diagnostics.",OBS_TEXT_INFO);return props;}
void *makeFilter(obs_data_t *,obs_source_t *) { ++filters; return new int(0); }
void destroyFilter(void *p) { --filters; delete static_cast<int*>(p); }
obs_source_frame *filterVideo(void *,obs_source_frame *f) {
    if(!measuring.load(std::memory_order_relaxed)||!f||filters!=1) return f;
    auto now=os_gettime_ns();
    if(liveSession.load(std::memory_order_relaxed)){std::lock_guard<std::mutex> guard(liveSourceGate);if(liveSession.load(std::memory_order_relaxed))liveTrace.event(nuyox::LiveLane::selected,now,f->timestamp);}
    std::unique_lock<std::mutex> lock(mx,std::try_to_lock);
    if(!lock) { ++skipped; return f; }
    if(measuring && now>=warmUntil && (!calibration || now<warmUntil+120000000000ULL)) {
        record(input,f->timestamp,now);
        if(markerMode) {
            auto id=inputMarker(f);
            input.markers.push(id);
            if(id) remember(*id,input.media.count);
        }
    }
    return f;
}
void stop(bool finished=false) {
    if(measuring.exchange(false)) { endNs=os_gettime_ns(); lagEnd=obs_get_lagged_frames(); }
    liveSession=false;
    if(connected) { obs_remove_raw_video_callback(raw,nullptr); connected=false; }
    if(tickConnected){obs_remove_tick_callback(traceTick,nullptr);tickConnected=false;}
    // Source filter may already be executing. Quiesce it through a dedicated guard below.
    {std::lock_guard<std::mutex> lock(liveSourceGate);}
    liveTrace.stop();
    controls(false);
}
void start(bool timed) {
    if(preparing||measuring||nuyox::calibrationWindow)return;
    stop();
    preparing=true;controls(true,true);
    obs_video_info vi{};
    if(!obs_get_video_info(&vi)||!vi.fps_num||!vi.fps_den) { status->setText("OBS video unavailable"); preparing=false;controls(false);return; }
    {
        std::lock_guard<std::mutex> lock(mx);
        input={}; output={}; skipped=0; calibration=timed;
        expected=std::clamp(unsigned(std::lround(double(expectedStep->value())*vi.fps_den/vi.fps_num)),1u,8u); captureConfigured=unsigned(captureRate->value()); hasRun=true; endNs=0; lagEnd=0;
        markerMode=timed; seen.clear(); order.clear(); selected={};
        matched=unmatched=ambiguous=0;
        beginNs=os_gettime_ns(); warmUntil=beginNs+(timed?10000000000ULL:0);
        lagStart=obs_get_lagged_frames();
    }
    video_scale_info conv{};
    conv.format=VIDEO_FORMAT_I420; conv.width=160; conv.height=90;
    conv.colorspace=VIDEO_CS_DEFAULT; conv.range=VIDEO_RANGE_DEFAULT;
    if(!timed){
        if(!liveTrace.start(1000.0*vi.fps_den/vi.fps_num,captureConfigured)){status->setText("Could not open live CSV log.");hasRun=false;preparing=false;controls(false);return;}
        liveSession=true;obs_add_tick_callback(traceTick,nullptr);tickConnected=true;
        if(liveGraph)liveGraph->resume();
    }
    obs_add_raw_video_callback(&conv,raw,nullptr); connected=true;
    measuring=true;preparing=false;controls(true);
    progress->setVisible(timed);progress->setValue(0);status->setText(timed?"Preparing test…":"Live analysis · logging");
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
    if(!dock||preparing) return;
    auto now=os_gettime_ns();
    if(liveInfo){liveInfo->setText(QString("CSV: %1\nQueue drops: %2 | %3\nCapture ingress / buffer depth / physical preview presentation / A-V drift: not exposed by current probes.")
       .arg(liveTrace.filePath().isEmpty()?QString("Not started"):liveTrace.filePath()).arg(qulonglong(liveTrace.drops())).arg(liveTrace.failed()?"Log write error":liveTrace.running()?"Logging":"Idle"));if(openLogs)openLogs->setEnabled(!liveTrace.filePath().isEmpty());}
    if(measuring&&calibration)progress->setValue(now<warmUntil?0:int(std::min<uint64_t>(120,(now-warmUntil)/1000000000ULL)));
    if(measuring && calibration && now>=warmUntil+120000000000ULL) {
        stop(true); progress->setValue(120);status->setText("Measurement complete");
    } else if(measuring && calibration) {
        if(now<warmUntil) status->setText("Stabilizing (10 s)");
        else status->setText(QString("Calibration: %1 / 120 s").arg((now-warmUntil)/1e9,0,'f',1));
    }
    Probe a,b; nuyox::MarkerStats sel; uint64_t ok,miss,amb;
    { std::lock_guard<std::mutex> lock(mx); a=input; b=output; sel=selected; ok=matched; miss=unmatched; amb=ambiguous; }
    inLabel->setText(filters==1?metrics(a):"Add exactly one NuyoX Input Timing filter to an async capture source.");
    outLabel->setText(metrics(b));
    const auto lag=measuring?obs_get_lagged_frames():lagEnd;
    QString report=QString("Sampled luma repeats: %1 / %2 (not verified duplicates)\n"
                           "OBS lagged frames: %3 | analyzer lock misses: %4\n"
                           "Video cadence diagnostics.")
        .arg(qulonglong(b.repeat)).arg(qulonglong(b.sampled))
        .arg(qulonglong(lag>=lagStart?lag-lagStart:0)).arg(qulonglong(skipped.load()));
    if(markerMode) {
        auto histogram=[](const nuyox::MarkerStats &s) {
            QString h;
            for(unsigned i=0;i<10;++i) if(s.steps[i])
                h+=QString("  +%1: %2").arg(i==9?QString("9+"):QString::number(i)).arg(qulonglong(s.steps[i]));
            return h.isEmpty()?QString("N/A"):h;
        };
        report+=QString("\n\nReference IDs decoded: selected %1/%2 | output %3/%4"
                        "\nSelected source ID steps: %5\nOutput ID steps: %6"
                        "\nMatched selected frame IDs: %7 | unmatched: %8 | ambiguous: %9"
                        "\nSelected-callback index steps: %10 (not capture arrival steps)")
            .arg(qulonglong(a.markers.decoded)).arg(qulonglong(a.media.count))
            .arg(qulonglong(b.markers.decoded)).arg(qulonglong(b.media.count))
            .arg(histogram(a.markers)).arg(histogram(b.markers))
            .arg(qulonglong(ok)).arg(qulonglong(miss)).arg(qulonglong(amb)).arg(histogram(sel));
        if(skipped.load() || filters!=1) report+="\nWARNING: incomplete probe data; do not treat steps as conclusive.";
    }
    detail->setText(report);
    if(!hasRun) { resultLabel->setText("RESULT: No measurement yet.");videoSummary->setText("Ready."); return; }
    if(measuring && now<warmUntil) { resultLabel->setText("RESULT: Warming up.");videoSummary->setText("Preparing test…");return; }
    if(!a.media.valid || !b.media.valid) {
        resultLabel->setText("RESULT: INCOMPLETE — selected source or output data missing.");videoSummary->setText("No video data — check capture source and filter.");
        return;
    }
    const auto lagged=lag>=lagStart?lag-lagStart:0;
    QString result=QString("RESULT: %1\n")
        .arg(measuring?"PROVISIONAL (measuring)":(calibration&&endNs>=warmUntil+120000000000ULL?"COMPLETE":"STOPPED"));
    result+=QString("OBS timing: %1 | render lag: %2 | probe misses: %3\n")
        .arg(a.media.discontinuities||b.media.discontinuities?"timestamp discontinuities":"no non-monotonic timestamps observed")
        .arg(qulonglong(lagged)).arg(qulonglong(skipped.load()));
    result+=QString("Output callback jitter: %1 ms (not content cadence).\n")
        .arg(b.arrival.jitter(),0,'f',4);
    result+=QString("Configured capture FPS (user-declared): %1\n").arg(captureConfigured);
    if(!markerMode) result+="Live timing: no image analysis. CSV records individual events. True content cadence and physical display presents are not verified.";
    else {
        uint64_t total=0;
        for(auto n:b.markers.steps) total+=n;
        uint64_t bad=total-b.markers.steps[expected];
        if(!total) result+="Reference cadence: N/A — no consecutive valid IDs.";
        else result+=QString("Reference cadence: %1/%2 steps differ from expected +%3 (%4%).")
            .arg(qulonglong(bad)).arg(qulonglong(total)).arg(expected).arg(100.0*bad/total,0,'f',3);
        uint64_t sourceTotal=0; for(auto n:a.markers.steps) sourceTotal+=n;
        if(sourceTotal) result+=QString("\nSelected-source step deviations: %1/%2.")
             .arg(qulonglong(sourceTotal-a.markers.steps[expected])).arg(qulonglong(sourceTotal));
        if(total&&sourceTotal&&bad&&sourceTotal==a.markers.steps[expected])
            result+="\nDeviations observed at output but not selected-source probe; investigate composition/output.";
        else if(sourceTotal&&sourceTotal!=a.markers.steps[expected])
            result+="\nDeviations already present at selected-source probe; upstream capture/selection/generator not separable.";
        if(a.markers.invalid||b.markers.invalid||a.markers.gaps||b.markers.gaps||skipped.load()||filters!=1)
            result+="\nCoverage warning: decoding failures, resets or missing observations; result is incomplete.";
        result+="\nReference IDs are generated by the test pattern, not HDMI clock measurements.";
    }
    result+="\nTrue pre-selection capture rate: N/A (OBS filter runs after frame selection).";
    resultLabel->setText(result);
    {
        uint64_t total=0;for(auto n:b.markers.steps)total+=n;
        QString brief=QString("%1 FPS output · %2 render lag").arg(b.media.fps(),0,'f',2).arg(qulonglong(lagged));
        if(!markerMode)brief+="\nLive timestamp and callback analysis.";
        else if(!total)brief+="\nNo reference IDs — run the full-screen generator and retry.";
        else {brief+=QString("\nCadence deviations: %1 / %2").arg(qulonglong(total-b.markers.steps[expected])).arg(qulonglong(total));if(a.markers.invalid||b.markers.invalid||a.markers.gaps||b.markers.gaps||skipped.load()||filters!=1)brief+=" · incomplete coverage";}
        videoSummary->setText(brief);
    }
}
void onEvent(enum obs_frontend_event e,void *) {
    if(e==OBS_FRONTEND_EVENT_EXIT||e==OBS_FRONTEND_EVENT_SCENE_CHANGED||e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED||
       e==OBS_FRONTEND_EVENT_STREAMING_STARTING||e==OBS_FRONTEND_EVENT_RECORDING_STARTING||e==OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING) {
        nuyox::cancelRenderCalibration();
        if(e==OBS_FRONTEND_EVENT_EXIT)stop();
    }
}
}
bool obs_module_load(void) {
    obs_source_info info{};
    info.id="nuyox_input_timing"; info.type=OBS_SOURCE_TYPE_FILTER;
    info.output_flags=OBS_SOURCE_ASYNC_VIDEO;
    info.get_name=filterName; info.create=makeFilter; info.destroy=destroyFilter;
    info.filter_video=filterVideo;info.get_properties=filterProps;
    obs_register_source(&info);
    nuyox::registerRenderSync();
    auto *w=new QWidget; dock=w;
    auto *layout=new QVBoxLayout(w);layout->setContentsMargins(8,8,8,8);layout->setSpacing(6);
    auto *head=new QLabel("NuyoX Capture Analyzer  |  0.2.1");head->setStyleSheet("font-weight:600;");layout->addWidget(head);
    status=new QLabel("Ready");status->setWordWrap(true);layout->addWidget(status);
    progress=new QProgressBar;progress->setRange(0,120);progress->setValue(0);progress->setFormat("%v / 120 s");layout->addWidget(progress);
    tabs=new QTabWidget;layout->addWidget(tabs);
    auto *videoTab=new QWidget;auto *videoLayout=new QVBoxLayout(videoTab);tabs->addTab(videoTab,"Video");
    auto *detailsTab=new QWidget;auto *detailsLayout=new QVBoxLayout(detailsTab);tabs->addTab(detailsTab,"Details");
    auto *hint=new QLabel("Live analysis: play normally. Graphs show measured timestamps and callback pacing, not pixels or actual display presents. For optional reference cadence testing, use the generator.");hint->setWordWrap(true);videoLayout->addWidget(hint);
    videoSummary=new QLabel("Ready.");videoSummary->setWordWrap(true);videoLayout->addWidget(videoSummary);
    auto *cal=new QPushButton("Start 2-minute cadence test");videoLayout->addWidget(cal);
    auto *live=new QPushButton("Start live analysis");videoLayout->addWidget(live);
    auto *scroll=new QScrollArea;scroll->setWidgetResizable(true);liveGraph=new nuyox::LiveGraph(liveTrace);scroll->setWidget(liveGraph);videoLayout->addWidget(scroll,1);
    liveInfo=new QLabel("No live session");liveInfo->setWordWrap(true);videoLayout->addWidget(liveInfo);
    openLogs=new QPushButton("Open log folder");openLogs->setEnabled(false);videoLayout->addWidget(openLogs);
    QObject::connect(openLogs,&QPushButton::clicked,w,[]{if(!liveTrace.filePath().isEmpty())QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(liveTrace.filePath()).absolutePath()));});
    auto *settings=new QGroupBox("Test configuration (does not change OBS)");auto *settingsLayout=new QVBoxLayout(settings);
    settingsLayout->addWidget(new QLabel("Nominal reference generator Hz"));expectedStep=new QSpinBox;expectedStep->setRange(30,500);expectedStep->setValue(240);settingsLayout->addWidget(expectedStep);
    settingsLayout->addWidget(new QLabel("Configured capture FPS"));captureRate=new QSpinBox;captureRate->setRange(1,360);captureRate->setValue(120);settingsLayout->addWidget(captureRate);detailsLayout->addWidget(settings);
    auto *detailScroll=new QScrollArea;detailScroll->setWidgetResizable(true);auto *detailBody=new QWidget;auto *dl=new QVBoxLayout(detailBody);detailScroll->setWidget(detailBody);detailsLayout->addWidget(detailScroll);
    dl->addWidget(new QLabel("OBS selected source frames"));
    inLabel=new QLabel;inLabel->setWordWrap(true);dl->addWidget(inLabel);
    dl->addWidget(new QLabel("OBS raw output"));
    outLabel=new QLabel;outLabel->setWordWrap(true);dl->addWidget(outLabel);
    detail=new QLabel;detail->setWordWrap(true);dl->addWidget(detail);
    resultLabel=new QLabel("No measurement yet.");resultLabel->setWordWrap(true);dl->addWidget(resultLabel);
    auto *bottom=new QHBoxLayout;auto *end=new QPushButton("Stop");auto *reset=new QPushButton("Reset");auto *copy=new QPushButton("Copy report");bottom->addWidget(end);bottom->addWidget(reset);bottom->addWidget(copy);layout->addLayout(bottom);
    startVideo=cal;startLive=live;stopButton=end;resetButton=reset;controls(false);
    QObject::connect(live,&QPushButton::clicked,w,[]{start(false);});
    QObject::connect(cal,&QPushButton::clicked,w,[]{start(true);});
    QObject::connect(end,&QPushButton::clicked,w,[]{stop();status->setText("Measurement stopped — result saved");});
    QObject::connect(reset,&QPushButton::clicked,w,[]{stop();liveTrace.reset();if(liveGraph)liveGraph->clear();hasRun=false;{std::lock_guard<std::mutex> lock(mx);input={};output={};selected={};skipped=0;matched=unmatched=ambiguous=0;}status->setText("Ready");progress->setValue(0);progress->setVisible(false);});
    QObject::connect(copy,&QPushButton::clicked,w,[]{QApplication::clipboard()->setText(status->text()+"\n"+resultLabel->text()+"\nSelected source:\n"+inLabel->text()+"\nOBS output:\n"+outLabel->text()+"\n"+detail->text());});
    auto *timer=new QTimer(w); QObject::connect(timer,&QTimer::timeout,w,[]{refresh();});
    if(!obs_frontend_add_dock_by_id(dockId,"NuyoX Capture Analyzer",w)) { delete w; return false; }
    timer->start(500);
    obs_frontend_add_event_callback(onEvent,nullptr);
    return true;
}
void obs_module_unload(void) {
    stop(); nuyox::cancelRenderCalibration(); obs_frontend_remove_event_callback(onEvent,nullptr);
    if(dock) obs_frontend_remove_dock(dockId);
}
