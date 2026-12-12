// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "live_trace_core.hpp"
#include <QWidget>
#include <QPainter>
#include <QResizeEvent>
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
#include <sstream>
#include <locale>
#include <memory>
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
    struct SessionCommand { bool recording=false,on=false; uint64_t at=0; QString stamp; double targetMs=0; };
    struct SessionFile {
        bool recording=false; uint64_t begin=0,end=0;
        std::ofstream file;
    };
    std::mutex sessionMutex;
    std::vector<SessionCommand> sessionCommands;
    std::array<bool,2> sessionRequested{};
    std::vector<std::unique_ptr<SessionFile>> sessions; // writer thread only
    unsigned sessionSerial=0;
    static constexpr const char *csvHeader="stream,monotonic_ns,media_timestamp_ns,elapsed_ms,callback_interval_ms,media_interval_ms,queue_drops,obs_tick_ns,generation,relative_phase_ms,selection_error_ms,a,b,c,d";
    std::string row(const char *lane,const LiveEvent &e,const LivePoint &p,uint64_t drops){
        std::ostringstream f;f.imbue(std::locale::classic());f<<std::fixed<<std::setprecision(4);
        f<<lane<<','<<e.now<<','<<e.media<<','<<double(e.now>=epoch?e.now-epoch:0)/1e6<<',';
        if(p.arrivalValid)f<<p.arrival;f<<',';
        if(p.mediaValid)f<<p.media;f<<','<<drops<<','<<e.engine<<','<<e.generation<<',';
        if(p.phaseValid)f<<p.phase;f<<',';if(p.errorValid)f<<p.error;
        f<<','<<e.a<<','<<e.b<<','<<e.c<<','<<e.d;return f.str();
    }
    void boundary(SessionFile &s,const char *label,uint64_t at,double targetMs=0){
        LiveEvent e{};e.now=at;e.a=targetMs;
        s.file<<row(label,e,{},drops())<<','<<double(at>=s.begin?at-s.begin:0)/1e6<<'\n';
        if(!s.file)error=true;
    }
    void processSessionCommands(){
        std::vector<SessionCommand> cmds;
        {std::lock_guard<std::mutex> lock(sessionMutex);cmds.swap(sessionCommands);}
        for(auto &cmd:cmds){
            if(cmd.on){
                auto s=std::make_unique<SessionFile>();s->recording=cmd.recording;s->begin=cmd.at;
                auto folder=QFileInfo(path).absolutePath()+"/"+(cmd.recording?"recording":"stream");
                if(!QDir().mkpath(folder)){error=true;continue;}
                auto filename=folder+"/"+(cmd.recording?"recording-":"stream-")+cmd.stamp+"-"+QString::number(++sessionSerial)+".csv";
                s->file.open(std::filesystem::path(filename.toStdWString()),std::ios::out|std::ios::trunc);
                if(!s->file){error=true;continue;}
                s->file.imbue(std::locale::classic());s->file<<csvHeader<<",session_elapsed_ms\n"<<std::fixed<<std::setprecision(4);
                boundary(*s,"session_start",cmd.at,cmd.targetMs);sessions.push_back(std::move(s));
            }else{
                for(auto &s:sessions)if(s->recording==cmd.recording&&!s->end)s->end=cmd.at;
            }
        }
    }
    void writeSessions(unsigned lane,uint64_t now,const std::string &line){
        for(auto &s:sessions){
            if(now<s->begin||(s->end&&now>s->end))continue;
            if((lane==3&&s->recording)||(lane==5&&!s->recording))continue;
            s->file<<line<<','<<double(now-s->begin)/1e6<<'\n';if(!s->file)error=true;
        }
    }
    void finishSessions(bool all=false){
        auto now=os_gettime_ns();
        for(auto it=sessions.begin();it!=sessions.end();){
            auto &s=**it;
            if(all||(s.end&&now>=s.end&&now-s.end>=1000000000ULL)){
                boundary(s,"session_end",s.end?s.end:now);s.file.flush();if(!s.file)error=true;
                it=sessions.erase(it);
            }else ++it;
        }
    }
    void flushSessions(){for(auto &s:sessions){s->file.flush();if(!s->file)error=true;}}

    static const char* name(unsigned lane){static const char *n[]={"selected_source","obs_tick","composition","stream_video","ingress_profiler","recording_video"};return n[lane];}
    void consume(std::ofstream &file) {
        std::array<std::vector<LivePoint>,laneCount> points;
        struct Pending {unsigned lane;uint64_t now;std::string line;};std::vector<Pending> pending;
        for(unsigned i=0;i<laneCount;++i){
            LiveEvent e;
            while(queues[i].pop(e)){
                auto p=deltas[i].push(e);if(i==2&&e.a>=0)p.aux=e.a;if(i==3||i==5){p.aux=e.c;p.aux2=e.d;}points[i].push_back(p);
                auto line=row(name(i),e,p,queues[i].dropped());file<<line<<'\n';
                pending.push_back({i,e.now,std::move(line)});
                if(i==4){points[i].back().media=e.a>0?1000.0/e.a:0;points[i].back().mediaValid=e.a>0;points[i].back().arrival=e.c;points[i].back().arrivalValid=e.c>0;}
            }
        }
        processSessionCommands();
        std::sort(pending.begin(),pending.end(),[](const Pending &a,const Pending &b){return a.now<b.now;});
        for(auto &e:pending)writeSessions(e.lane,e.now,e.line);
        finishSessions();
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
        {std::lock_guard<std::mutex> lock(sessionMutex);sessionCommands.clear();sessionRequested={};}
        sessions.clear();sessionSerial=0;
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
                    flushSessions();
                    if(f.tellp()>=std::streampos(32*1024*1024)){
                        f.close();auto next=basePath.chopped(4)+"-"+QString::number(++part)+".csv";
                        f.open(std::filesystem::path(next.toStdWString()),std::ios::out|std::ios::trunc);
                        f<<"stream,monotonic_ns,media_timestamp_ns,elapsed_ms,callback_interval_ms,media_interval_ms,queue_drops,obs_tick_ns,generation,relative_phase_ms,selection_error_ms,a,b,c,d\n";
                        f<<std::fixed<<std::setprecision(4);prune();
                    }
                    flushAt=std::chrono::steady_clock::now();}
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            consume(f);finishSessions(true);f.flush();if(!f)error=true;
        });
        return true;
    }
    // Caller must quiesce/unregister all producers before stop().
    void stop(){active=false;finish=true;if(writer.joinable())writer.join();}
    void event(LiveLane lane,LiveEvent e){if(active.load(std::memory_order_relaxed))queues[unsigned(lane)].push(e);}
    void setSession(bool recording,bool on){
        if(!active.load())return;
        std::lock_guard<std::mutex> lock(sessionMutex);
        auto &state=sessionRequested[recording?0:1];if(state==on)return;state=on;
        sessionCommands.push_back({recording,on,os_gettime_ns(),QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz'Z'"),target.load()});
    }
    void setTarget(double ms){target=ms;}
    std::atomic<bool> streamActive{false},recordingActive{false};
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
        if(f==3)return p.phaseValid?p.phase:NAN;
        double v=f==4?p.aux:p.aux2;return v>=0?v:NAN;
    }
public:
    explicit LiveGraph(LiveTrace&t,QWidget*parent=nullptr):QWidget(parent),trace(t){
        setMinimumWidth(310);setMinimumHeight(1360);timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer,&QTimer::timeout,this,[this]{if(isVisible())update();});timer.start(16);
    }
protected:
    void resizeEvent(QResizeEvent *e)override{
        QWidget::resizeEvent(e);int min=e->size().width()>=650?1320:2560;
        if(minimumHeight()!=min)setMinimumHeight(min);
    }
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        auto fg=palette().color(QPalette::Text),bg=palette().color(QPalette::Base),muted=palette().color(QPalette::Mid);
        p.fillRect(rect(),palette().color(QPalette::Window));
        auto s=trace.snapshot();auto now=os_gettime_ns();double target=trace.targetMs();if(target<=0)target=16.667;
        const QColor cyan("#55c9ef"),green("#65d6a3"),gold("#eab865"),purple("#b49afc");
        struct Spec{unsigned lane;int field;const char* title;const char* legend;QColor color;int other,otherField;QColor otherColor;};
        const Spec specs[]={
            {4,0,"Input frame interval","Mean / rolling maximum",green,4,1,gold},
            {0,0,"Selected frame interval","Source timestamp / OBS target",cyan,-1,0,green},
            {0,2,"Selection error","Source delta minus engine delta",gold,-1,0,green},
            {0,3,"Relative clock drift","Relative to segment start",purple,-1,0,green},
            {1,1,"Engine tick interval","Actual callback / target",cyan,-1,0,green},
            {2,1,"Composition interval","Render callback / target",green,-1,0,green},
            {2,4,"Tick to composition","CPU elapsed time, not GPU time",purple,-1,0,green},
            {1,0,"Engine clock interval","Scheduled tick timestamp",cyan,-1,0,green},
            {5,0,"Video packet interval","DTS / callback",gold,5,1,green},
            {5,5,"Output pipeline delay","Composition to interleave / encode request",purple,5,4,cyan},
            {3,0,"Video packet interval","DTS / callback",gold,3,1,green},
            {3,5,"Output pipeline delay","Composition to interleave / encode request",purple,3,4,cyan}
        };
        QFont small=font();small.setPointSizeF(std::max(9.,font().pointSizeF()));QFont title=small;title.setPointSizeF(small.pointSizeF()+2);title.setBold(true);
        QFont metric=title;metric.setPointSizeF(title.pointSizeF()+3);
        auto txt=[&](QRectF a,QString str,QFont f,QColor col,int align=Qt::AlignLeft|Qt::AlignVCenter){p.setFont(f);p.setPen(col);p.drawText(a,align,p.fontMetrics().elidedText(str,Qt::ElideRight,int(a.width())));};
        int cols=width()>=650?2:1, gap=8,cw=(width()-(cols+1)*gap)/cols,ch=190;
        int y=gap;
        const int starts[]={0,2,8,10},counts[]={2,6,2,2};
        const char* groups[]={"CAPTURE  /  Shared input","LIVE  /  OBS engine","RECORDING","STREAM"};
        for(int group=0;group<4;++group){
            bool enabled=group<2||(group==2?trace.recordingActive.load():trace.streamActive.load());
            txt(QRectF(gap,y,width()-2*gap,25),QString(groups[group])+(group>=2?(enabled?"  ·  Active":"  ·  Offline"):""),title,fg);y+=30;
            for(int j=0;j<counts[group];++j){
                int i=starts[group]+j,x=gap+(j%cols)*(cw+gap),cy=y+(j/cols)*(ch+gap);
                auto &spec=specs[i];QRectF card(x,cy,cw,ch);p.setPen(QPen(muted,1));p.setBrush(bg);p.drawRoundedRect(card,8,8);p.setBrush(Qt::NoBrush);
                txt(QRectF(x+12,cy+7,cw-24,26),spec.title,title,fg);
                double lo=i==2?-target:i==3?-2.:0,hi=i==2?target:i==3?2.:i==0?20.:i==6?std::max(10.,target):std::max(35.,target*2.5);
                if(i==3||i==9||i==11){for(auto &q:s[spec.lane])if(q.now<=now&&now-q.now<=10000000000ULL){auto v=value(q,spec.field);if(std::isfinite(v))hi=std::max(hi,std::ceil(std::abs(v)));}if(i==3)lo=-hi;}
                QRectF r(x+45,cy+65,std::max(1,cw-58),ch-105);
                QColor grid=fg;grid.setAlpha(35);
                for(int k=0;k<=5;++k){double xx=r.left()+r.width()*k/5;p.setPen(grid);p.drawLine(QPointF(xx,r.top()),QPointF(xx,r.bottom()));}
                for(int k=0;k<=2;++k){double yy=r.bottom()-r.height()*k/2;p.setPen(grid);p.drawLine(QPointF(r.left(),yy),QPointF(r.right(),yy));txt(QRectF(x+3,yy-8,38,16),QString::number(lo+(hi-lo)*k/2,'f',i==3?1:0),small,fg,Qt::AlignRight|Qt::AlignVCenter);}
                if(i==1||i==2||i==3||i==4||i==5||i==7){double ref=i==2||i==3?0:target;double yy=r.bottom()-r.height()*(ref-lo)/(hi-lo);QPen pen(muted);pen.setStyle(Qt::DashLine);p.setPen(pen);p.drawLine(QPointF(r.left(),yy),QPointF(r.right(),yy));}
                auto draw=[&](unsigned lane,int field,QColor col){
                    bool have=false;QPointF prev;uint64_t last=0,gen=0;double latest=NAN;unsigned flagged=0;
                    for(auto &q:s[lane]){
                        if(q.now>now||now-q.now>10000000000ULL)continue;
                        if(last&&q.generation!=gen)have=false;
                        double v=value(q,field);if(!std::isfinite(v)){have=false;continue;}
                        QPointF xy(r.right()-r.width()*double(now-q.now)/1e10,r.bottom()-r.height()*(std::clamp(v,lo,hi)-lo)/(hi-lo));
                        bool anomaly=(i==1&&std::abs(v-target)>std::max(1.,target*.2))||(i==2&&std::abs(v)>2.);
                        QPen pen(anomaly?QColor("#ff9950"):col);pen.setWidthF(1.5);p.setPen(pen);
                        if(have&&q.now>last&&q.now-last<500000000ULL)p.drawLine(prev,xy);else p.drawPoint(xy);
                        if(v>hi||v<lo)p.drawLine(xy,xy+QPointF(0,v>hi?4:-4));prev=xy;last=q.now;gen=q.generation;have=true;latest=v;if(anomaly)++flagged;
                    }
                    if(!last||now-last>1500000000ULL)return QString("No current data");
                    QString label=QString::number(latest,'f',i==2||i==3?4:3)+" ms";if(i==1||i==2)label+=QString(" | %1 flags").arg(flagged);return label;
                };
                QString m="Offline";if(enabled){p.save();p.setClipRect(r.adjusted(-1,-1,1,1));m=draw(spec.lane,spec.field,spec.color);if(spec.other>=0)draw(unsigned(spec.other),spec.otherField,spec.otherColor);p.restore();}
                txt(QRectF(x+12,cy+32,cw-24,30),m,metric,enabled?fg:muted);
                txt(QRectF(x+45,r.bottom()+1,50,17),"-10 s",small,fg);
                txt(QRectF(r.right()-45,r.bottom()+1,45,17),"Now",small,fg,Qt::AlignRight|Qt::AlignVCenter);
                if(spec.other>=0){p.setPen(QPen(spec.color,3));p.drawLine(x+12,cy+ch-12,x+22,cy+ch-12);p.setPen(QPen(spec.otherColor,3));p.drawLine(x+26,cy+ch-12,x+36,cy+ch-12);}
                txt(QRectF(x+(spec.other>=0?42:12),cy+ch-21,cw-(spec.other>=0?54:24),18),spec.legend,small,fg);
            }
            y+=((counts[group]+cols-1)/cols)*(ch+gap)+6;
        }
    }
};
}
