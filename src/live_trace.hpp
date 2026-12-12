// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "live_trace_core.hpp"
#include <QWidget>
#include <QPainter>
#include <QTimer>
#include <QVBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QDateTime>
#include <QStandardPaths>
#include <QDesktopServices>
#include <QUrl>
#include <QScrollArea>
#include <QString>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include <thread>
#include <chrono>
#include <mutex>
#include <deque>
#include <vector>
#include <atomic>
#include <util/platform.h>
namespace nuyox {
class LiveTrace {
    std::array<LiveQueue<16384>,laneCount> queues;
    std::array<LiveDelta,laneCount> deltas;
    std::array<std::deque<LivePoint>,laneCount> recent;
    std::mutex graphMutex;
    std::thread writer;
    std::atomic<bool> active{false},finish{false},error{false};
    uint64_t epoch=0;
    QString path;
    std::atomic<double> target{0};
    unsigned configured=0;
    static const char* name(unsigned lane){static const char *n[]={"selected_source","obs_tick","composition","stream_video","ingress_profiler"};return n[lane];}
    void consume(std::ofstream &file) {
        std::array<std::vector<LivePoint>,laneCount> points;
        for(unsigned i=0;i<laneCount;++i){
            LiveEvent e;
            while(queues[i].pop(e)){
                auto p=deltas[i].push(e);points[i].push_back(p);
                file<<name(i)<<','<<e.now<<','<<e.media<<','<<double(e.now-epoch)/1e6<<',';
                if(p.arrivalValid)file<<p.arrival;file<<',';
                if(p.mediaValid)file<<p.media;file<<','<<queues[i].dropped()<<','<<e.engine<<','<<e.generation<<',';
                if(p.phaseValid)file<<p.phase;file<<',';if(p.errorValid)file<<p.error;
                file<<','<<e.a<<','<<e.b<<','<<e.c<<','<<e.d<<'\n';
                if(i==4){points[i].back().media=e.a>0?1000.0/e.a:0;points[i].back().mediaValid=e.a>0;points[i].back().arrival=e.c;points[i].back().arrivalValid=e.c>0;}
            }
        }
        if(!file)error=true;
        std::lock_guard<std::mutex> guard(graphMutex);
        auto now=os_gettime_ns();auto cutoff=now>12000000000ULL?now-12000000000ULL:0;
        for(unsigned i=0;i<laneCount;++i){
            for(const auto &p:points[i])recent[i].push_back(p);
            while(!recent[i].empty()&&recent[i].front().now<cutoff)recent[i].pop_front();
        }
    }
public:
    ~LiveTrace(){stop();}
    bool start(double targetMs,unsigned declared){
        stop();for(auto &q:queues)q.reset();deltas={};
        {std::lock_guard<std::mutex> guard(graphMutex);for(auto &r:recent)r.clear();}
        epoch=os_gettime_ns();target=targetMs;configured=declared;error=false;finish=false;
        auto dir=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/NuyoXCaptureAnalyzer/logs";
        if(!QDir().mkpath(dir)){error=true;path.clear();return false;}
        path=dir+"/live-"+QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz")+".csv";
        auto nativePath=std::filesystem::path(path.toStdWString());
        std::ofstream file(nativePath,std::ios::out|std::ios::trunc);
        if(!file){error=true;return false;}
        file<<"stream,monotonic_ns,media_timestamp_ns,elapsed_ms,callback_interval_ms,media_interval_ms,queue_drops,obs_tick_ns,generation,relative_phase_ms,selection_error_ms,a,b,c,d\n";
        file<<std::fixed<<std::setprecision(4);
        active=true;
        writer=std::thread([this,f=std::move(file),dir,basePath=path]()mutable{
            unsigned part=0;
            auto prune=[&]{auto files=QDir(dir).entryInfoList(QStringList()<<"live-*.csv",QDir::Files,QDir::Time);for(int i=12;i<files.size();++i)QFile::remove(files[i].absoluteFilePath());};
            prune();
            auto flushAt=std::chrono::steady_clock::now();
            while(!finish){
                consume(f);
                if(std::chrono::steady_clock::now()-flushAt>=std::chrono::seconds(1)){f.flush();if(!f)error=true;
                    if(f.tellp()>=std::streampos(32*1024*1024)){
                        f.close();auto next=basePath.chopped(4)+"-"+QString::number(++part)+".csv";
                        f.open(std::filesystem::path(next.toStdWString()),std::ios::out|std::ios::trunc);
                        f<<"stream,monotonic_ns,media_timestamp_ns,elapsed_ms,callback_interval_ms,media_interval_ms,queue_drops,obs_tick_ns,generation,relative_phase_ms,selection_error_ms,a,b,c,d\n";
                        f<<std::fixed<<std::setprecision(4);prune();
                    }
                    flushAt=std::chrono::steady_clock::now();}
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            consume(f);f.flush();if(!f)error=true;
        });
        return true;
    }
    // Caller must quiesce/unregister all producers before stop().
    void stop(){active=false;finish=true;if(writer.joinable())writer.join();}
    void event(LiveLane lane,LiveEvent e){if(active.load(std::memory_order_relaxed))queues[unsigned(lane)].push(e);}
    void setTarget(double ms){target=ms;}
    std::atomic<bool> streamActive{false};
    bool running()const{return active.load();}
    bool failed()const{return error.load();}
    QString filePath()const{return path;}
    double targetMs()const{return target;}
    unsigned declaredFps()const{return configured;}
    uint64_t startNs()const{return epoch;}
    uint64_t drops()const{uint64_t n=0;for(auto &q:queues)n+=q.dropped();return n;}
    std::array<std::deque<LivePoint>,laneCount> snapshot(){
        std::lock_guard<std::mutex> guard(graphMutex);return recent;
    }
    void reset(){stop();{std::lock_guard<std::mutex> guard(graphMutex);for(auto &r:recent)r.clear();}epoch=0;target=0;path.clear();error=false;for(auto &q:queues)q.reset();}
};
class LiveGraph final:public QWidget {
    LiveTrace &trace; QTimer timer;
    static double value(const LivePoint &p,int f){
        if(f==0)return p.mediaValid?p.media:NAN;
        if(f==1)return p.arrivalValid?p.arrival:NAN;
        if(f==2)return p.errorValid?p.error:NAN;
        return p.phaseValid?p.phase:NAN;
    }
public:
    explicit LiveGraph(LiveTrace&t,QWidget*parent=nullptr):QWidget(parent),trace(t){
        setMinimumHeight(650);setMinimumWidth(320);timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer,&QTimer::timeout,this,[this]{if(isVisible())update();});timer.start(16);
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        auto fg=palette().color(QPalette::Text);p.fillRect(rect(),palette().color(QPalette::Base));
        auto s=trace.snapshot();auto now=os_gettime_ns();double target=trace.targetMs();if(target<=0)target=16.667;
        struct Spec{unsigned lane;int field;QString title;QColor color;};
        const Spec specs[]={
            {4,0,"CAPTURE | ingress mean (OBS profiler)",QColor("#65d6a3")},
            {0,0,"CAPTURE TO LIVE | selected source interval",QColor("#55c9ef")},
            {0,2,"LIVE | selection error (source delta - tick delta)",QColor("#eab865")},
            {0,3,"LIVE | relative source / engine phase",QColor("#b49afc")},
            {1,1,"LIVE | engine tick / composition",QColor("#55c9ef")},
            {3,0,trace.streamActive?"STREAM | video packet DTS / arrival":"STREAM | offline",QColor("#eab865")}
        };
        int h=std::max(100,(height()-24)/6);
        for(int row=0;row<6;++row){
            const auto &spec=specs[row];int y=3+row*h;
            double lo=row==2?-target*2:row==3?-target*4:0,hi=row==2?target*2:row==3?target*4:std::max(40.,target*3);
            QRectF r(45,y+34,std::max(1,width()-55),h-43);
            p.setPen(fg);p.drawText(QRectF(8,y,width()-16,20),Qt::AlignLeft|Qt::AlignVCenter,spec.title);
            QColor grid=fg;grid.setAlpha(40);p.setPen(grid);
            for(int j=0;j<=5;++j){double x=r.left()+r.width()*j/5;p.drawLine(QPointF(x,r.top()),QPointF(x,r.bottom()));}
            for(int j=0;j<=2;++j){double yy=r.bottom()-r.height()*j/2;p.drawLine(QPointF(r.left(),yy),QPointF(r.right(),yy));p.setPen(fg);p.drawText(QRectF(0,yy-8,40,16),Qt::AlignRight|Qt::AlignVCenter,QString::number(lo+(hi-lo)*j/2,'f',0));p.setPen(grid);}
            if(row>=1&&row<=4){double ref=row==2||row==3?0:target;double yy=r.bottom()-r.height()*(ref-lo)/(hi-lo);QPen pen(QColor(130,145,155,160));pen.setStyle(Qt::DashLine);p.setPen(pen);p.drawLine(QPointF(r.left(),yy),QPointF(r.right(),yy));}
            auto draw=[&](unsigned lane,int field,QColor col){
                bool have=false;QPointF prev;uint64_t last=0;double latest=NAN;unsigned count=0,anomalies=0;
                for(auto &q:s[lane]){
                    if(q.now>now||now-q.now>10000000000ULL)continue;
                    double v=value(q,field);if(!std::isfinite(v)){have=false;continue;}
                    QPointF xy(r.right()-r.width()*double(now-q.now)/1e10,r.bottom()-r.height()*(std::clamp(v,lo,hi)-lo)/(hi-lo));
                    bool anomaly=(row==1&&std::abs(v-target)>std::max(1.,target*.2))||(row==2&&std::abs(v)>2.);
                    QPen pen(anomaly?QColor("#ff994f"):col);pen.setWidthF(1.3);p.setPen(pen);
                    if(have&&q.now>last&&q.now-last<500000000ULL)p.drawLine(prev,xy);else p.drawPoint(xy);
                    if(v>hi||v<lo)p.drawLine(xy,xy+QPointF(0,v>hi?4:-4));
                    prev=xy;last=q.now;have=true;latest=v;++count;if(anomaly)++anomalies;
                }
                return count&&now-last<1500000000ULL?QString("%1 ms | %2/%3 flagged").arg(latest,0,'f',2).arg(anomalies).arg(count):QString("No current data");
            };
            p.save();p.setClipRect(r.adjusted(-1,-1,1,1));
            auto label=draw(spec.lane,spec.field,spec.color);
            if(row==0)draw(4,1,QColor("#eab865"));
            if(row==4)draw(2,1,QColor("#65d6a3"));
            if(row==5&&trace.streamActive)draw(3,1,QColor("#65d6a3"));
            p.restore();p.setPen(fg);p.drawText(QRectF(8,y+18,width()-16,16),Qt::AlignLeft|Qt::AlignVCenter,label);
        }
        p.setPen(fg);p.drawText(QRectF(45,height()-17,width()-55,16),Qt::AlignLeft,"-10 s");p.drawText(QRectF(45,height()-17,width()-55,16),Qt::AlignRight,"Now");
    }
};
}
