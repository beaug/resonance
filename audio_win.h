#pragma once
#ifdef _WIN32

#include "devices.h"
#include "jack_api.h"
#include "ring_buffer.h"
#include <QHash>
#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class Engine;

enum class WinAudioMode { Wasapi, Asio };

struct WinObsDevice {
    QString id;
    QString name;
    bool virtualCable = false;
};

// Shared callback signature invoked by WASAPI or ASIO audio threads.
using RenderCallback = std::function<void(
    const float *in,
    float *outL,
    float *outR,
    float *obsL,
    float *obsR,
    const Event *events,
    uint32_t eventCount,
    Frames frames)>;

// WinMM MIDI input stream feeding a lock-free SPSC ring buffer.
class WinMidiIn {
public:
    ~WinMidiIn();
    static QStringList enumerate();
    QString open(const QString &portName);
    void close();
    bool isOpen() const { return active; }
    QString currentPort() const { return openedPort; }
    uint32_t drain(Event *out, uint32_t maxEvents, unsigned char (*scratch)[3]);
private:
    void *handle = nullptr; // HMIDIIN
    bool active = false;
    QString openedPort;
    SpscRing<MidiMsg, 256> queue;
    static void __stdcall midiCallback(void *hMidiIn, unsigned int msg,
                                       uintptr_t instance, uintptr_t param1, uintptr_t param2);
};

// Secondary WASAPI render output used on Windows to send processed audio to a
// virtual audio cable (e.g. VB-Cable, VoiceMeeter) or secondary output device.
class WinObsOutput {
public:
    ~WinObsOutput();
    static QList<WinObsDevice> enumerateOutputs();
    QString start(const QString &deviceId, Frames sourceRate);
    void stop();
    bool isRunning() const { return running.load(std::memory_order_acquire); }
    QString currentDevice() const { return activeDevice; }
    void pushStereo(const float *left, const float *right, Frames frames);
    void setSourceRate(Frames rate) { sourceRate.store(rate, std::memory_order_relaxed); }
private:
    void runThread(std::wstring deviceId);
    std::atomic<bool> stopFlag{false};
    std::atomic<bool> running{false};
    std::atomic<Frames> sourceRate{48000};
    QString activeDevice;
    SpscRing<float, 32768> ringL, ringR;
    void *threadHandle = nullptr;
    QString startError;
};

// Low-latency WASAPI full-duplex engine (IAudioClient3 shared mode by default,
// optional Exclusive mode).
class WasapiBackend {
public:
    ~WasapiBackend();
    static QStringList ports(const char *type, unsigned direction);
    static DeviceNames deviceNames();
    QString start(const QString &source, const QString &left, const QString &right,
                  bool exclusive, bool hasLoop, bool tuneOnly,
                  WinMidiIn *midi, WinObsOutput *obs,
                  RenderCallback render,
                  std::atomic<Frames> &rate, std::atomic<bool> &lost);
    void stop();
    bool isRunning() const { return running.load(std::memory_order_acquire); }
    Frames bufferSize() const { return activeBufferSize.load(std::memory_order_relaxed); }
    bool isLinked(const QString &source, const QString &left, const QString &right) const;
    bool attachPlayback(const QString &left, const QString &right);
    QString activeSource, activeLeft, activeRight;
private:
    void captureLoop(std::wstring deviceId, int channelIndex, bool exclusive,
                     bool directTune, WinMidiIn *midi, WinObsOutput *obs,
                     RenderCallback render, std::atomic<Frames> &rate,
                     std::atomic<bool> &lost);
    void renderLoop(std::wstring deviceId, int leftCh, int rightCh, bool exclusive,
                    bool hasLoop, WinMidiIn *midi, WinObsOutput *obs,
                    RenderCallback render, std::atomic<Frames> &rate,
                    std::atomic<bool> &lost);

    std::atomic<bool> stopFlag{false};
    std::atomic<bool> running{false};
    std::atomic<bool> hasPlayback{false};
    std::atomic<bool> playbackRequested{false};
    std::atomic<Frames> activeBufferSize{0};
    std::atomic<Frames> captureRate{48000};
    std::atomic<bool> captureReady{false};
    std::atomic<bool> renderReady{false};
    bool tuneOnlyMode = false;
    bool exclusiveMode = false;
    bool usingLoop = false;
    std::wstring pendingPlaybackId;
    int pendingLeftCh = 0, pendingRightCh = 1;
    std::atomic<bool> *lostPtr = nullptr;
    WinMidiIn *midiPtr = nullptr;
    WinObsOutput *obsPtr = nullptr;
    RenderCallback renderFn;
    std::atomic<Frames> *ratePtr = nullptr;

    SpscRing<float, 65536> captureRing;
    void *captureThread = nullptr;
    void *renderThread = nullptr;
    QString lastError;
};

// A check only publishes peaks. Its storage outlives the capture callback.
struct WinInputMeters {
    explicit WinInputMeters(const QStringList &ports) : sources(ports), peaks(ports.size()) {}
    QStringList sources;
    std::vector<std::atomic<float>> peaks;
    std::atomic<unsigned> blocks{0};
    void publish(size_t index, float peak) {
        auto &meter = peaks[index];
        float previous = meter.load(std::memory_order_relaxed);
        while (peak > previous && !meter.compare_exchange_weak(previous, peak, std::memory_order_relaxed)) {}
    }
};

// Direct COM ASIO driver backend.
class AsioBackend {
public:
    AsioBackend();
    ~AsioBackend();
    static QStringList ports(const char *type, unsigned direction);
    static DeviceNames deviceNames();
    static QString inputName(const QString &port);
    QString start(const QString &source, const QString &left, const QString &right,
                  bool hasLoop, bool tuneOnly,
                  WinMidiIn *midi, WinObsOutput *obs,
                  RenderCallback render,
                  std::atomic<Frames> &rate, std::atomic<bool> &lost,
                  WinInputMeters *meters = nullptr);
    void stop();
    bool isRunning() const { return running.load(std::memory_order_acquire); }
    Frames bufferSize() const { return activeBufferSize.load(std::memory_order_relaxed); }
    bool isLinked(const QString &source, const QString &left, const QString &right) const;
    bool attachPlayback(const QString &left, const QString &right);
    QString openControlPanel(const QString &driverName);

    // Invoked by static ASIO C callbacks.
    void onBufferSwitch(long doubleBufferIndex);
    void onSampleRateChange(double newRate);
    long onMessage(long selector, long value, void *message, double *opt);

    QString activeDriver, activeSource, activeLeft, activeRight;
private:
    struct DriverHandle;
    std::unique_ptr<DriverHandle> driver;
    std::atomic<bool> running{false};
    std::atomic<Frames> activeBufferSize{0};
    std::atomic<bool> *lostPtr = nullptr;
    std::atomic<Frames> *ratePtr = nullptr;
    WinMidiIn *midiPtr = nullptr;
    WinObsOutput *obsPtr = nullptr;
    RenderCallback renderFn;
    int inputIndex = -1;
    int leftIndex = -1;
    int rightIndex = -1;
    bool hasLoopMode = false;
    bool tuneOnlyMode = false;
    bool canOutputReady = false;
    std::vector<float> scratchIn, scratchOutL, scratchOutR, scratchObsL, scratchObsR;
    Event scratchEvents[64]{};
    unsigned char scratchMidiBytes[64][3]{};
};

// Unified Windows audio coordinator owned by Engine on _WIN32.
class WinAudioBackend {
public:
    explicit WinAudioBackend(Engine &engine);
    ~WinAudioBackend();

    WinAudioMode mode() const { return currentMode; }
    void setMode(WinAudioMode m);
    bool wasapiExclusive() const { return exclusive; }
    void setWasapiExclusive(bool on);

    QString open();
    QStringList ports(const char *type, unsigned direction);
    static DeviceNames deviceNames();
    QString start(const QString &source, const QString &left, const QString &right,
                  const QString &midi, bool hasLoop, bool tuneOnly);
    void enableRender() { renderEnabled.store(true, std::memory_order_release); }
    void stop();
    bool running() const;
    Frames bufferSize() const;
    bool linked(const QString &source, const QString &left, const QString &right, const QString &midi) const;
    bool connectPlayback(const QString &left, const QString &right);
    bool openAsioControlPanel(const QString &driverName);

    // OBS / secondary loopback output on Windows.
    static QList<WinObsDevice> obsOutputDevices();
    bool routeObs(const QString &deviceId);
    void stopObs();
    bool obsRunning() const { return obsOut.isRunning(); }
    QString obsDevice() const { return obsOut.currentDevice(); }

private:
    Engine &engine;
    std::atomic<bool> renderEnabled{false};
    WinAudioMode currentMode = WinAudioMode::Wasapi;
    bool exclusive = false;
    WinMidiIn midiIn;
    WinObsOutput obsOut;
    WasapiBackend wasapi;
    AsioBackend asio;
    QString activeMidi;
};

// Windows implementation of InputProbe for "Find input".
class WinInputProbe {
public:
    WinInputProbe();
    ~WinInputProbe();
    QString start(const QStringList &sources, WinAudioMode mode, bool exclusive);
    float takePeak(int index);
    bool disconnected() const { return lost.load(std::memory_order_relaxed); }
    unsigned callbacks() const;
    void stop();
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    std::atomic<bool> lost{false};
};

// Global helper for reading the currently selected Windows backend mode from QSettings.
WinAudioMode configuredWinAudioMode();
bool configuredWasapiExclusive();

#endif // _WIN32
