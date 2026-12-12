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
#include <mutex>
#include <atomic>
#include "audio_sync.hpp"

namespace nuyox {
class AudioPanel {
    QComboBox *sources=nullptr,*tracks=nullptr;
    QLabel *label=nullptr;
    QPushButton *apply=nullptr;
    QWidget *parent=nullptr;
    obs_source_t *target=nullptr;
    size_t mix=0;
    int64_t original=0,suggestion=0;
    bool connected=false,conflict=false,ready=false,complete=false;
    std::atomic<bool> running{false};
    std::mutex mutex;
    std::atomic<unsigned> missed{0};
    uint64_t from=0,until=0,lastAudio=0;
    bool bright=false,bad=false;
    ToneDetector tone;
    std::vector<uint64_t> v,a;
    double frameMs=0;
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
        if(!target||!obs_source_active(target)||obs_source_muted(target)
           || !(obs_source_get_audio_mixers(target)&(1u<<mix))) return false;
        Check c{target,1u<<mix}; obs_enum_sources(other,&c); return !c.conflict;
    }
    static void audio(void *ctx,size_t,audio_data *data) {
        auto &s=*static_cast<AudioPanel*>(ctx);
        if(!s.running||!data||!data->data[0]) return;
        auto now=os_gettime_ns();
        std::unique_lock<std::mutex> lock(s.mutex,std::try_to_lock);
        if(!lock) { ++s.missed; return; }
        if(!s.running||now<s.from||now>=s.until) return;
        if(s.lastAudio&&data->timestamp<=s.lastAudio) { s.bad=true; return; }
        s.lastAudio=data->timestamp;
        auto *pcm=reinterpret_cast<const float*>(data->data[0]);
        for(unsigned i=0;i<data->frames;++i) {
            uint64_t event=0;
            if(s.tone.sample(pcm[i],data->timestamp+uint64_t(i)*1000000000ULL/48000,event)) {
                if(s.a.size()<256) s.a.push_back(event); else s.bad=true;
            }
        }
    }
public:
    void attach(QWidget *w,QVBoxLayout *layout) {
        parent=w;
        layout->addWidget(new QLabel("Audio Sync Calibration (separate reference clip)"));
        sources=new QComboBox; tracks=new QComboBox;
        for(int i=1;i<=6;++i) tracks->addItem(QString("OBS audio track %1").arg(i));
        layout->addWidget(sources);layout->addWidget(tracks);
        auto *reload=new QPushButton("Refresh audio sources");layout->addWidget(reload);
        QObject::connect(reload,&QPushButton::clicked,w,[this]{ refreshSources(); });
        label=new QLabel("Choose Line-In or HDMI source and an isolated track.");label->setWordWrap(true);layout->addWidget(label);
        apply=new QPushButton("Apply recommended OBS sync offset");apply->setEnabled(false);layout->addWidget(apply);
        QObject::connect(apply,&QPushButton::clicked,w,[this]{
            if(!ready||running||!isolated()||obs_source_get_sync_offset(target)!=original
               ||obs_frontend_streaming_active()||obs_frontend_recording_active()) return;
            if(QMessageBox::question(parent,"Apply offset",
                QString("Set %1 to %2 ms? Re-test to verify.").arg(QString::fromUtf8(obs_source_get_name(target))).arg(qlonglong(suggestion)))!=QMessageBox::Yes) return;
            obs_source_set_sync_offset(target,suggestion*1000000LL);
            ready=false;apply->setEnabled(false);
            label->setText(QString("Applied %1 ms (previous %2 ms). Run calibration again to verify.")
                .arg(qlonglong(suggestion)).arg(double(original)/1e6,0,'f',1));
        });
        refreshSources();
    }
    void refreshSources() {
        auto old=sources->currentText();sources->clear();obs_enum_sources(list,sources);
        int i=sources->findText(old);if(i>=0)sources->setCurrentIndex(i);
    }
    bool begin(uint64_t warm,uint64_t end,double interval) {
        stop(false); if(target) {obs_source_release(target);target=nullptr;}
        ready=false;complete=false;apply->setEnabled(false);
        target=obs_get_source_by_name(sources->currentText().toUtf8().constData());
        mix=size_t(tracks->currentIndex());
        if(!isolated()||obs_frontend_streaming_active()||obs_frontend_recording_active()) {
            label->setText("Blocked: selected source must be active, unmuted and alone on selected track; stop recording/streaming.");
            return false;
        }
        original=obs_source_get_sync_offset(target);
        {std::lock_guard<std::mutex> lock(mutex);v.clear();a.clear();tone={};bright=bad=false;lastAudio=0;
         from=warm;until=end;frameMs=interval;missed=0;conflict=false;}
        audio_convert_info c{};c.samples_per_sec=48000;c.format=AUDIO_FORMAT_FLOAT_PLANAR;c.speakers=SPEAKERS_MONO;
        obs_add_raw_audio_callback(mix,&c,audio,this);connected=true;running=true;
        label->setText(QString("Measuring %1 on track %2; current offset %3 ms.")
            .arg(QString::fromUtf8(obs_source_get_name(target))).arg(mix+1).arg(double(original)/1e6,0,'f',1));
        return true;
    }
    void video(uint64_t now,uint64_t ts,const uint8_t *plane,uint32_t stride) {
        if(!running||!plane||stride<160) return;
        std::unique_lock<std::mutex> lock(mutex,std::try_to_lock);
        if(!lock) {++missed;return;}
        if(!running||now<from||now>=until) return;
        unsigned sum=0;
        for(unsigned y=40;y<50;++y)for(unsigned x=74;x<86;++x)sum+=plane[y*stride+x];
        bool on=sum/120>150;
        if(on&&!bright) {if(v.size()<256)v.push_back(ts);else bad=true;}
        bright=on;
    }
    void tick() {
        if(!running) return;
        if(!isolated()||obs_source_get_sync_offset(target)!=original) conflict=true;
        size_t nv,na; {std::lock_guard<std::mutex> lock(mutex);nv=v.size();na=a.size();}
        label->setText(QString("Measuring %1 | Track %2 | video pulses %3 | audio pulses %4")
            .arg(QString::fromUtf8(obs_source_get_name(target))).arg(mix+1).arg(qulonglong(nv)).arg(qulonglong(na)));
    }
    void stop(bool finished) {
        bool was=running.exchange(false);
        if(connected){obs_remove_raw_audio_callback(mix,audio,this);connected=false;}
        if(!was) return;
        std::lock_guard<std::mutex> lock(mutex);
        auto r=pairPulses(v,a,2*frameMs+10);
        complete=finished;ready=finished&&r.valid&&!bad&&!conflict&&!missed.load()&&isolated()
              &&obs_source_get_sync_offset(target)==original;
        suggestion=recommendedMs(original,r.median);
        if(std::abs(suggestion)>950)ready=false;
        QString result=QString("A/V RESULT: %1 | source %2 | track %3\nVideo/audio pulses: %4/%5; pairs %6; unmatched V/A %7/%8")
            .arg(finished?"COMPLETE":"STOPPED").arg(QString::fromUtf8(obs_source_get_name(target))).arg(mix+1)
            .arg(qulonglong(v.size())).arg(qulonglong(a.size())).arg(qulonglong(r.pairs))
            .arg(qulonglong(r.missingAudio)).arg(qulonglong(r.missingVideo));
        if(r.pairs) result+=QString("\nAudio minus video: %1 ms | range %2 to %3 | drift %4 ms/min")
            .arg(r.median,0,'f',1).arg(r.minimum,0,'f',1).arg(r.maximum,0,'f',1).arg(r.drift,0,'f',2);
        result+=QString("\nExisting offset: %1 ms | missed probes: %2").arg(double(original)/1e6,0,'f',1).arg(missed.load());
        if(ready) result+=QString("\nSuggested absolute offset: %1 ms. Verify after apply.").arg(qlonglong(suggestion));
        else result+="\nNo recommendation: incomplete, unstable or contaminated measurement.";
        result+=QString("\nVideo resolution ~%1 ms/frame; tone window 5 ms. Player A/V bias unknown.").arg(frameMs,0,'f',2);
        if(label)label->setText(result);if(apply)apply->setEnabled(ready);
    }
    QString report() const {return label?label->text():QString();}
    void shutdown(){stop(false);if(target){obs_source_release(target);target=nullptr;}}
};
}
