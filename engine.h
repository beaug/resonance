#pragma once
#include "jack_api.h"
#include "nam.h"
#include "tuner.h"
#include <QStringList>
#include <atomic>
#include <memory>
#include <vector>
#include <array>

#ifdef _WIN32
class WinAudioBackend;
#endif

struct Footswitch {
    std::atomic<bool> engaged{false};
    // Non-negative mappings encode MIDI status (including channel) and number.
    static constexpr int Learn=-1, Unbound=-2;
    std::atomic<int> mapping{Unbound};
    void midi(const Event&);
};

struct Delay : Footswitch {
    // Normalized knobs. Time covers 20–1020 ms and feedback stays below unity.
    std::atomic<int> time{34}, feedback{45}, mix{35};
    static int milliseconds(int value) { return 20+10*value; }
    void reset(Frames rate);
    void discardEchoes() { valid=0; }
    void prepare(Frames rate);
    float process(float input);
private:
    std::vector<float> line;
    size_t cursor=0, valid=0, current=0, next=0, requested=0;
    float fade=1, fadeStep=0, bypassStep=0, wet=0;
    float repeats=0, amount=0, targetRepeats=0, targetAmount=0;
    float tap(size_t distance) const;
};

struct Pedal : Footswitch {
    std::atomic<int> drive{84}, tone{65}, level{50};
    // Only replaced while the engine is stopped.
    std::unique_ptr<Nam> model;
    void reset();
    void prepare(Frames rate);
    float process(float input);
private:
    float wet=0, gain=1, cutoff=0, volume=1;
    float bassCoeff=0, pickCoeff=0, dcCoeff=0, release=0;
    float bandB=0, bandA1=0, bandA2=0;
    float bass=0, pick=0, previous=0, cabinet[3]{}, dc=0;
    float band1=0, band2=0, envelope=0, gate=0;
    float targetGain=1, targetCutoff=0, targetVolume=1, slew=0;
};

struct Modulation : Footswitch {
    std::atomic<int> speed{43}, depth{72}, mix{50};
    static float hertz(int value);
    void reset(Frames rate);
    void prepare(Frames rate);
    float process(float input,bool phaser);
    void silence();
private:
    std::vector<float> line;
    size_t cursor=0,valid=0;
    float phase=0,step=0,range=0,blend=0,wet=0,slew=0;
    float stepTarget=0,rangeTarget=0,blendTarget=0,sampleRate=48000;
    float state[6]{},feedback=0;
};

enum class AmpVoice { Clean, Crunch, HighGain, Nam };
struct Amplifier : Footswitch {
    AmpVoice voice=AmpVoice::Clean;
    std::unique_ptr<Nam> capture;
    std::atomic<int> gain{50}, bass{50}, mid{50}, treble{50}, master{50};
    std::atomic<bool> cabinet{true};
    void prepare(Frames rate);
    void reset(Frames rate);
    float process(float x);
private:
    struct Settings { float drive, low, middle, high, level, cab; } current{},target{};
    float slew=0, inputPole=0, antiAlias=0, bassPole=0, treblePole=0, cabPole=0;
    float previous=0, dc=0, inputLow=0, low=0, midLow=0, wet=0;
    float preFilter[2]{},speaker[3]{};
};

enum class Kind { Ember, Delay, Flanger, Phaser, Capture, Amp };

// A unit owns its DSP state. Only its atomic controls change across threads.
struct Unit {
    explicit Unit(Kind kind);
    const Kind kind;
    QString filename;
    std::array<int,3> emberDefaults{84,65,50};
    Pedal drive;
    Delay delay;
    Modulation mod;
    Amplifier amp;
    Footswitch &bypass();
    std::vector<std::atomic<int>*> controls();
    QString title() const;
    QStringList labels() const;
    void reset(Frames hz);
    void prepare(Frames hz,bool tuning);
    float process(float x);
};

using Chain=std::vector<std::shared_ptr<Unit>>;
Chain starterChain();
int requiredRate(const Chain &chain);

// Only the dB setting crosses threads. The callback owns the ramp state.
struct Gain {
    static constexpr int mute=-61;
    std::atomic<int> db{0};
    void reset();
    void prepare(Frames rate);
    float next();
private:
    int previous=0;
    Frames remaining=0;
    float current=1, target=1, step=0;
};

class Engine {
public:
    Tuner tuner;
    std::atomic<bool> tuning{false}, hearGuitar{false};
    std::atomic<bool> muted{false};
    bool linked(const QString &source,const QString &left,const QString &right,const QString &midi) const;
    bool connectPlayback(const QString &left,const QString &right);
    const Chain &chain() const { return *owner; }
    QString replace(Chain next);
    Gain inputGain, outputGain, obsGain;
    std::atomic<float> obsPeak{0};
    bool routeObs(const QString &feed);
    void muteObs() { sending=false; obsPeak=0; }
    std::atomic<float> inPeak{0}, outPeak{0};
    std::atomic<bool> lost{false};
    std::atomic<Frames> rate{0};
    Engine();
    ~Engine();
    QString open();
    QStringList ports(const char *type, unsigned direction);
    QString start(QString source, QString left, QString right, QString midi, QString file={}, bool tuneOnly=false);
    void stop();
    bool running() const;
    Frames bufferSize() const;
    void renderBlock(const float *in, float *outL, float *outR,
                     float *obsL, float *obsR,
                     const Event *events, uint32_t eventCount, Frames n);
#ifdef _WIN32
    WinAudioBackend &windowsAudio() { return *winBackend; }
    const WinAudioBackend &windowsAudio() const { return *winBackend; }
    void stopObs();
#endif
private:
    // The GUI owns and reclaims snapshots. The audio thread acknowledges a snapshot
    // at block start, never locking or freeing its predecessor.
    std::unique_ptr<Chain> owner=std::make_unique<Chain>(starterChain());
    std::vector<std::unique_ptr<Chain>> retired;
    std::atomic<const Chain*> published{owner.get()}, observed{nullptr};
    float lastOutput=0, transitionFrom=0, transition=1;
#ifdef _WIN32
    std::unique_ptr<WinAudioBackend> winBackend;
#else
    Client *client=nullptr;
    Port *input=nullptr, *outL=nullptr, *outR=nullptr, *control=nullptr;
    Port *obsL=nullptr, *obsR=nullptr;
    QByteArray obsDestinationL, obsDestinationR;
    bool active=false;
    int render(Frames);
#endif
    std::atomic<bool> sending{false};
    float playback=1, cleanMix=0, audible=1;
    std::vector<float> loop;
    size_t cursor=0;
    Frames loopRate=0;
    QString readLoop(QString path);
};
