#include "engine.h"
#ifdef _WIN32
#include "audio_win.h"
#endif
#include <sndfile.hh>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <QFile>

static_assert(std::atomic<float>::is_always_lock_free && std::atomic<int>::is_always_lock_free);

static float amplitude(int db) {
    return db<=Gain::mute ? 0.f : std::pow(10.f,db/20.f);
}

void Gain::reset() {
    previous=db.load();
    current=target=amplitude(previous);
    remaining=0;
}

void Gain::prepare(Frames rate) {
    int setting=db.load(std::memory_order_relaxed);
    if(setting==previous) return;
    previous=setting;
    target=amplitude(setting);
    remaining=std::max(1u,rate/100); // 10 ms, including ramps to silence
    step=(target-current)/remaining;
}

float Gain::next() {
    if(remaining) current=--remaining ? current+step : target;
    return current;
}

void Footswitch::midi(const Event &e) {
    if(e.size<2) return;
    auto b=e.buffer;
    int type=b[0]&0xf0;
    if(type!=0xc0 && !((type==0x90 || type==0xb0) && e.size>=3 && b[2]>0)) return;
    int key=(b[0]<<8)|b[1];
    int expected=Learn;
    if(mapping.compare_exchange_strong(expected,key)) return;
    if(expected==key) engaged=!engaged;
}

void Delay::reset(Frames rate) {
    // Allocate outside the callback, including headroom for live rate changes.
    line.assign(size_t(std::max(rate,192000u))*milliseconds(100)/1000+2,0.f);
    cursor=valid=0;
    prepare(rate);
    current=next=requested;
    fade=1;
    wet=engaged?1.f:0.f;
    repeats=targetRepeats;
    amount=targetAmount;
}

void Delay::prepare(Frames rate) {
    requested=std::clamp<size_t>(std::lround(milliseconds(time)*rate/1000.0),1,line.size()-1);
    targetRepeats=feedback*0.009f;
    targetAmount=mix*0.01f;
    fadeStep=1.f/(0.02f*rate);
    bypassStep=1.f/(0.005f*rate);
}

float Delay::tap(size_t distance) const {
    if(distance>valid) return 0;
    return line[cursor>=distance?cursor-distance:line.size()+cursor-distance];
}

float Delay::process(float input) {
    const bool on=engaged.load(std::memory_order_relaxed);
    wet=std::clamp(wet+(on?bypassStep:-bypassStep),0.f,1.f);
    if(wet==0) {
        // Invalidate old repeats without clearing a large buffer on the audio thread.
        valid=0;
        current=next=requested;
        fade=1;
        return input;
    }
    repeats+=bypassStep*(targetRepeats-repeats);
    amount+=bypassStep*(targetAmount-amount);
    if(fade>=1 && requested!=current) {
        next=requested;
        fade=0;
    }
    float echo=tap(current);
    if(fade<1) {
        fade=std::min(1.f,fade+fadeStep);
        echo=std::lerp(echo,tap(next),fade);
        if(fade>=1) current=next;
    }
    float record=(on?input:0.f)+echo*repeats;
    line[cursor]=std::abs(record)<1e-18f?0.f:record;
    if(++cursor==line.size()) cursor=0;
    if(valid<line.size()) ++valid;
    // Keep headroom for the master fader before limiting the output.
    return input+wet*amount*echo;
}

void Pedal::prepare(Frames hz) {
    constexpr float tau=6.2831853f;
    auto pole=[hz](float freq) { return 1.f-std::exp(-tau*freq/hz); };
    slew=1.f-std::exp(-1.f/(0.002f*hz));
    if(model) {
        targetGain=std::pow(10.f,(drive.load()-50)*.02f);
        targetVolume=model->trim*std::pow(level.load()*.02f,3.f);
        targetCutoff=pole(1200.f*std::pow(15.f,tone.load()*.01f));
        dcCoeff=pole(18.f);
        return;
    }
    // 18–76 dB before clipping. Level is independent of saturation.
    targetGain=std::pow(10.f,(18.f+0.58f*drive.load())/20.f);
    targetVolume=0.64f*std::pow(level.load()*0.01f,5.f);
    float brightness=2600.f*std::pow(4.5f,tone.load()*0.01f);
    targetCutoff=pole(brightness/4.f); // cabinet filter runs at 4x
    bassCoeff=pole(125.f);
    pickCoeff=pole(700.f);
    dcCoeff=pole(32.f);
    release=std::exp(-1.f/(0.025f*hz));

    // Unity-peak bandpass at 750 Hz, Q = 0.72, subtracted after clipping.
    float w=tau*750.f/hz;
    float alpha=std::sin(w)/(2.f*0.72f);
    bandB=alpha/(1.f+alpha);
    bandA1=-2.f*std::cos(w)/(1.f+alpha);
    bandA2=(1.f-alpha)/(1.f+alpha);
}
void Pedal::reset() {
    bass=pick=previous=dc=band1=band2=envelope=gate=wet=0;
    for(float &stage:cabinet) stage=0;
    gain=targetGain; cutoff=targetCutoff; volume=targetVolume;
    if(model) dc=model->warmUp();
}

static float clean(float x) { return std::abs(x)<1e-18f ? 0.f : x; }

float Pedal::process(float x) {
    gain+=slew*(targetGain-gain);
    cutoff+=slew*(targetCutoff-cutoff);
    volume=clean(volume+slew*(targetVolume-volume));
    wet+=slew*(float(engaged.load(std::memory_order_relaxed))-wet);
    if(wet<1e-6f) wet=0;
    // Single-precision smoothing can stall just below unity at high rates.
    if(wet>0.99998f) wet=1;

    if(model) {
        float result=model->process(std::clamp(x*gain,-1.f,1.f));
        if(!std::isfinite(result)) return x;
        dc=clean(dc+dcCoeff*(result-dc));
        cabinet[0]=clean(cabinet[0]+cutoff*(result-dc-cabinet[0]));
        return std::lerp(x,std::clamp(cabinet[0]*volume,-.95f,.95f),wet);
    }

    // Tighten palm mutes and emphasise pick attack before the gain stage.
    bass=clean(bass+bassCoeff*(x-bass));
    float tight=x-bass;
    pick=clean(pick+pickCoeff*(tight-pick));
    float pre=tight-0.65f*pick;

    // Interpolate through the clipper and roll off fizz before decimation.
    for(int i=1;i<=4;++i) {
        float v=std::tanh(gain*std::lerp(previous,pre,i*0.25f));
        for(float &stage:cabinet) {
            stage=clean(stage+cutoff*(v-stage));
            v=stage;
        }
    }
    previous=pre;
    dc=clean(dc+dcCoeff*(cabinet[2]-dc));
    float signal=cabinet[2]-dc;
    float mid=bandB*signal+band1;
    band1=clean(band2-bandA1*mid);
    band2=clean(-bandB*signal-bandA2*mid);
    float scooped=signal-0.72f*mid;

    // Follow the clean input so high gain doesn't amplify idle pickup noise.
    envelope=clean(std::max(std::abs(tight),envelope*release));
    float open=std::clamp((envelope-0.00025f)/0.00045f,0.f,1.f);
    gate=clean(gate+slew*(open-gate));
    float distorted=std::clamp(scooped*volume*gate,-0.95f,0.95f);
    return std::lerp(x,distorted,wet);
}

namespace {
// Cross-platform libsndfile virtual I/O backed by QFile so Unicode paths work
// reliably on Windows as well as Linux.
sf_count_t qfileLen(void *data) { return static_cast<QFile*>(data)->size(); }
sf_count_t qfileSeek(sf_count_t offset, int whence, void *data) {
    auto *f = static_cast<QFile*>(data);
    qint64 pos = offset;
    if (whence == SEEK_CUR) pos += f->pos();
    else if (whence == SEEK_END) pos += f->size();
    if (pos < 0 || pos > f->size()) return -1;
    return f->seek(pos) ? f->pos() : -1;
}
sf_count_t qfileRead(void *ptr, sf_count_t count, void *data) {
    return static_cast<QFile*>(data)->read(static_cast<char*>(ptr), count);
}
sf_count_t qfileWrite(const void*, sf_count_t, void*) { return 0; }
sf_count_t qfileTell(void *data) { return static_cast<QFile*>(data)->pos(); }
}

QString Engine::readLoop(QString path) {
    QFile qf(path);
    if (!qf.open(QIODevice::ReadOnly))
        return "Choose a mono or stereo audio clip up to 60 seconds.";
    SF_VIRTUAL_IO vio{&qfileLen, &qfileSeek, &qfileRead, &qfileWrite, &qfileTell};
    SndfileHandle f(vio, &qf, SFM_READ);
    if(!f || f.frames()<=0 || f.channels()<1 || f.channels()>2 ||
       f.frames()>sf_count_t(f.samplerate())*60)
        return "Choose a mono or stereo audio clip up to 60 seconds.";
    if(Frames(f.samplerate())!=rate)
        return QString("Loop must match the server rate of %1 Hz.").arg(rate.load());
    loopRate=rate;
    loop.resize(f.frames()*f.channels());
    if(f.readf(loop.data(),f.frames())!=f.frames()) return "Could not read the complete audio file.";
    if(f.channels()==2) {
        for(size_t i=0;i<loop.size()/2;++i) loop[i]=(loop[2*i]+loop[2*i+1])*0.5f;
        loop.resize(f.frames());
    }
    cursor=0;
    return {};
}

void Engine::renderBlock(const float *in,float *l,float *r,
                         float *recordL,float *recordR,
                         const Event *events,uint32_t count,Frames n) {
    auto rack=published.load();
    if(observed.load()!=rack) {
        observed.store(rack);
        transitionFrom=lastOutput;
        transition=0;
    }
    const bool tune=tuning.load(std::memory_order_relaxed);
    const bool monitor=tune && hearGuitar.load(std::memory_order_relaxed);
    if(tune && in) tuner.push(in,n);
    const uint32_t eventCount=tune?0u:count;
    uint32_t index=0;
    const bool silence=muted.load(std::memory_order_relaxed);
    const bool send=sending.load(std::memory_order_relaxed) && !tune;
    float ip=0,op=0,rp=0;
    Frames hz=rate;
    if(hz==0) hz=48000;
    const float fadeStep=1.f/(.005f*hz);
    for(auto &u:*rack) u->prepare(hz,tune);
    inputGain.prepare(hz);
    outputGain.prepare(hz);
    obsGain.prepare(hz);
    for(Frames i=0;i<n;++i) {
        while(index<eventCount && events[index].time<=i) {
            const Event &event=events[index++];
            // A learn press only binds the selected switch.
            Footswitch *learn=nullptr;
            for(auto &u:*rack) if(u->bypass().mapping==Footswitch::Learn) {
                learn=&u->bypass();
                break;
            }
            if(learn) learn->midi(event);
            else for(auto &u:*rack) u->bypass().midi(event);
        }
        float x=in?in[i]:0.f;
        if(!loop.empty()) {
            x=loopRate==hz ? loop[cursor] : 0;
            if(++cursor==loop.size()) cursor=0;
        }
        if(!std::isfinite(x)) x=0;
        x*=inputGain.next();
        playback=std::clamp(playback+(tune?-fadeStep:fadeStep),0.f,1.f);
        // Let the effect state settle on silence while the tuner sees raw input.
        const float dry=std::clamp(x,-1.f,1.f);
        float y=tune?0.f:dry;
        for(auto &u:*rack) y=u->process(y);
        y*=playback;
        if(transition<1) {
            transition=std::min(1.f,transition+fadeStep);
            y=std::lerp(transitionFrom,y,transition);
        }
        lastOutput=y;
        // Advance the master fader once per sample for both destinations.
        audible=std::clamp(audible+(silence?-fadeStep:fadeStep),0.f,1.f);
        const float master=outputGain.next()*audible;
        y*=master;
        float recorded=obsGain.next()*(send?std::clamp(y,-1.f,1.f):0.f);
        rp=std::max(rp,std::abs(recorded));
        recorded=std::clamp(recorded,-1.f,1.f);
        if(recordL) recordL[i]=recorded;
        if(recordR) recordR[i]=recorded;
        // Mix the clean tuner signal into listening outputs only, after the OBS tap.
        cleanMix=std::clamp(cleanMix+(monitor?fadeStep:-fadeStep),0.f,1.f);
        y+=dry*cleanMix*master;
        const float outSample=std::clamp(y,-1.f,1.f);
        if(l) l[i]=outSample;
        if(r) r[i]=outSample;
        ip=std::max(ip,std::abs(x)); op=std::max(op,std::abs(y));
    }
    if(ip>inPeak.load()) inPeak=ip;
    if(op>outPeak.load()) outPeak=op;
    if(rp>obsPeak.load()) obsPeak=rp;
}

#ifdef _WIN32

Engine::Engine():winBackend(std::make_unique<WinAudioBackend>(*this)) {}

Engine::~Engine() {
    stop();
}

bool Engine::running() const { return winBackend && winBackend->running() && !lost; }
Frames Engine::bufferSize() const { return winBackend && !lost ? winBackend->bufferSize() : 0; }
QString Engine::open() { return winBackend->open(); }
QStringList Engine::ports(const char *type,unsigned direction) { return winBackend->ports(type,direction); }
bool Engine::linked(const QString &source,const QString &left,const QString &right,const QString &midi) const {
    return running() && winBackend->linked(source,left,right,midi);
}
bool Engine::connectPlayback(const QString &left,const QString &right) {
    return running() && winBackend->connectPlayback(left,right);
}
bool Engine::routeObs(const QString &feed) {
    if(!running() || feed.isEmpty()) return false;
    bool ready=winBackend->routeObs(feed);
    sending=ready;
    return ready;
}
void Engine::stopObs() {
    muteObs();
    if(winBackend) winBackend->stopObs();
}
QString Engine::start(QString source,QString left,QString right,QString midi,QString file,bool tuneOnly) {
    stop();
    if((source.isEmpty() && file.isEmpty()) || (!tuneOnly && left.isEmpty()))
        return "Select a source and an output port.";
    if(!tuneOnly && left==right)
        return "Choose different output ports or set the right output to Off.";
    loop.clear();
    if(!file.isEmpty()) {
        // Ensure rate is initialized from a first probe if needed.
        if(rate==0) rate=48000;
        auto error=readLoop(file);
        if(!error.isEmpty()) return error;
    }
    observed=owner.get();
    lastOutput=0;
    transition=1;
    inputGain.reset();
    outputGain.reset();
    obsGain.reset();
    tuning=tuneOnly;
    playback=tuneOnly?0.f:1.f;
    cleanMix=0;
    audible=muted?0.f:1.f;
    lost=false;
    QString err=winBackend->start(source,left,right,midi,!file.isEmpty(),tuneOnly);
    if(!err.isEmpty()) { tuning=false; return err; }
    int required=requiredRate(chain());
    if(!tuneOnly && required && Frames(required)!=rate) {
        stop();
        return QString("This NAM needs %1 Hz. Change the audio sample rate or choose another pedal.").arg(required);
    }
    // Reset once, before any driver callback can use the effect buffers.
    for(auto &u:chain()) u->reset(rate.load());
    winBackend->enableRender();
    return {};
}
void Engine::stop() {
    if(winBackend) winBackend->stop();
    retired.clear();
    tuning=false;
    hearGuitar=false;
    tuner.clear();
    inPeak=0; outPeak=0;
    sending=false;
    obsPeak=0;
}

#else // !_WIN32

Engine::Engine() = default;

Engine::~Engine() {
    stop();
    if(client) jack_client_close(client);
}
bool Engine::running() const { return active && !lost; }
Frames Engine::bufferSize() const { return client && !lost ? jack_get_buffer_size(client) : 0; }
QString Engine::open() {
    if(client && !lost) return {};
    if(client) { jack_client_close(client); client=nullptr; active=false; }
    muteObs();
    lost=false;
    client=jack_client_open("Resonance",NoStartServer,nullptr);
    if(!client) return "Waiting for PipeWire or JACK…";
    jack_on_shutdown(client,[](void *p){ static_cast<Engine*>(p)->lost=true; },this);
    rate=jack_get_sample_rate(client);
    input=jack_port_register(client,"guitar",Audio,Input,0);
    outL=jack_port_register(client,"left",Audio,Output,0);
    outR=jack_port_register(client,"right",Audio,Output,0);
    control=jack_port_register(client,"footswitch",Midi,Input,0);
    obsL=jack_port_register(client,"obs_left",Audio,Output,0);
    obsR=jack_port_register(client,"obs_right",Audio,Output,0);
    if(!input || !outL || !outR || !control ||
       jack_set_sample_rate_callback(client,[](Frames n,void *p){
           static_cast<Engine*>(p)->rate=n; return 0;
       },this) ||
       jack_set_process_callback(client,[](Frames n,void *p){
           return static_cast<Engine*>(p)->render(n);
       },this)) {
        jack_client_close(client); client=nullptr;
        return "Could not register JACK ports or callbacks.";
    }
    return {};
}
QStringList Engine::ports(const char *type,unsigned direction) {
    QStringList result;
    if(!client || lost) return result;
    auto list=jack_get_ports(client,nullptr,type,direction);
    if(list) {
        for(auto p=list;*p;++p) {
            auto port=jack_port_by_name(client,*p);
            if(port && !jack_port_is_mine(client,port)) result<<QString::fromUtf8(*p);
        }
        jack_free(list);
    }
    return result;
}
// Called on the UI thread. JACK drops links whenever audio stops, even if
// the virtual microphone is still open in OBS.
bool Engine::routeObs(const QString &feed) {
    if(!running() || !obsL || !obsR || feed.isEmpty()) return false;
    // Avoid repeatedly enumerating the desktop graph while the links are intact.
    if(sending && jack_port_connected_to(obsL,obsDestinationL.constData()) &&
       jack_port_connected_to(obsR,obsDestinationR.constData())) return true;
    QStringList destinations;
    for(const auto &port:ports(Audio,Input))
        if(port.section(':',0,0).section('/',-1)==feed) destinations.append(port);
    if(destinations.size()!=2) {
        muteObs();
        return false;
    }
    destinations.sort();
    auto link=[this](Port *port,const QByteArray &remote) {
        return jack_port_connected_to(port,remote.constData()) ||
               !jack_connect(client,jack_port_name(port),remote.constData());
    };
    obsDestinationL=destinations[0].toUtf8();
    obsDestinationR=destinations[1].toUtf8();
    bool ready=link(obsL,obsDestinationL) && link(obsR,obsDestinationR);
    sending=ready;
    return ready;
}
bool Engine::linked(const QString &source,const QString &left,const QString &right,const QString &midi) const {
    auto connected=[](Port *port,const QString &name) {
        return name.isEmpty() || jack_port_connected_to(port,name.toUtf8().constData());
    };
    return running() && connected(input,source) && connected(outL,left) &&
           connected(outR,right) && connected(control,midi);
}

// A tuner opened from stopped audio initially connects only the guitar.
// Attach the same playback pair on demand without interrupting pitch tracking.
bool Engine::connectPlayback(const QString &left,const QString &right) {
    if(!running() || left.isEmpty() || left==right) return false;
    auto connectOutput=[this](Port *port,const QByteArray &name) {
        return jack_port_connected_to(port,name.constData()) ||
               !jack_connect(client,jack_port_name(port),name.constData());
    };
    return connectOutput(outL,left.toUtf8()) &&
           (right.isEmpty() || connectOutput(outR,right.toUtf8()));
}
QString Engine::start(QString source,QString left,QString right,QString midi,QString file,bool tuneOnly) {
    stop();
    if(!client || lost) return "Refresh to reconnect the audio server.";
    if((source.isEmpty() && file.isEmpty()) || (!tuneOnly && left.isEmpty())) return "Select a source and an output port.";
    if(!tuneOnly && left==right) return "Choose different output ports or set the right output to Off.";
    int required=requiredRate(chain());
    if(!tuneOnly && required && Frames(required)!=rate)
        return QString("This NAM needs %1 Hz. Change the server rate or choose another pedal.").arg(required);
    loop.clear();
    if(!file.isEmpty()) {
        auto error=readLoop(file);
        if(!error.isEmpty()) return error;
    }
    for(auto &u:chain()) u->reset(rate);
    observed=owner.get();
    lastOutput=0;
    transition=1;
    inputGain.reset();
    outputGain.reset();
    obsGain.reset();
    tuning=tuneOnly;
    playback=tuneOnly?0.f:1.f;
    cleanMix=0;
    audible=muted?0.f:1.f;
    if(jack_activate(client)) { tuning=false; return "Could not activate audio."; }
    active=true;
    auto linkInput=[this](Port *port,const QString &remote) {
        return remote.isEmpty() || !jack_connect(client,remote.toUtf8().constData(),jack_port_name(port));
    };
    if((loop.empty() && !linkInput(input,source)) || !linkInput(control,midi) ||
       (!left.isEmpty() && !connectPlayback(left,right))) {
        stop();
        return "Couldn’t connect the selected ports. Retrying…";
    }
    return {};
}
void Engine::stop() {
    // JACK deactivation disconnects all ports and waits for the callback.
    if(active && !lost) jack_deactivate(client);
    active=false;
    retired.clear();
    tuning=false;
    hearGuitar=false;
    tuner.clear();
    inPeak=0; outPeak=0;
    muteObs();
}
int Engine::render(Frames n) {
    auto in=static_cast<float*>(jack_port_get_buffer(input,n));
    auto l=static_cast<float*>(jack_port_get_buffer(outL,n));
    auto r=static_cast<float*>(jack_port_get_buffer(outR,n));
    auto recordL=obsL?static_cast<float*>(jack_port_get_buffer(obsL,n)):nullptr;
    auto recordR=obsR?static_cast<float*>(jack_port_get_buffer(obsR,n)):nullptr;
    void *events=jack_port_get_buffer(control,n);
    const bool tune=tuning.load(std::memory_order_relaxed);
    auto count=tune?0u:jack_midi_get_event_count(events);
    Event stackEvents[64];
    std::vector<Event> heapEvents;
    Event *eventList=stackEvents;
    uint32_t collected=0;
    if(count>64) {
        heapEvents.resize(count);
        eventList=heapEvents.data();
    }
    for(uint32_t i=0;i<count;++i) {
        if(!jack_midi_event_get(&eventList[collected],events,i)) ++collected;
    }
    renderBlock(in,l,r,recordL,recordR,eventList,collected,n);
    return 0;
}

#endif // _WIN32
