// SPDX-License-Identifier: GPL-2.0-or-later
// GPU rendering adapted from OBS Studio gpu-delay.c, GPL-2.0-or-later.
#pragma once
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <graphics/vec4.h>
#include <media-io/audio-io.h>
#include <media-io/video-io.h>
#include <util/platform.h>
#include <QDialog>
#include <QPointer>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QTimer>
#include <QMessageBox>
#include <vector>
#include <atomic>
#include <mutex>
#include <cstring>
#include "render_sync_math.hpp"
namespace nuyox {
struct RenderSync {
    obs_source_t *context;
    std::atomic<int> ms{0},trial{-1},actual{0};
    std::atomic<bool> filled{false};
    struct Frame {gs_texrender_t *tex=nullptr;gs_color_space space=GS_CS_SRGB;};
    std::vector<Frame> frames;
    size_t next=0,count=0,draw=0;
    uint32_t width=0,height=0;
    bool processed=false;
    int activeFrames=-1;
    explicit RenderSync(obs_source_t *s):context(s){}
    void clear(){
        for(auto &f:frames)if(f.tex)gs_texrender_destroy(f.tex);
        frames.clear();next=count=draw=0;filled=false;actual=0;
    }
};
inline void renderUpdate(void *data,obs_data_t *settings){
    static_cast<RenderSync*>(data)->ms=std::clamp(int(obs_data_get_int(settings,"delay_ms")),0,250);
}
inline void *renderCreate(obs_data_t *settings,obs_source_t *source){
    auto *s=new RenderSync(source);renderUpdate(s,settings);return s;
}
inline void renderDestroy(void *data){
    auto *s=static_cast<RenderSync*>(data);obs_enter_graphics();s->clear();obs_leave_graphics();delete s;
}
inline void renderTick(void *data,float){static_cast<RenderSync*>(data)->processed=false;}
inline const char *renderName(void*){return "NuyoX Auto Render Delay";}
inline void renderDefaults(obs_data_t *s){obs_data_set_default_int(s,"delay_ms",0);}
inline const char *drawTechnique(gs_color_space current,gs_color_space src,float &mult){
    mult=1;
    if(src==GS_CS_SRGB||src==GS_CS_SRGB_16F){
        if(current==GS_CS_709_SCRGB){mult=obs_get_video_sdr_white_level()/80.f;return "DrawMultiply";}
    }else if(src==GS_CS_709_EXTENDED){
        if(current==GS_CS_SRGB||current==GS_CS_SRGB_16F)return "DrawTonemap";
        if(current==GS_CS_709_SCRGB){mult=obs_get_video_sdr_white_level()/80.f;return "DrawMultiply";}
    }else if(src==GS_CS_709_SCRGB){
        if(current==GS_CS_SRGB||current==GS_CS_SRGB_16F){mult=80.f/obs_get_video_sdr_white_level();return "DrawMultiplyTonemap";}
        if(current==GS_CS_709_EXTENDED){mult=80.f/obs_get_video_sdr_white_level();return "DrawMultiply";}
    }
    return "Draw";
}
inline gs_color_space renderColor(void *data,size_t n,const gs_color_space *pref){
    auto &s=*static_cast<RenderSync*>(data);
    if(s.count&&s.draw<s.frames.size())return s.frames[s.draw].space;
    auto *target=obs_filter_get_target(s.context);
    return target?obs_source_get_color_space(target,n,pref):(n?pref[0]:GS_CS_SRGB);
}
inline void renderVideo(void *data,gs_effect_t*){
    auto &s=*static_cast<RenderSync*>(data);
    auto *target=obs_filter_get_target(s.context),*parent=obs_filter_get_parent(s.context);
    obs_video_info vi{};
    if(!target||!parent||!obs_get_video_info(&vi)||!vi.fps_num||!vi.fps_den){s.clear();s.activeFrames=-1;obs_source_skip_video_filter(s.context);return;}
    double fm=1000.0*vi.fps_den/vi.fps_num;
    int trial=s.trial.load(),n=trial>=0?trial:delayFrames(s.ms.load(),fm);
    auto width=obs_source_get_base_width(target),height=obs_source_get_base_height(target);
    if(n!=s.activeFrames||width!=s.width||height!=s.height){
        s.clear();s.activeFrames=n;s.width=width;s.height=height;s.processed=false;
        if(n>0&&width&&height)s.frames.resize(size_t(n)+1);
    }
    if(!width||!height){s.filled=false;obs_source_skip_video_filter(s.context);return;}
    if(n==0){s.actual=0;s.filled=true;obs_source_skip_video_filter(s.context);return;}
    if(s.frames.empty()){s.filled=false;obs_source_skip_video_filter(s.context);return;}
    if(!s.processed){
        auto &f=s.frames[s.next];
        const gs_color_space pref[]={GS_CS_SRGB,GS_CS_SRGB_16F,GS_CS_709_EXTENDED};
        auto space=obs_source_get_color_space(target,3,pref);auto format=gs_get_format_from_space(space);
        if(f.tex&&gs_texrender_get_format(f.tex)!=format){gs_texrender_destroy(f.tex);f.tex=nullptr;}
        if(!f.tex)f.tex=gs_texrender_create(format,GS_ZS_NONE);
        if(!f.tex){s.filled=false;obs_source_skip_video_filter(s.context);return;}
        gs_texrender_reset(f.tex);gs_blend_state_push();gs_blend_function(GS_BLEND_ONE,GS_BLEND_ZERO);
        bool ok=gs_texrender_begin_with_color_space(f.tex,width,height,space);
        if(ok){
            vec4 zero;vec4_zero(&zero);gs_clear(GS_CLEAR_COLOR,&zero,0,0);
            gs_ortho(0,float(width),0,float(height),-100,100);
            uint32_t flags=obs_source_get_output_flags(target);
            if(target==parent&&!(flags&OBS_SOURCE_CUSTOM_DRAW)&&!(flags&OBS_SOURCE_ASYNC))obs_source_default_render(target);
            else obs_source_video_render(target);
            gs_texrender_end(f.tex);f.space=space;
        }
        gs_blend_state_pop();
        if(!ok){s.filled=false;obs_source_skip_video_filter(s.context);return;}
        s.next=(s.next+1)%s.frames.size();s.count=std::min(s.count+1,s.frames.size());
        s.draw=s.count==s.frames.size()?s.next:(s.next+s.frames.size()-1)%s.frames.size();
        s.actual=s.count==s.frames.size()?n:0;s.filled=s.count==s.frames.size();s.processed=true;
    }
    auto &f=s.frames[s.draw];auto *tex=f.tex?gs_texrender_get_texture(f.tex):nullptr;
    if(!tex){obs_source_skip_video_filter(s.context);return;}
    float mult;auto technique=drawTechnique(gs_get_color_space(),f.space,mult);
    auto *effect=obs_get_base_effect(OBS_EFFECT_DEFAULT);
    bool old=gs_framebuffer_srgb_enabled();gs_enable_framebuffer_srgb(true);
    gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect,"image"),tex);
    gs_effect_set_float(gs_effect_get_param_by_name(effect,"multiplier"),mult);
    while(gs_effect_loop(effect,technique))gs_draw_sprite(tex,0,width,height);
    gs_enable_framebuffer_srgb(old);
}
inline QPointer<QDialog> calibrationWindow;
inline bool outputBusy(){return obs_frontend_streaming_active()||obs_frontend_recording_active()||obs_frontend_replay_buffer_active();}
inline void findOtherDelay(obs_source_t*,obs_source_t *child,void *data){
    auto &pair=*static_cast<std::pair<obs_source_t*,bool>*>(data);
    const char *id=obs_source_get_unversioned_id(child);
    if(child!=pair.first&&obs_source_enabled(child)&&id&&(!std::strcmp(id,"gpu_delay")||!std::strcmp(id,"nuyox_auto_render_delay")))pair.second=true;
}
inline bool otherDelay(obs_source_t *parent,obs_source_t *filter){
    std::pair<obs_source_t*,bool> pair{filter,false};obs_source_enum_filters(parent,findOtherDelay,&pair);return pair.second;
}
class RenderCalibration final:public QDialog {
    RenderSync *filter;
    obs_source_t *filterRef=nullptr,*videoSource=nullptr,*audioSource=nullptr;
    QLabel *status=nullptr,*values=nullptr;QPushButton *cancel=nullptr;QTimer timer;
    struct Route{obs_source_t *s;uint32_t old,temporary;};std::vector<Route> routes;
    size_t track=5;int64_t audioOffset=0;
    double frameMs=0,base=0;
    int phase=0,probeFrames=0,candidate=0,stageFrames=0;
    uint64_t started=0,stageStart=0;
    std::atomic<bool> collecting{false};
    bool attached=false,finished=false,conflict=false,stageArmed=false;
    std::mutex am,vm;ToneDetector tone;uint64_t expectedAudio=0;
    bool videoSeen=false,bright=false;std::vector<uint64_t> a,v;
    static bool collectSources(void *ctx,obs_source_t *s){
        if(obs_source_get_output_flags(s)&OBS_SOURCE_AUDIO)static_cast<std::vector<obs_source_t*>*>(ctx)->push_back(obs_source_get_ref(s));return true;
    }
    struct Check{obs_source_t *target;uint32_t mask;bool conflict=false;};
    static bool checkSource(void *ctx,obs_source_t *s){
        auto &c=*static_cast<Check*>(ctx);
        if(s!=c.target&&(obs_source_get_output_flags(s)&OBS_SOURCE_AUDIO)&&obs_source_active(s)&&!obs_source_muted(s)&&obs_source_get_volume(s)>0.0001f&&(obs_source_get_audio_mixers(s)&c.mask))c.conflict=true;
        return true;
    }
    bool isolated(){
        if(!audioSource||!obs_source_active(audioSource)||obs_source_muted(audioSource)||obs_source_get_volume(audioSource)<=0.0001f||!(obs_source_get_audio_mixers(audioSource)&(1u<<track)))return false;
        Check c{audioSource,1u<<track};obs_enum_sources(checkSource,&c);return !c.conflict;
    }
    bool route(){
        for(size_t i=0;i<6;++i){track=i;if(isolated())return true;}
        track=5;std::vector<obs_source_t*> all;obs_enum_sources(collectSources,&all);
        bool found=false;auto bit=1u<<track;
        for(auto *s:all){
            if(!s)continue;if(s==audioSource)found=true;
            auto old=obs_source_get_audio_mixers(s);auto next=s==audioSource?old|bit:old&~bit;
            if(old!=next){routes.push_back({s,old,next});obs_source_set_audio_mixers(s,next);}else obs_source_release(s);
        }
        if(!found){auto old=obs_source_get_audio_mixers(audioSource);if(!(old&bit)){routes.push_back({obs_source_get_ref(audioSource),old,old|bit});obs_source_set_audio_mixers(audioSource,old|bit);}}
        return isolated();
    }
    void restoreRoutes(){
        for(auto &r:routes){if(obs_source_get_audio_mixers(r.s)==r.temporary)obs_source_set_audio_mixers(r.s,r.old);else conflict=true;obs_source_release(r.s);}routes.clear();
    }
    static void audio(void *ctx,size_t,audio_data *data){
        auto &s=*static_cast<RenderCalibration*>(ctx);
        if(!s.collecting||!data||!data->data[0])return;
        std::unique_lock<std::mutex> lock(s.am,std::try_to_lock);if(!lock||!s.collecting)return;
        if(s.expectedAudio&&std::abs(double(data->timestamp)-double(s.expectedAudio))>2000000)s.tone={};
        s.expectedAudio=data->timestamp+uint64_t(data->frames)*1000000000ULL/48000;
        auto *samples=reinterpret_cast<const float*>(data->data[0]);
        for(unsigned i=0;i<data->frames;++i){uint64_t event=0;
            if(s.tone.sample(samples[i],data->timestamp+uint64_t(i)*1000000000ULL/48000,event)&&s.a.size()<64)s.a.push_back(event);
        }
    }
    static void video(void *ctx,video_data *data){
        auto &s=*static_cast<RenderCalibration*>(ctx);
        if(!s.collecting||!data||!data->data[0]||data->linesize[0]<160)return;
        std::unique_lock<std::mutex> lock(s.vm,std::try_to_lock);if(!lock||!s.collecting)return;
        unsigned sum=0;for(unsigned y=40;y<50;++y)for(unsigned x=74;x<86;++x)sum+=data->data[0][y*data->linesize[0]+x];
        bool on=sum/120>150;if(s.videoSeen&&on&&!s.bright&&s.v.size()<64)s.v.push_back(data->timestamp);s.videoSeen=true;s.bright=on;
    }
    void stage(int frames){
        collecting=false;{std::scoped_lock lock(am,vm);a.clear();v.clear();tone={};expectedAudio=0;videoSeen=bright=false;}
        stageFrames=frames;filter->trial=frames;stageArmed=false;stageStart=os_gettime_ns();
    }
    void cleanup(){
        collecting=false;timer.stop();
        if(attached){obs_remove_raw_video_callback(video,this);obs_remove_raw_audio_callback(track,audio,this);attached=false;}
        filter->trial=-1;restoreRoutes();
    }
    void fail(const QString &msg){
        if(finished)return;cleanup();finished=true;
        status->setText(msg+"\nPrevious video delay retained. Audio offset unchanged.");cancel->setText("Close");
    }
    void succeed(double residual){
        cleanup();if(conflict){fail("Audio routing changed during calibration.");return;}
        auto *settings=obs_source_get_settings(filterRef);int ms=int(std::lround(candidate*frameMs));
        obs_data_set_int(settings,"delay_ms",ms);obs_source_update(filterRef,settings);obs_data_release(settings);
        finished=true;status->setText(QString("Calibrated — %1 ms video delay applied.").arg(ms));
        values->setText(QString("Verified residual: %1 ms\n%2 output frames · Audio offset unchanged.").arg(residual,0,'f',1).arg(candidate));
        cancel->setText("Close");obs_source_update_properties(filterRef);
    }
    void tick(){
        if(finished)return;auto now=os_gettime_ns();
        if(outputBusy()||obs_source_removed(videoSource)||obs_source_removed(audioSource)||!obs_source_enabled(filterRef)||!obs_source_active(videoSource)||!isolated()||obs_source_get_sync_offset(audioSource)!=audioOffset||otherDelay(videoSource,filterRef)){fail("OBS source or output settings changed.");return;}
        for(auto &r:routes)if(obs_source_get_audio_mixers(r.s)!=r.temporary){fail("Audio routing changed.");return;}
        obs_video_info vi{};if(!obs_get_video_info(&vi)||!vi.fps_num||std::abs(1000.0*vi.fps_den/vi.fps_num-frameMs)>0.001){fail("OBS frame rate changed.");return;}
        if(now-started>=120000000000ULL){fail("Calibration timed out.");return;}
        if(!stageArmed){
            if(now-stageStart>=2000000000ULL&&filter->filled&&filter->actual==stageFrames){stageArmed=true;collecting=true;stageStart=now;}
            else if(now-stageStart>=10000000000ULL)fail("Video delay buffer did not become ready.");
            return;
        }
        std::vector<uint64_t> av,vv;
        {std::unique_lock<std::mutex> l(am,std::try_to_lock);if(!l)return;av=a;}
        {std::unique_lock<std::mutex> l(vm,std::try_to_lock);if(!l)return;vv=v;}
        auto r=pairPulses(vv,av,2*frameMs+10);
        status->setText(QString("%1 / 3 — %2").arg(phase+1).arg(phase==0?"Measuring original A/V delay":phase==1?"Checking known video delay":"Verifying calculated delay"));
        if(r.pairs)values->setText(QString("Measured A/V difference: %1 ms\n%2 matched signals").arg(r.robustDelay,0,'f',1).arg(qulonglong(r.pairs)));
        else values->setText("Waiting for reference flash and tone…");
        if(r.pairs<6){if(now-stageStart>=28000000000ULL)fail("Reference signal missing or incomplete.");return;}
        if(!stageUsable(r,frameMs)){if(r.pairs>=12||now-stageStart>=28000000000ULL)fail("Reference signal timing varies too much.");return;}
        if(phase==0){
            base=r.robustDelay;if(base<-(frameMs/2+8)||base>250+frameMs/2){fail("A positive video delay cannot correct this measurement.");return;}
            candidate=delayFrames(base,frameMs);phase=1;stage(probeFrames);
        }else if(phase==1){
            if(!responseMatches(base,r.robustDelay,probeFrames,frameMs)){fail(QString("Known delay check failed: expected %1 ms change, measured %2 ms.").arg(probeFrames*frameMs,0,'f',1).arg(base-r.robustDelay,0,'f',1));return;}
            phase=2;stage(candidate);
        }else{
            if(!residualAcceptable(r.robustDelay,frameMs)){fail(QString("Final verification failed: residual %1 ms.").arg(r.robustDelay,0,'f',1));return;}
            succeed(r.robustDelay);
        }
    }
public:
    RenderCalibration(RenderSync *f,obs_source_t *audio,QWidget *parent):QDialog(parent),filter(f),audioSource(audio){
        filterRef=obs_source_get_ref(f->context);auto *src=obs_filter_get_parent(f->context);if(src)videoSource=obs_source_get_ref(src);
        setWindowTitle("NuyoX Auto Render Delay");setWindowModality(Qt::ApplicationModal);setAttribute(Qt::WA_DeleteOnClose);
        auto *layout=new QVBoxLayout(this);status=new QLabel("Starting calibration…");status->setWordWrap(true);values=new QLabel;values->setWordWrap(true);
        layout->addWidget(status);layout->addWidget(values);cancel=new QPushButton("Cancel");layout->addWidget(cancel);
        QObject::connect(cancel,&QPushButton::clicked,this,&QDialog::reject);
        QObject::connect(&timer,&QTimer::timeout,this,[this]{tick();});resize(380,150);
    }
    void begin(){
        obs_video_info vi{};
        if(!videoSource||!audioSource||outputBusy()||!obs_source_enabled(filterRef)||!obs_source_active(videoSource)||!obs_source_active(audioSource)||obs_source_muted(audioSource)||otherDelay(videoSource,filterRef)||!obs_get_video_info(&vi)||!vi.fps_num||!vi.fps_den){fail("Use an active capture-only scene and audio source. Stop outputs and disable any other Render Delay filter first.");return;}
        frameMs=1000.0*vi.fps_den/vi.fps_num;probeFrames=delayFrames(100,frameMs);
        if(!probeFrames||!route()){fail("Could not isolate the selected audio source.");return;}
        audioOffset=obs_source_get_sync_offset(audioSource);
        audio_convert_info ac{};ac.samples_per_sec=48000;ac.format=AUDIO_FORMAT_FLOAT_PLANAR;ac.speakers=SPEAKERS_MONO;
        video_scale_info vc{};vc.width=160;vc.height=90;vc.format=VIDEO_FORMAT_I420;vc.colorspace=VIDEO_CS_DEFAULT;vc.range=VIDEO_RANGE_DEFAULT;
        a.reserve(64);v.reserve(64);obs_add_raw_audio_callback(track,&ac,audio,this);obs_add_raw_video_callback(&vc,video,this);attached=true;
        started=os_gettime_ns();stage(0);timer.start(250);
    }
    void done(int r) override{cleanup();finished=true;QDialog::done(r);}
    ~RenderCalibration() override{cleanup();if(filterRef)obs_source_release(filterRef);if(videoSource)obs_source_release(videoSource);if(audioSource)obs_source_release(audioSource);}
};
inline bool listAudioForFilter(void *ctx,obs_source_t *source){
    if(obs_source_get_output_flags(source)&OBS_SOURCE_AUDIO)obs_property_list_add_string(static_cast<obs_property_t*>(ctx),obs_source_get_name(source),obs_source_get_uuid(source));return true;
}
inline bool calibrateButton(obs_properties_t*,obs_property_t*,void *data){
    auto *f=static_cast<RenderSync*>(data);if(!f)return false;
    if(calibrationWindow){calibrationWindow->raise();return false;}
    auto *settings=obs_source_get_settings(f->context);auto *audio=obs_get_source_by_uuid(obs_data_get_string(settings,"audio_uuid"));obs_data_release(settings);
    auto *parent=static_cast<QWidget*>(obs_frontend_get_main_window());
    if(!audio){QMessageBox::information(parent,"NuyoX","Select an audio source first.");return false;}
    auto *dialog=new RenderCalibration(f,audio,parent);calibrationWindow=dialog;dialog->show();dialog->begin();return false;
}
inline obs_properties_t *renderProps(void *data){
    auto *props=obs_properties_create();auto *list=obs_properties_add_list(props,"audio_uuid","Audio source",OBS_COMBO_TYPE_LIST,OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(list,"Select audio source","");obs_enum_sources(listAudioForFilter,list);
    auto *delay=obs_properties_add_int(props,"delay_ms","Current video delay (ms)",0,250,1);obs_property_set_enabled(delay,false);
    obs_properties_add_text(props,"note","Play AV-calibration.mkv fullscreen. Calibrate temporarily tests video delay and automatically saves a verified result. Audio offset is unchanged.",OBS_TEXT_INFO);
    obs_properties_add_button2(props,"calibrate","Calibrate",calibrateButton,data);return props;
}
inline void cancelRenderCalibration(){if(calibrationWindow)calibrationWindow->reject();}
inline void registerRenderSync(){
    obs_source_info info{};info.id="nuyox_auto_render_delay";info.type=OBS_SOURCE_TYPE_FILTER;info.output_flags=OBS_SOURCE_VIDEO;
    info.get_name=renderName;info.create=renderCreate;info.destroy=renderDestroy;info.update=renderUpdate;info.get_defaults=renderDefaults;info.get_properties=renderProps;
    info.video_tick=renderTick;info.video_render=renderVideo;info.video_get_color_space=renderColor;obs_register_source(&info);
}
}
