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
    double target=0;
    unsigned configured=0;
    static const char* name(unsigned lane){return lane==0?"selected_source":lane==1?"obs_tick":"raw_output";}
    void consume(std::ofstream &file) {
        std::array<std::vector<LivePoint>,laneCount> points;
        for(unsigned i=0;i<laneCount;++i){
            LiveEvent e;
            while(queues[i].pop(e)){
                auto p=deltas[i].push(e);points[i].push_back(p);
                file<<name(i)<<','<<e.now<<','<<e.media<<','<<double(e.now-epoch)/1e6<<',';
                if(p.arrivalValid)file<<p.arrival;file<<',';
                if(p.mediaValid)file<<p.media;file<<','<<queues[i].dropped()<<'\n';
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
        file<<"stream,monotonic_ns,media_timestamp_ns,elapsed_ms,callback_interval_ms,media_interval_ms,queue_drops\n";
        file<<std::fixed<<std::setprecision(4);
        active=true;
        writer=std::thread([this,f=std::move(file)]()mutable{
            auto flushAt=std::chrono::steady_clock::now();
            while(!finish){
                consume(f);
                if(std::chrono::steady_clock::now()-flushAt>=std::chrono::seconds(1)){f.flush();if(!f)error=true;flushAt=std::chrono::steady_clock::now();}
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            consume(f);f.flush();if(!f)error=true;
        });
        return true;
    }
    // Caller must quiesce/unregister all producers before stop().
    void stop(){active=false;finish=true;if(writer.joinable())writer.join();}
    void event(LiveLane lane,uint64_t now,uint64_t media){
        if(active.load(std::memory_order_relaxed))queues[unsigned(lane)].push({now,media});
    }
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
    LiveTrace &trace;
    QTimer timer;
    uint64_t frozen=0;
public:
    explicit LiveGraph(LiveTrace &t,QWidget *parent=nullptr):QWidget(parent),trace(t){
        setMinimumHeight(440);setMinimumWidth(260);
        timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer,&QTimer::timeout,this,[this]{
            if(trace.running()){frozen=os_gettime_ns();if(isVisible())update();}
            else if(isVisible()&&frozen){update();timer.stop();}
        });
        timer.start(16);
    }
    void resume(){frozen=os_gettime_ns();if(!timer.isActive())timer.start(16);update();}
    void clear(){frozen=0;update();}
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        QColor fg=palette().color(QPalette::Text),bg=palette().color(QPalette::Base);
        p.fillRect(rect(),bg);auto points=trace.snapshot();
        uint64_t now=trace.running()?os_gettime_ns():frozen;
        if(!now)now=os_gettime_ns();
        const double expected=trace.targetMs();
        const double ymax=std::max(40.0,expected*3.0);
        const int left=43,right=width()-10,top=23;
        int rowH=std::max(66,(height()-38)/5);
        struct Spec{unsigned lane;bool media;const char *title;QColor color;};
        const Spec specs[]={{0,true,"Selected source · timestamp interval",QColor("#53c7e8")},{0,false,"Selected source · callback interval",QColor("#64d2a0")},{1,false,"OBS engine tick · wall-clock interval",QColor("#b39cff")},{2,true,"Raw output · timestamp interval",QColor("#e9be63")},{2,false,"Raw output · callback interval",QColor("#ef8f8f")}};
        for(int row=0;row<5;++row){
            auto &s=specs[row];int y=top+row*rowH;
            QRectF area(left,y+17,std::max(1,right-left),rowH-25);
            p.setPen(fg);p.drawText(QRectF(8,y-4,width()-16,18),Qt::AlignLeft|Qt::AlignVCenter,s.title);
            QColor grid=fg;grid.setAlpha(35);p.setPen(grid);
            for(int j=0;j<=5;++j){double x=area.left()+area.width()*j/5;p.drawLine(QPointF(x,area.top()),QPointF(x,area.bottom()));}
            for(int j=0;j<=2;++j){double yy=area.bottom()-area.height()*j/2;p.drawLine(QPointF(area.left(),yy),QPointF(area.right(),yy));p.setPen(fg);p.drawText(QRectF(0,yy-8,left-5,16),Qt::AlignRight|Qt::AlignVCenter,QString::number(ymax*j/2,'f',0));p.setPen(grid);}
            if(expected>0){QPen pen(fg);pen.setStyle(Qt::DashLine);pen.setColor(QColor(130,145,155,150));p.setPen(pen);double yy=area.bottom()-area.height()*expected/ymax;p.drawLine(QPointF(area.left(),yy),QPointF(area.right(),yy));}
            p.save();p.setClipRect(area.adjusted(-1,-1,1,1));
            bool have=false;QPointF prev;uint64_t prevNs=0;double last=0;size_t n=0;double maxValue=0;
            for(auto &q:points[s.lane]){
                if(q.now>now||now-q.now>10000000000ULL)continue;
                bool valid=s.media?q.mediaValid:q.arrivalValid;if(!valid){have=false;continue;}
                double v=s.media?q.media:q.arrival;
                QPointF xy(area.right()-area.width()*double(now-q.now)/1e10,area.bottom()-area.height()*std::min(v,ymax)/ymax);
                QPen pen((expected>0&&std::abs(v-expected)>std::max(2.0,expected*.25))?QColor("#ff9e45"):s.color);pen.setWidthF(1.2);p.setPen(pen);
                if(have&&q.now-prevNs<500000000ULL)p.drawLine(prev,xy);else p.drawPoint(xy);
                prev=xy;prevNs=q.now;have=true;last=v;maxValue=std::max(maxValue,v);++n;
            }
            p.restore();p.setPen(fg);
            QString note=n?QString("%1 ms · max %2").arg(last,0,'f',2).arg(maxValue,0,'f',2):QString("No observations");
            p.drawText(QRectF(8,y-4,width()-16,18),Qt::AlignRight|Qt::AlignVCenter,note);
        }
        p.setPen(fg);p.drawText(QRectF(left,height()-18,right-left,16),Qt::AlignLeft,"-10 s");p.drawText(QRectF(left,height()-18,right-left,16),Qt::AlignRight,"Now");
    }
};
}
