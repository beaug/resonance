#include "probe.h"
#ifdef _WIN32
#include "audio_win.h"
#endif
#include <algorithm>
#include <cmath>

#ifdef _WIN32

InputProbe::~InputProbe() = default;

QString InputProbe::start(const QStringList &sources) {
    winProbe=std::make_unique<WinInputProbe>();
    return winProbe->start(sources,configuredWinAudioMode(),configuredWasapiExclusive());
}

float InputProbe::takePeak(int index) {
    return winProbe?winProbe->takePeak(index):0.f;
}

bool InputProbe::disconnected() const {
    return winProbe && winProbe->disconnected();
}

unsigned InputProbe::callbacks() const {
    return winProbe?winProbe->callbacks():0u;
}

#else

InputProbe::~InputProbe() {
    if(client) jack_client_close(client);
}

QString InputProbe::start(const QStringList &sources) {
    if(client || sources.isEmpty()) return "Choose a capture device first.";
    client=jack_client_open("ResonanceCheck",NoStartServer,nullptr);
    if(!client) return "Cannot connect to the audio server.";
    jack_on_shutdown(client,[](void *data){ static_cast<InputProbe*>(data)->lost=true; },this);
    count=sources.size();
    meters=std::make_unique<Meter[]>(count);
    for(int i=0;i<count;++i) {
        auto name="check_"+QByteArray::number(i+1);
        meters[i].port=jack_port_register(client,name.constData(),Audio,Input,0);
        if(!meters[i].port) return "Cannot create input meters.";
    }
    if(jack_set_process_callback(client,[](Frames n,void *data){
        return static_cast<InputProbe*>(data)->process(n);
    },this) || jack_activate(client)) return "Cannot activate input meters.";
    for(int i=0;i<count;++i) {
        if(jack_connect(client,sources[i].toUtf8().constData(),jack_port_name(meters[i].port)))
            return "Cannot connect to "+sources[i]+". Refresh and try again.";
    }
    return {};
}

float InputProbe::takePeak(int index) {
    return meters[index].peak.exchange(0);
}

bool InputProbe::disconnected() const {
    return lost;
}

unsigned InputProbe::callbacks() const {
    return blocks;
}

int InputProbe::process(Frames n) {
    for(int i=0;i<count;++i) {
        auto &m=meters[i];
        auto samples=static_cast<const float*>(jack_port_get_buffer(m.port,n));
        float peak=0;
        for(Frames j=0;j<n;++j)
            if(std::isfinite(samples[j])) peak=std::max(peak,std::abs(samples[j]));
        if(peak>m.peak.load()) m.peak=peak;
    }
    ++blocks;
    return 0;
}

#endif // _WIN32

void Reading::add(float peak,bool play) {
    if(!play) quiet=std::max(quiet,peak);
    else {
        playing=std::max(playing,peak);
        // Require a rise of 12 dB over the quiet peak and at least -54 dBFS.
        if(peak>std::max(quiet*4,0.002f)) ++hits;
    }
}

int strongestInput(const std::vector<Reading> &readings) {
    int best=-1;
    for(int i=0;i<int(readings.size());++i)
        if(readings[i].hits>=3 && (best<0 || readings[i].playing>readings[best].playing))
            best=i;
    if(best<0) return -1;
    // Similar levels on duplicated or mixed channels are inconclusive.
    for(int i=0;i<int(readings.size());++i)
        if(i!=best && readings[i].playing*2>=readings[best].playing) return -1;
    return best;
}
