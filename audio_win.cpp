#ifdef _WIN32

#include "audio_win.h"
#include "engine.h"
#include <QSettings>

WinAudioMode configuredWinAudioMode() {
    const QString value = QSettings("Resonance", "Pedalboard").value("audio/backend", "wasapi").toString();
    return value.compare("asio", Qt::CaseInsensitive) == 0 ? WinAudioMode::Asio : WinAudioMode::Wasapi;
}

bool configuredWasapiExclusive() {
    return QSettings("Resonance", "Pedalboard").value("audio/wasapiExclusive", false).toBool();
}

WinAudioBackend::WinAudioBackend(Engine &e) : engine(e) {
    currentMode = configuredWinAudioMode();
    exclusive = configuredWasapiExclusive();
}

WinAudioBackend::~WinAudioBackend() {
    stop();
    stopObs();
}

void WinAudioBackend::setMode(WinAudioMode m) {
    if (currentMode == m) return;
    stop();
    currentMode = m;
    QSettings("Resonance", "Pedalboard").setValue("audio/backend", m == WinAudioMode::Asio ? "asio" : "wasapi");
}

void WinAudioBackend::setWasapiExclusive(bool on) {
    if (exclusive == on) return;
    exclusive = on;
    QSettings("Resonance", "Pedalboard").setValue("audio/wasapiExclusive", on);
    if (currentMode == WinAudioMode::Wasapi && running()) stop();
}

QString WinAudioBackend::open() {
    engine.lost = false;
    return {};
}

QStringList WinAudioBackend::ports(const char *type, unsigned direction) {
    return currentMode == WinAudioMode::Asio
        ? AsioBackend::ports(type, direction)
        : WasapiBackend::ports(type, direction);
}

DeviceNames WinAudioBackend::deviceNames() {
    return configuredWinAudioMode() == WinAudioMode::Asio
        ? AsioBackend::deviceNames()
        : WasapiBackend::deviceNames();
}

QString WinAudioBackend::start(const QString &source, const QString &left, const QString &right,
                               const QString &midi, bool hasLoop, bool tuneOnly) {
    stop();
    activeMidi = midi;
    if (!midi.isEmpty()) {
        // Missing MIDI controller must not prevent guitar playback.
        midiIn.open(midi);
    }
    auto cb = [this](const float *in, float *outL, float *outR,
                     float *obsL, float *obsR,
                     const Event *events, uint32_t eventCount, Frames frames) {
        // Both drivers can call us before start returns the negotiated sample rate.
        if (!renderEnabled.load(std::memory_order_acquire)) {
            for (float *out : {outL, outR, obsL, obsR})
                if (out) std::fill_n(out, frames, 0.f);
            return;
        }
        engine.renderBlock(in, outL, outR, obsL, obsR, events, eventCount, frames);
    };
    QString err;
    if (currentMode == WinAudioMode::Asio) {
        err = asio.start(source, left, right, hasLoop, tuneOnly,
                         midiIn.isOpen() ? &midiIn : nullptr, &obsOut,
                         cb, engine.rate, engine.lost);
    } else {
        err = wasapi.start(source, left, right, exclusive, hasLoop, tuneOnly,
                           midiIn.isOpen() ? &midiIn : nullptr, &obsOut,
                           cb, engine.rate, engine.lost);
    }
    if (!err.isEmpty()) {
        midiIn.close();
        activeMidi.clear();
    }
    return err;
}

void WinAudioBackend::stop() {
    renderEnabled.store(false, std::memory_order_release);
    wasapi.stop();
    asio.stop();
    midiIn.close();
    activeMidi.clear();
}

bool WinAudioBackend::running() const {
    return currentMode == WinAudioMode::Asio ? asio.isRunning() : wasapi.isRunning();
}

Frames WinAudioBackend::bufferSize() const {
    return currentMode == WinAudioMode::Asio ? asio.bufferSize() : wasapi.bufferSize();
}

bool WinAudioBackend::linked(const QString &source, const QString &left, const QString &right, const QString &midi) const {
    const bool audioOk = currentMode == WinAudioMode::Asio
        ? asio.isLinked(source, left, right)
        : wasapi.isLinked(source, left, right);
    if (!audioOk) return false;
    if (midi != activeMidi) return false;
    return true;
}

bool WinAudioBackend::connectPlayback(const QString &left, const QString &right) {
    return currentMode == WinAudioMode::Asio
        ? asio.attachPlayback(left, right)
        : wasapi.attachPlayback(left, right);
}

bool WinAudioBackend::openAsioControlPanel(const QString &driverName) {
    return asio.openControlPanel(driverName).isEmpty();
}

QList<WinObsDevice> WinAudioBackend::obsOutputDevices() {
    return WinObsOutput::enumerateOutputs();
}

bool WinAudioBackend::routeObs(const QString &deviceId) {
    if (deviceId.isEmpty()) {
        stopObs();
        return false;
    }
    if (obsOut.isRunning() && obsOut.currentDevice() == deviceId) return true;
    return obsOut.start(deviceId, engine.rate.load()).isEmpty();
}

void WinAudioBackend::stopObs() {
    obsOut.stop();
}

#endif // _WIN32
