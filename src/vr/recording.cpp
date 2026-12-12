#include "vr/recording.h"
#include "core/input.h"
#include "core/log.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <mutex>
#include <type_traits>

// A recording is "BVRREC01", then chunks: a four-letter tag, the payload's size (u32) and the payload, little-endian.
//   HEAD  u32 version, u32 sizeof(Tracking)
//   TRAK  f64 seconds, Tracking as it is in memory
//   EYES  two eyes, each f32 left, right, up, down, then the pose relative to the head: f32 qx qy qz qw px py pz
//   NAME  the rig's bones from here on: u16 count, each u8 length and name
//   RIG   f64 seconds, u8 length and the weapon's name, u16 bones, each 16 f32 (row vectors, translation in 12..14);
//         the head, 16 f32
//   STAT  f64 seconds, a text line
namespace vr {
static_assert(std::is_trivially_copyable_v<Tracking>,"tracking is recorded as it is in memory");
namespace {
using Clock=std::chrono::steady_clock;
constexpr uint32_t kVersion=1;
constexpr uint64_t kMaxBytes=uint64_t(1)<<30,kMinFree=uint64_t(5)<<30;

std::atomic<bool> debug_log{[] {
    auto non_empty=[](const char* env) {const char* v=std::getenv(env);return v && *v;};
    return non_empty("BLACK_VR_RECORD") || non_empty("BLACK_VR_REPLAY");
}()};

struct Recorder {
    std::mutex lock;FILE* file=nullptr;uint64_t bytes=0;Clock::time_point start,flushed;bool eyes=false,full=false;
    std::atomic<bool> active{false};
    std::vector<std::string> names;
    Recorder() {
        if(const char* dir=std::getenv("BLACK_VR_RECORD");dir && *dir) Start(dir);
    }
    ~Recorder() {Stop();}
    void Start(const std::string& default_dir) {
        if(file) return;
        const char* env=std::getenv("BLACK_VR_RECORD");
        std::string dir=env && *env ? std::string(env):default_dir;
        if(dir.empty()) return;
        std::error_code error;std::filesystem::create_directories(dir,error);
        auto space=std::filesystem::space(dir,error);
        if(error || space.available<kMinFree) {LOGR("VR record: not recording into %s, under 5 GB free",dir.c_str());return;}
        char name[64];std::time_t now=std::time(nullptr);std::strftime(name,sizeof name,"%Y%m%d-%H%M%S.bvr",std::localtime(&now));
        auto path=std::filesystem::path(dir)/name;
        file=std::fopen(path.string().c_str(),"wb");
        if(!file) {LOGR("VR record: cannot write %s",path.string().c_str());return;}
        start=flushed=Clock::now();eyes=false;full=false;names.clear();
        std::fwrite("BVRREC01",1,8,file);bytes=8;
        uint32_t head[2]={kVersion,uint32_t(sizeof(Tracking))};Chunk("HEAD",head,sizeof head);
        active.store(true,std::memory_order_release);
        LOGR("VR record: %s",path.string().c_str());
    }
    void Stop() {
        if(!file) return;
        std::fflush(file);std::fclose(file);file=nullptr;
        active.store(false,std::memory_order_release);
        eyes=false;full=false;names.clear();
        LOGR("VR record: stopped");
    }
    double Seconds() const {return std::chrono::duration<double>(Clock::now()-start).count();}
    void Chunk(const char* tag,const void* data,size_t size) {
        if(!file || full) return;
        if(bytes+size+8>kMaxBytes) {full=true;LOGR("VR record: 1 GB reached, stopped");std::fflush(file);return;}
        uint32_t length=uint32_t(size);
        std::fwrite(tag,1,4,file);std::fwrite(&length,4,1,file);std::fwrite(data,1,size,file);bytes+=size+8;
        if(Clock::now()-flushed>std::chrono::seconds(1)) {std::fflush(file);flushed=Clock::now();}
    }
};
Recorder& Record() {static Recorder recorder;return recorder;}
template<class T> void Put(std::vector<uint8_t>& out,const T& value) {
    auto* p=reinterpret_cast<const uint8_t*>(&value);out.insert(out.end(),p,p+sizeof value);
}
void PutName(std::vector<uint8_t>& out,const std::string& name) {
    uint8_t length=uint8_t(std::min<size_t>(name.size(),255));out.push_back(length);out.insert(out.end(),name.begin(),name.begin()+length);
}

struct Replay {
    bool on=false;std::string go;double from=0,to=1e9,first=0;
    std::vector<std::pair<double,Tracking>> frames;
    Eye eyes[2];bool have_eyes=false;
    std::atomic<double> reached{-1};Clock::time_point started;bool playing=false;uint64_t serial=0;
    Replay() {
        const char* path=std::getenv("BLACK_VR_REPLAY");
        if(!path || !*path) return;
        FILE* file=std::fopen(path,"rb");
        if(!file) {LOGR("VR replay: cannot read %s",path);return;}
        char magic[8]{};uint32_t tracking_size=0;
        if(std::fread(magic,1,8,file)!=8 || std::memcmp(magic,"BVRREC01",8)) {LOGR("VR replay: %s is no recording",path);std::fclose(file);return;}
        char tag[4];uint32_t size;std::vector<uint8_t> data;
        while(std::fread(tag,1,4,file)==4 && std::fread(&size,4,1,file)==1) {
            data.resize(size);if(std::fread(data.data(),1,size,file)!=size) break;
            double seconds=0;if(size>=8) std::memcpy(&seconds,data.data(),8);
            if(!std::memcmp(tag,"HEAD",4) && size>=8) std::memcpy(&tracking_size,data.data()+4,4);
            else if(!std::memcmp(tag,"TRAK",4) && tracking_size==sizeof(Tracking) && size==8+sizeof(Tracking)) {
                Tracking t;std::memcpy(&t,data.data()+8,sizeof t);frames.push_back({seconds,t});
            } else if(!std::memcmp(tag,"EYES",4) && size==2*11*4) {
                const float* f=reinterpret_cast<const float*>(data.data());
                for(int i=0;i<2;i++,f+=11) {
                    eyes[i].left=f[0];eyes[i].right=f[1];eyes[i].up=f[2];eyes[i].down=f[3];
                    eyes[i].pose={{f[4],f[5],f[6],f[7]},{f[8],f[9],f[10]},true};
                }
                have_eyes=true;
            }
        }
        std::fclose(file);
        if(tracking_size!=sizeof(Tracking)) {LOGR("VR replay: %s was recorded by another build's tracking layout",path);return;}
        if(frames.empty()) {LOGR("VR replay: %s holds no tracking",path);return;}
        first=frames.front().first;
        if(const char* v=std::getenv("BLACK_VR_REPLAY_FROM")) from=std::atof(v);
        if(const char* v=std::getenv("BLACK_VR_REPLAY_TO")) to=std::atof(v);
        if(const char* v=std::getenv("BLACK_VR_REPLAY_GO")) go=v;
        to=std::min(to,frames.back().first-first);from=std::clamp(from,0.,to);
        on=true;
        LOGR("VR replay: %s, %zu frames, %.2f to %.2f s",path,frames.size(),from,to);
    }
    const Tracking& At(double seconds) const {
        auto it=std::upper_bound(frames.begin(),frames.end(),first+seconds,[](double t,const auto& f){return t<f.first;});
        return it==frames.begin() ? frames.front().second:std::prev(it)->second;
    }
};
Replay& Played() {static Replay replay;return replay;}
}

bool DebugLog() {return debug_log.load(std::memory_order_relaxed);}
void SetDebugLog(bool on,const std::string& default_dir) {
    debug_log.store(on,std::memory_order_relaxed);
    auto& r=Record();std::lock_guard guard(r.lock);
    if(on) r.Start(default_dir); else r.Stop();
}
bool RecordingOn() {return Record().active.load(std::memory_order_acquire);}
void RecordTracking(const Tracking& tracking) {
    if(!RecordingOn()) return;
    auto& r=Record();std::lock_guard guard(r.lock);
    if(!r.file) return;
    std::vector<uint8_t> out;Put(out,r.Seconds());Put(out,tracking);r.Chunk("TRAK",out.data(),out.size());
}
void RecordEyes(const Eye& left,const Eye& right,const Pose& head) {
    if(!RecordingOn()) return;
    auto& r=Record();std::lock_guard guard(r.lock);
    if(!r.file || r.eyes || !head.valid) return;
    r.eyes=true;
    std::vector<uint8_t> out;
    for(const Eye* e:{&left,&right}) {
        const Eye& eye=*e;
        Quat q=Multiply(Conjugate(head.rotation),eye.pose.rotation);Vec3 p=Rotate(Conjugate(head.rotation),eye.pose.position-head.position);
        for(float v:{eye.left,eye.right,eye.up,eye.down,q.x,q.y,q.z,q.w,p.x,p.y,p.z}) Put(out,v);
    }
    r.Chunk("EYES",out.data(),out.size());
}
void RecordRig(const std::string& weapon,const std::vector<std::string>& names,const std::vector<Matrix>& bones,const Matrix& head) {
    if(!RecordingOn()) return;
    auto& r=Record();std::lock_guard guard(r.lock);
    if(!r.file) return;
    std::vector<uint8_t> out;
    if(names!=r.names) {
        r.names=names;Put(out,uint16_t(names.size()));for(const auto& name:names) PutName(out,name);
        r.Chunk("NAME",out.data(),out.size());out.clear();
    }
    Put(out,r.Seconds());PutName(out,weapon);Put(out,uint16_t(bones.size()));
    for(const auto& bone:bones) Put(out,bone.m);
    Put(out,head.m);r.Chunk("RIG ",out.data(),out.size());
}
void RecordState(const std::string& line) {
    if(!RecordingOn()) return;
    auto& r=Record();std::lock_guard guard(r.lock);
    if(!r.file) return;
    std::vector<uint8_t> out;Put(out,r.Seconds());out.insert(out.end(),line.begin(),line.end());r.Chunk("STAT",out.data(),out.size());
}

bool Replaying() {return Played().on;}
void ReplayTick() {
    auto& r=Played();if(!r.on) return;
    std::error_code error;
    if(!r.playing && (r.go.empty() || std::filesystem::exists(r.go,error))) {r.playing=true;r.started=Clock::now();LOGR("VR replay: playing");}
    double t=r.from;
    if(r.playing) t=std::min(r.to,r.from+std::chrono::duration<double>(Clock::now()-r.started).count());
    Tracking tracking=r.At(t);tracking.active=tracking.focused=true;tracking.serial=++r.serial;
    if(!r.playing) for(auto& hand:tracking.hands) {
        hand.trigger=hand.squeeze=hand.stick_x=hand.stick_y=0;hand.primary=hand.secondary=hand.stick_click=hand.menu=false;
    }
    PublishTracking(tracking);
    r.reached=r.playing ? t:-1;
}
double ReplayTime() {return Played().reached;}
bool ReplayEyes(Eye& left,Eye& right) {
    auto& r=Played();if(!r.have_eyes) return false;
    left=r.eyes[0];right=r.eyes[1];return true;
}
bool ReplayPad(input::Pad& pad) {
    static const char* path=Played().on ? std::getenv("BLACK_VR_REPLAY_PAD") : nullptr;
    if(!path || !*path) return false;
    static Clock::time_point next{},until{};static input::Pad held;
    auto now=Clock::now();
    if(now>=next) {
        next=now+std::chrono::milliseconds(50);
        std::ifstream file(path);std::string command;
        if(std::getline(file,command)) {
            file.close();std::error_code error;std::filesystem::remove(path,error);
            std::istringstream line(command);std::string name;int milliseconds=200;line>>name>>milliseconds;
            held={};held.connected=true;
            static const std::pair<const char*,uint16_t> buttons[]={{"UP",1},{"DOWN",2},{"LEFT",4},{"RIGHT",8},{"START",0x10},{"BACK",0x20}};
            for(auto [key,bit]:buttons) if(name==key) held.buttons=bit;
            static const char* analog[]={"A","B","X","Y","BLACK","WHITE","LT","RT"};
            for(int i=0;i<8;i++) if(name==analog[i]) held.analog[i]=255;
            until=now+std::chrono::milliseconds(std::clamp(milliseconds,1,10000));
            LOGR("VR replay: pad %s (%d ms)",name.c_str(),milliseconds);
        }
    }
    if(now>=until) return false;
    pad=held;return true;
}
} // namespace vr
