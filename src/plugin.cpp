// SPDX-License-Identifier: GPL-2.0-or-later
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <obs-encoder.h>
#include <util/source-profiler.h>
#include <util/platform.h>
#include <QWidget>
#include <QVBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QPointer>
#include <QScrollArea>
#include <QDesktopServices>
#include <QUrl>
#include <atomic>
#include <cstring>
#include "render_sync_filter.hpp"
#include "live_trace.hpp"
OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_description(void){return "NuyoX OBS Engine Analyzer v0.3.2";}
namespace {
nuyox::LiveTrace trace;
using nuyox::LiveLane;using nuyox::LiveEvent;
std::atomic<bool> running{false};
std::atomic<unsigned> filters{0};
std::atomic<uint64_t> sourceGen{1},engineGen{1},streamGen{1},recordGen{1};
QPointer<QWidget> dock;QPointer<QTimer> timer;QLabel *info=nullptr;
obs_output_t *stream=nullptr,*recording=nullptr;obs_source_t *capture=nullptr;
uint64_t lastComposition=0,tickWall=0,tickMedia=0;bool compositionSeen=false,exiting=false;
constexpr auto dockId="nuyox-capture-analyzer";
void tick(void*,float){
    if(!running)return;auto ts=obs_get_video_frame_time();
    LiveEvent e{};e.now=os_gettime_ns();e.media=ts;e.generation=engineGen.load();tickWall=e.now;tickMedia=ts;trace.event(LiveLane::tick,e);
}
void rendered(void*){
    if(!running)return;auto ts=obs_get_video_frame_time();
    if(compositionSeen&&lastComposition==ts)return;
    lastComposition=ts;compositionSeen=true;
    LiveEvent e{};e.now=os_gettime_ns();e.media=ts;e.generation=engineGen.load();e.a=tickMedia==ts&&tickWall&&e.now>=tickWall?double(e.now-tickWall)/1e6:-1;trace.event(LiveLane::output,e);
}
void packet(obs_output_t*,encoder_packet *pkt,encoder_packet_time *timing,void* param){
    if(!running||!pkt||pkt->type!=OBS_ENCODER_VIDEO||pkt->track_idx!=0)return;
    LiveEvent e{};e.now=os_gettime_ns();bool rec=param!=nullptr;e.generation=rec?recordGen.load():streamGen.load();e.c=e.d=-1;
    if(pkt->dts_usec>=0&&uint64_t(pkt->dts_usec)<UINT64_MAX/1000-1)e.media=uint64_t(pkt->dts_usec)*1000+1;
    e.a=double(pkt->pts);e.b=double(pkt->dts);
    if(timing){if(timing->ferc>=timing->fer&&timing->fer)e.c=double(timing->ferc-timing->fer)/1e6;if(timing->pir>=timing->cts&&timing->cts)e.d=double(timing->pir-timing->cts)/1e6;}
    trace.event(rec?LiveLane::recording:LiveLane::stream,e);
}
int recordToken=0;
void detachOne(obs_output_t *&o,void *param){if(o){obs_output_remove_packet_callback(o,packet,param);obs_output_release(o);o=nullptr;}}
void detach(){detachOne(stream,nullptr);detachOne(recording,&recordToken);}
void syncStream(){
    auto *next=obs_frontend_streaming_active()?obs_frontend_get_streaming_output():nullptr;trace.streamActive=next!=nullptr;
    trace.setSession(false,next!=nullptr);
    if(next!=stream){detachOne(stream,nullptr);++streamGen;stream=next;if(stream)obs_output_add_packet_callback(stream,packet,nullptr);}else if(next)obs_output_release(next);
    auto *rec=obs_frontend_recording_active()?obs_frontend_get_recording_output():nullptr;trace.recordingActive=rec!=nullptr;
    trace.setSession(true,rec!=nullptr);
    if(rec!=recording){detachOne(recording,&recordToken);++recordGen;recording=rec;if(recording)obs_output_add_packet_callback(recording,packet,&recordToken);}else if(rec)obs_output_release(rec);
}
const char *filterName(void*){return "NuyoX Input Timing";}
obs_properties_t *props(void*){
    auto *p=obs_properties_create();obs_properties_add_text(p,"info","Passive timestamp probe. Add exactly one enabled filter to the active capture source. No image analysis.",OBS_TEXT_INFO);return p;
}
void *makeFilter(obs_data_t*,obs_source_t *ctx){++filters;++sourceGen;return ctx;}
void destroyFilter(void*){--filters;++sourceGen;}
obs_source_frame *filterVideo(void*,obs_source_frame *f){
    if(!running||!f||filters!=1)return f;
    LiveEvent e{};e.now=os_gettime_ns();e.media=f->timestamp;e.engine=obs_get_video_frame_time();e.generation=sourceGen.load();trace.event(LiveLane::selected,e);return f;
}
void findFilter(obs_source_t*,obs_source_t *child,void *param){
    const char *id=obs_source_get_id(child);if(id&&!std::strcmp(id,"nuyox_input_timing")&&obs_source_enabled(child))*static_cast<bool*>(param)=true;
}
bool findCapture(void *param,obs_source_t *s){
    if(!(obs_source_get_output_flags(s)&OBS_SOURCE_ASYNC_VIDEO)||!obs_source_active(s))return true;
    bool found=false;obs_source_enum_filters(s,findFilter,&found);if(found){*static_cast<obs_source_t**>(param)=obs_source_get_ref(s);return false;}return true;
}
void poll(){
    if(exiting)return;
    double target=double(obs_get_frame_interval_ns())/1e6;
    if(!running){
        if(target<=0)return;
        if(!trace.start(target,0)){if(info)info->setText("Could not create CSV log directory/file.");return;}
        running=true;source_profiler_enable(true);obs_add_tick_callback(tick,nullptr);obs_add_main_rendered_callback(rendered,nullptr);
    }
    if(target>0&&std::abs(target-trace.targetMs())>.0001){trace.setTarget(target);++engineGen;++sourceGen;}
    obs_source_t *next=nullptr;if(filters==1)obs_enum_sources(findCapture,&next);
    if(next!=capture){if(capture)obs_source_release(capture);capture=next;++sourceGen;}else if(next)obs_source_release(next);
    profiler_result_t result{};
    if(capture&&source_profiler_fill_result(capture,&result)&&result.async_input>0){
        LiveEvent e{};e.now=os_gettime_ns();e.generation=sourceGen.load();e.a=result.async_input;e.b=double(result.async_input_best)/1e6;e.c=double(result.async_input_worst)/1e6;e.d=result.async_rendered;trace.event(LiveLane::profiler,e);
    }
    syncStream();
    if(info)info->setText(QString("Source: %1 | OBS target: %2 FPS\nIngress: %3 FPS | rendered: %4 FPS | min/max: %5/%6 ms\n%7 | queue misses: %8")
        .arg(capture?QString::fromUtf8(obs_source_get_name(capture)):QString("Add one active NuyoX Input Timing filter"))
        .arg(target>0?1000./target:0,0,'f',3).arg(result.async_input,0,'f',3).arg(result.async_rendered,0,'f',3)
        .arg(double(result.async_input_best)/1e6,0,'f',2).arg(double(result.async_input_worst)/1e6,0,'f',2)
        .arg(trace.failed()?"CSV write error":"Automatic CSV + session logs").arg(qulonglong(trace.drops())));
}
void stop(){
    if(exiting)return;exiting=true;if(timer)timer->stop();
    if(running.exchange(false)){detach();trace.setSession(false,false);trace.setSession(true,false);obs_remove_tick_callback(tick,nullptr);obs_remove_main_rendered_callback(rendered,nullptr);source_profiler_enable(false);}
    if(capture){obs_source_release(capture);capture=nullptr;}trace.stop();
}
void event(enum obs_frontend_event e,void*){
    if(e==OBS_FRONTEND_EVENT_EXIT){nuyox::cancelRenderCalibration();stop();}
    else if(e==OBS_FRONTEND_EVENT_FINISHED_LOADING)poll();
    else if(e==OBS_FRONTEND_EVENT_RECORDING_STARTED||e==OBS_FRONTEND_EVENT_RECORDING_STOPPED||e==OBS_FRONTEND_EVENT_STREAMING_STARTED||e==OBS_FRONTEND_EVENT_STREAMING_STOPPED){if(running)syncStream();}
    else if(e==OBS_FRONTEND_EVENT_SCENE_CHANGED||e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED||e==OBS_FRONTEND_EVENT_STREAMING_STARTING||e==OBS_FRONTEND_EVENT_RECORDING_STARTING||e==OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING){nuyox::cancelRenderCalibration();++sourceGen;}
}
}
bool obs_module_load(void){
    obs_source_info f{};f.id="nuyox_input_timing";f.type=OBS_SOURCE_TYPE_FILTER;f.output_flags=OBS_SOURCE_ASYNC_VIDEO;f.get_name=filterName;f.create=makeFilter;f.destroy=destroyFilter;f.get_properties=props;f.filter_video=filterVideo;obs_register_source(&f);
    nuyox::registerRenderSync();
    auto *w=new QWidget;dock=w;auto *layout=new QVBoxLayout(w);layout->setContentsMargins(6,6,6,6);
    auto *head=new QLabel("NuyoX OBS Engine Analyzer | 0.3.2");head->setStyleSheet("font-size:16px;font-weight:600");layout->addWidget(head);
    info=new QLabel("Waiting for OBS");info->setWordWrap(true);layout->addWidget(info);
    auto *scroll=new QScrollArea;scroll->setWidgetResizable(true);scroll->setWidget(new nuyox::LiveGraph(trace));layout->addWidget(scroll,1);
    auto *note=new QLabel("Ingress: rolling profiler summary. Green/gold: mean/max. Live: engine callbacks, not screen presentation. Exact buffer decisions unavailable.");note->setWordWrap(true);layout->addWidget(note);
    auto *logs=new QPushButton("Open logs");layout->addWidget(logs);QObject::connect(logs,&QPushButton::clicked,w,[]{if(!trace.filePath().isEmpty())QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(trace.filePath()).absolutePath()));});
    if(!obs_frontend_add_dock_by_id(dockId,"NuyoX OBS Engine Analyzer",w)){delete w;return false;}
    auto *pollTimer=new QTimer(w);timer=pollTimer;QObject::connect(pollTimer,&QTimer::timeout,w,[]{poll();});pollTimer->start(250);
    obs_frontend_add_event_callback(event,nullptr);return true;
}
void obs_module_unload(void){stop();nuyox::cancelRenderCalibration();obs_frontend_remove_event_callback(event,nullptr);if(dock)obs_frontend_remove_dock(dockId);}
