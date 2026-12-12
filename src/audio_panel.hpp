// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <obs.h>
#include <obs-frontend-api.h>
#include <media-io/audio-io.h>
#include <util/platform.h>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QMessageBox>
#include <QVBoxLayout>
#include <QWidget>
#include <QHBoxLayout>
#include <QStringList>
#include <QCheckBox>
#include <QSignalBlocker>
#include <array>
#include <mutex>
#include <atomic>
#include "audio_sync.hpp"
#include "audio_session.hpp"

namespace nuyox {
class AudioPanel {
    QComboBox *sources=nullptr;
    QLabel *label=nullptr,*summary=nullptr;
    QPushButton *apply=nullptr,*reloadButton=nullptr;
    bool uiBusy=false;
    AudioSession session;
    QString finishReason;
    // Published immutable event slots: single writer per stream, UI reads only published slots.
    std::array<uint64_t,256> liveVideo{},liveAudio{};
    QWidget *parent=nullptr;
    obs_source_t *target=nullptr;
    size_t mix=0;
    int64_t original=0,suggestion=0;
    bool connected=false,conflict=false,ready=false,complete=false,validated=false;
    std::atomic<bool> running{false};
    std::mutex audioMutex,videoMutex;
    std::atomic<unsigned> audioMissed{0},videoMissed{0},audioCount{0},videoCount{0};
    uint64_t from=0,until=0,lastAudio=0,expectedAudio=0,lastVideo=0;
    bool bright=false,videoSeen=false,audioBad=false,videoBad=false;
    unsigned audioGaps=0,videoGaps=0;
    ToneDetector tone;
    std::vector<uint64_t> v,a;
    double frameMs=0;
    struct Route { obs_source_t *source; uint32_t before, temporary; };
    std::vector<Route> routes;
    bool routingChanged=false;
    QString routeNote;
    void restoreRoutes() {
        for(auto &r:routes) {
            if(obs_source_get_audio_mixers(r.source)==r.temporary)
                obs_source_set_audio_mixers(r.source,r.before);
            else { conflict=true; routeNote+=" Routing changed externally; not overwritten."; }
            obs_source_release(r.source);
        }
        routes.clear();routingChanged=false;
    }
    QString sourceProblem() const {
        if(!target)return "Select an available OBS audio source.";
        if(!obs_source_active(target))return "Selected source is inactive. Enable it in the current scene or global audio settings.";
        if(obs_source_muted(target))return "Selected source is muted. Unmute it and retry.";
        if(obs_source_get_volume(target)<=0.0001f)return "Selected source volume is zero. Raise it and retry.";
        if(obs_frontend_streaming_active()||obs_frontend_recording_active()||obs_frontend_replay_buffer_active())
            return "Stop recording, streaming and replay buffer before calibration.";
        return {};
    }
    static bool collect(void *ctx,obs_source_t *s) {
        if(obs_source_get_output_flags(s)&OBS_SOURCE_AUDIO)
            static_cast<std::vector<obs_source_t*>*>(ctx)->push_back(obs_source_get_ref(s));
        return true;
    }
    bool prepareTrack() {
        routeNote.clear();
        for(size_t i=0;i<6;++i){mix=i;if(isolated()){routeNote=QString("Using existing isolated track %1.").arg(i+1);return true;}}
        // Start explicitly authorizes the temporary routing described in the UI.
        // Prefer a lane with no active program audio; track 6 is the fallback.
        mix=5;
        if(!sourceProblem().isEmpty()){summary->setText(sourceProblem());return false;}
        std::vector<obs_source_t*> all; obs_enum_sources(collect,&all);
        uint32_t bit=1u<<mix;
        bool haveTarget=false;
        for(auto *s:all) {
            if(!s)continue;
            if(s==target)haveTarget=true;
            auto before=obs_source_get_audio_mixers(s);
            auto after=s==target?before|bit:before&~bit;
            if(before!=after){routes.push_back({s,before,after});obs_source_set_audio_mixers(s,after);}
            else obs_source_release(s);
        }
        if(!haveTarget) {
            auto before=obs_source_get_audio_mixers(target);
            if(!(before&bit)){routes.push_back({obs_source_get_ref(target),before,before|bit});obs_source_set_audio_mixers(target,before|bit);}
        }
        routingChanged=!routes.empty();
        routeNote="Temporary isolated track 6.";
        if(!isolated()){restoreRoutes();summary->setText("Could not isolate selected source. Routing restored. Retry with other sources muted.");return false;}
        return true;
    }
    static bool list(void *ctx,obs_source_t *s) {
        if(obs_source_get_output_flags(s)&OBS_SOURCE_AUDIO) {
            auto *c=static_cast<QComboBox*>(ctx);
            auto name=QString::fromUtf8(obs_source_get_name(s));
            if(c->findText(name)<0) c->addItem(name);
        }
        return true;
    }
    struct Check { obs_source_t *target; uint32_t mask; bool conflict=false; };
    static bool other(void *ctx,obs_source_t *s) {
        auto &c=*static_cast<Check*>(ctx);
        if(s!=c.target && (obs_source_get_output_flags(s)&OBS_SOURCE_AUDIO)
           && obs_source_active(s) && !obs_source_muted(s)
           && (obs_source_get_audio_mixers(s)&c.mask) && obs_source_get_volume(s)>0.0001f) c.conflict=true;
        return true;
    }
    bool isolated() const {
        if(!target||!obs_source_active(target)||obs_source_muted(target)||obs_source_get_volume(target)<=0.0001f
           || !(obs_source_get_audio_mixers(target)&(1u<<mix))) return false;
        Check c{target,1u<<mix}; obs_enum_sources(other,&c); return !c.conflict;
    }
    static void audio(void *ctx,size_t,audio_data *data) {
        auto &s=*static_cast<AudioPanel*>(ctx);
        if(!s.running||!data||!data->data[0]) return;
        auto now=os_gettime_ns();
        std::unique_lock<std::mutex> lock(s.audioMutex,std::try_to_lock);
        if(!lock) { if(s.running)++s.audioMissed; return; }
        if(!s.running||now>=s.until) return;
        if(s.lastAudio&&data->timestamp<=s.lastAudio) { s.audioBad=true; return; }
        if(s.expectedAudio&&std::abs(double(data->timestamp)-double(s.expectedAudio))>2000000.0) {
            if(now>=s.from)++s.audioGaps;
            s.tone={}; // never join PCM samples across a timestamp gap
        }
        s.lastAudio=data->timestamp;
        s.expectedAudio=data->timestamp+uint64_t(data->frames)*1000000000ULL/48000;
        auto *pcm=reinterpret_cast<const float*>(data->data[0]);
        for(unsigned i=0;i<data->frames;++i) {
            uint64_t event=0;
            if(s.tone.sample(pcm[i],data->timestamp+uint64_t(i)*1000000000ULL/48000,event)) {
                if(now>=s.from) {
                    if(s.a.size()<256) {s.a.push_back(event);s.liveAudio[s.a.size()-1]=event;s.audioCount.store(unsigned(s.a.size()),std::memory_order_release);}
                    else s.audioBad=true;
                }
            }
        }
    }
public:
    void attach(QWidget *w,QVBoxLayout *layout,QVBoxLayout *details) {
        parent=w;
        auto *hint=new QLabel("Play AV-calibration.mkv on the gaming PC. Start, watch the offset, and Stop anytime. Automatically finishes at 120 s.");hint->setWordWrap(true);layout->addWidget(hint);
        sources=new QComboBox; sources->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        auto *sourceRow=new QHBoxLayout;sourceRow->addWidget(sources,1);
        auto *reload=new QPushButton("Refresh");reloadButton=reload;sourceRow->addWidget(reload);layout->addLayout(sourceRow);
        auto *routingHint=new QLabel("Start temporarily isolates audio if needed; original routing is restored on finish or Stop.");routingHint->setWordWrap(true);layout->addWidget(routingHint);
        summary=new QLabel("Choose the capture audio source.");summary->setWordWrap(true);layout->addWidget(summary);
        QObject::connect(reload,&QPushButton::clicked,w,[this]{ refreshSources(); });
        label=new QLabel("Audio details: not measured.");label->setWordWrap(true);details->addWidget(label);
        apply=new QPushButton("Apply recommended OBS sync offset");apply->setEnabled(false);layout->addWidget(apply);
        QObject::connect(apply,&QPushButton::clicked,w,[this]{
            if(uiBusy||!ready||running)return;
            if(!target||sources->currentText()!=QString::fromUtf8(obs_source_get_name(target))||!sourceProblem().isEmpty()||obs_source_get_sync_offset(target)!=original) {
                ready=false;apply->setEnabled(false);summary->setText("Audio source or current offset changed. Start a new measurement.");return;
            }
            if(QMessageBox::question(parent,"Apply offset",
                QString("%1\nSet %2 from %3 to %4 ms? Re-test to verify.")
                    .arg(validated?QString("Measurement passed quality checks."):QString("Trial estimate: quality warnings remain. This is not a verified calibration."))
                    .arg(QString::fromUtf8(obs_source_get_name(target))).arg(double(original)/1e6,0,'f',1).arg(qlonglong(suggestion)))!=QMessageBox::Yes) return;
            if(uiBusy||!ready||!target||!sourceProblem().isEmpty()||obs_source_get_sync_offset(target)!=original)return;
            obs_source_set_sync_offset(target,suggestion*1000000LL);
            ready=false;apply->setEnabled(false);
            summary->setText(QString("Current offset: %1 ms (applied)\nStart again to verify residual delay.").arg(qlonglong(suggestion)));
            label->setText(label->text()+QString("\nApplied %1 ms (previous %2 ms). Run calibration again to verify.")
                .arg(qlonglong(suggestion)).arg(double(original)/1e6,0,'f',1));
        });
        QObject::connect(sources,&QComboBox::currentTextChanged,w,[this]{if(!running){ready=false;apply->setEnabled(false);summary->setText("Ready — start audio calibration.");}});
        refreshSources();
    }
    void setBusy(bool busy){uiBusy=busy;if(sources)sources->setEnabled(!busy);if(reloadButton)reloadButton->setEnabled(!busy);if(apply)apply->setEnabled(!busy&&ready);}
    bool empty() const {return sources&&sources->count()==0;}
    void refreshSources() {
        if(!sources||running||uiBusy)return;
        auto old=sources->currentText();
        {QSignalBlocker block(sources);sources->clear();obs_enum_sources(list,sources);
        int i=sources->findText(old);if(i>=0)sources->setCurrentIndex(i);}
        if(old!=sources->currentText()){ready=false;apply->setEnabled(false);summary->setText(sources->count()?"Ready — start audio calibration.":"Waiting for OBS audio sources…");}
    }
    bool begin(uint64_t &warm,double interval) {
        stop(false); if(target) {obs_source_release(target);target=nullptr;}
        ready=false;validated=false;complete=false;apply->setText("Apply offset");apply->setEnabled(false);
        target=obs_get_source_by_name(sources->currentText().toUtf8().constData());
        auto problem=sourceProblem();
        if(!problem.isEmpty()){summary->setText(problem);label->setText(problem);return false;}
        conflict=false;
        if(!prepareTrack()){label->setText(summary->text());return false;}
        original=obs_source_get_sync_offset(target);
        // Start the entire warm-up and measurement after routing confirmation.
        warm=os_gettime_ns();
        const auto end=warm+AudioSession::duration;
        session.start(warm);finishReason.clear();
        {std::scoped_lock lock(audioMutex,videoMutex);v.clear();a.clear();v.reserve(256);a.reserve(256);tone={};bright=videoSeen=audioBad=videoBad=false;lastAudio=expectedAudio=lastVideo=0;
         from=warm;until=end;frameMs=interval;audioMissed=videoMissed=audioCount=videoCount=0;audioGaps=videoGaps=0;conflict=false;}
        audio_convert_info c{};c.samples_per_sec=48000;c.format=AUDIO_FORMAT_FLOAT_PLANAR;c.speakers=SPEAKERS_MONO;
        obs_add_raw_audio_callback(mix,&c,audio,this);connected=true;running=true;
        sources->setEnabled(false);summary->setText("Calibrating — detecting video and audio pulses.");
        label->setText(QString("Measuring %1 on track %2; current offset %3 ms.")
            .arg(QString::fromUtf8(obs_source_get_name(target))).arg(mix+1).arg(double(original)/1e6,0,'f',1));
        return true;
    }
    void video(uint64_t now,uint64_t ts,const uint8_t *plane,uint32_t stride) {
        if(!running||!plane||stride<160) return;
        std::unique_lock<std::mutex> lock(videoMutex,std::try_to_lock);
        if(!lock) {if(running)++videoMissed;return;}
        if(!running||now>=until) return;
        if(lastVideo&&ts<=lastVideo)videoBad=true;
        if(lastVideo&&double(ts)-double(lastVideo)>1.5*frameMs*1e6&&now>=from)++videoGaps;
        lastVideo=ts;
        unsigned sum=0;
        for(unsigned y=40;y<50;++y)for(unsigned x=74;x<86;++x)sum+=plane[y*stride+x];
        bool on=sum/120>150;
        if(videoSeen&&on&&!bright&&now>=from) {
            if(v.size()<256){v.push_back(ts);liveVideo[v.size()-1]=ts;videoCount.store(unsigned(v.size()),std::memory_order_release);}
            else videoBad=true;
        }
        bright=on;videoSeen=true;
    }
    AudioFinish tick(uint64_t now) {
        if(!running) return AudioFinish::none;
        if(!isolated()||obs_source_get_sync_offset(target)!=original) conflict=true;
        for(const auto &r:routes)if(obs_source_get_audio_mixers(r.source)!=r.temporary)conflict=true;
        const auto nv=videoCount.load(std::memory_order_acquire),na=audioCount.load(std::memory_order_acquire);
        std::vector<uint64_t> vs(liveVideo.begin(),liveVideo.begin()+nv),as(liveAudio.begin(),liveAudio.begin()+na);
        auto r=pairPulses(vs,as,2*frameMs+10);
        if(r.hasEstimate()) {
            summary->setText(QString("Current offset: %1 ms\nMeasured delay: %2 ms\nRecommended offset: %3 ms\n%4 pairs · Latest: %5 ms")
                .arg(double(original)/1e6,0,'f',0).arg(r.robustDelay,0,'f',1).arg(qlonglong(recommendedMs(original,r.robustDelay))).arg(qulonglong(r.pairs)).arg(r.events.back().delta,0,'f',1));
        } else summary->setText(QString("Waiting for matching signal… Video %1 / Audio %2").arg(nv).arg(na));
        QString live=QString("LIVE audio | %1 | Track %2 | existing offset %3 ms\nVideo/audio pulses: %4/%5 | paired: %6")
            .arg(QString::fromUtf8(obs_source_get_name(target))).arg(mix+1).arg(double(original)/1e6,0,'f',1).arg(nv).arg(na).arg(qulonglong(r.pairs));
        if(r.hasEstimate())live+=QString("\nLatest pair: %1 ms | robust estimate: %2 ms | offset: %3 ms")
            .arg(r.events.back().delta,0,'f',2).arg(r.robustDelay,0,'f',2).arg(qlonglong(recommendedMs(original,r.robustDelay)));
        if(conflict)live+="\nSource routing or offset changed; restart required before applying.";
        label->setText(live);
        auto end=session.tick(now,r.pairs);
        if(end==AudioFinish::duration)finishReason="120-second measurement complete";
        else if(end==AudioFinish::signalEnded)finishReason="Reference signal stopped; result saved";
        else if(end==AudioFinish::noSignal)finishReason="No matching reference signal; check playback";
        return end;
    }
    QString completionMessage() const {return finishReason;}
    void stop(bool finished) {
        bool was=running.exchange(false);
        if(connected){obs_remove_raw_audio_callback(mix,audio,this);connected=false;}
        if(!was){restoreRoutes();return;}
        sources->setEnabled(!uiBusy);
        std::scoped_lock lock(audioMutex,videoMutex);
        auto r=pairPulses(v,a,2*frameMs+10);
        complete=finished;
        if(finishReason.isEmpty())finishReason="Measurement stopped; result saved";
        const bool sourceUnchanged=!conflict&&isolated()&&obs_source_get_sync_offset(target)==original;
        validated=r.valid&&sourceUnchanged&&!audioBad&&!videoBad&&!audioMissed.load()&&!videoMissed.load()&&!audioGaps&&!videoGaps;
        // A numeric estimate and its quality grade are separate. A trial is
        // explicitly confirmed by the user; never apply to a changed source.
        ready=r.canTrial()&&sourceUnchanged&&!audioBad&&!videoBad;
        restoreRoutes();if(conflict){ready=false;validated=false;}
        suggestion=r.hasEstimate()?recommendedMs(original,r.robustDelay):original/1000000LL;
        if(std::abs(suggestion)>950)ready=false;
        QString result=QString("A/V RESULT: %1 | source %2 | track %3\nVideo/audio pulses: %4/%5; pairs %6; unmatched V/A %7/%8")
            .arg(finished?"COMPLETE":"STOPPED").arg(QString::fromUtf8(obs_source_get_name(target))).arg(mix+1)
            .arg(qulonglong(v.size())).arg(qulonglong(a.size())).arg(qulonglong(r.pairs))
            .arg(qulonglong(r.missingAudio)).arg(qulonglong(r.missingVideo));
        if(r.pairs) result+=QString("\nAudio minus video: %1 ms | range %2 to %3 | drift %4 ms/min")
            .arg(r.robustDelay,0,'f',1).arg(r.minimum,0,'f',1).arg(r.maximum,0,'f',1).arg(r.drift,0,'f',2);
        result+=QString("\nExisting offset: %1 ms | audio/video probe misses: %2/%3 | timestamp gaps A/V: %4/%5")
            .arg(double(original)/1e6,0,'f',1).arg(audioMissed.load()).arg(videoMissed.load()).arg(audioGaps).arg(videoGaps);
        if(r.pairs) {
            result+=QString("\nRaw mean: %1 ms | median: %2 ms | estimate: %3")
                .arg(r.mean,0,'f',2).arg(r.median,0,'f',2)
                .arg(r.trimmedEachSide?QString("trimmed mean (%1 samples per tail, %2 retained)").arg(qulonglong(r.trimmedEachSide)).arg(qulonglong(r.pairs-2*r.trimmedEachSide)):QString("median (short measurement)"));
            result+=QString("\nP10 / P90: %1 / %2 ms | MAD: %3 ms")
                .arg(r.p10,0,'f',1).arg(r.p90,0,'f',1).arg(r.mad,0,'f',1);
            result+="\nPulse offsets (seconds from first pair : ms):";
            for(const auto &pair:r.events)result+=QString("\n%1 : %2").arg(pair.seconds,0,'f',3).arg(pair.delta,0,'f',2);
        }
        QStringList reasons;
        if(r.pairs<20)reasons<<"Fewer than 20 paired pulses (lower confidence, estimate still available)";
        if(r.missingAudio>2||r.missingVideo>2)reasons<<"More than two unmatched pulses in one stream";
        if(r.pairs&&r.maximum-r.minimum>2*frameMs+10)reasons<<QString("Delay spread %1 ms exceeds %2 ms limit").arg(r.maximum-r.minimum,0,'f',2).arg(2*frameMs+10,0,'f',2);
        if(std::abs(r.drift)>5)reasons<<QString("Measured drift %1 ms/min exceeds 5 ms/min limit").arg(r.drift,0,'f',2);
        if(audioMissed.load()||videoMissed.load())reasons<<"Analyzer callback misses";
        if(audioGaps||videoGaps)reasons<<"Media timestamp discontinuities";
        if(audioBad||videoBad)reasons<<"Invalid timestamps or overflow";
        if(conflict)reasons<<"Source routing or offset changed";
        if(!finished)reasons<<"User stopped measurement (partial result)";
        result+="\nEnd reason: "+finishReason;
        if(!reasons.isEmpty())result+="\nValidation: "+reasons.join("; ");
        if(audioBad||videoBad)result+="\nNon-monotonic timestamps or event buffer overflow.";
        if(conflict)result+="\nAudio routing or offset changed during measurement.";
        if(audioMissed.load()||videoMissed.load()||audioGaps||videoGaps)result+="\nProbe/timestamp continuity failed.";
        if(r.hasEstimate())result+=QString("\nCalculated absolute offset: %1 ms.").arg(qlonglong(suggestion));
        else result+="\nOffset: N/A (no paired pulses).";
        result+=validated?"\nQuality: passed.":"\nQuality: provisional; see warnings.";
        if(ready)result+="\nManual Apply available; re-test after applying.";
        else result+="\nApply unavailable: fewer than three pairs, invalid timestamps, source changed or offset outside supported range.";
        result+=QString("\nVideo resolution ~%1 ms/frame; tone window 5 ms. Player A/V bias unknown.").arg(frameMs,0,'f',2);
        result+="\n"+routeNote+" Original routing restored where unchanged.";
        if(r.hasEstimate()) {
            summary->setText(QString("Current offset: %1 ms\nMeasured delay: %2 ms\nRecommended offset: %3 ms\n%4 pairs · %5")
                .arg(double(original)/1e6,0,'f',0).arg(r.robustDelay,0,'f',1).arg(qlonglong(suggestion)).arg(qulonglong(r.pairs))
                .arg(validated?"Quality checks passed":"Provisional estimate"));
        } else if(v.empty())summary->setText("No video pulse detected.");
        else if(a.empty())summary->setText("No audio tone detected.");
        else summary->setText("No matching pulse detected.");
        apply->setText(validated?"Apply offset":"Apply trial offset");
        if(label)label->setText(result);if(apply)apply->setEnabled(ready&&!uiBusy);
    }
    void reset(){stop(false);ready=false;apply->setEnabled(false);summary->setText("Ready — start audio calibration.");label->setText("Audio details: not measured.");}
    QString report() const {return label?label->text():QString();}
    void shutdown(){stop(false);if(target){obs_source_release(target);target=nullptr;}}
};
}
