#ifdef _WIN32

#include "asio_min.h"
#include "audio_win.h"
#include <QHash>
#include <QSettings>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace {

struct AsioDriverEntry {
    QString name;
    QString displayName;
    CLSID clsid{};
};

std::atomic<AsioBackend*> gActiveAsio{nullptr};
// Populated on the UI thread when the selected driver is actually opened.
QHash<QString, QString> inputNames;

void asioBufferSwitch(long doubleBufferIndex, ASIOBool /*directProcess*/) {
    if (auto *self = gActiveAsio.load(std::memory_order_acquire))
        self->onBufferSwitch(doubleBufferIndex);
}

void asioSampleRateChanged(ASIOSampleRate sRate) {
    if (auto *self = gActiveAsio.load(std::memory_order_acquire))
        self->onSampleRateChange(sRate);
}

long asioMessageHandler(long selector, long value, void *message, double *opt) {
    if (auto *self = gActiveAsio.load(std::memory_order_acquire))
        return self->onMessage(selector, value, message, opt);
    return 0;
}

ASIOTime *asioBufferSwitchTimeInfo(ASIOTime * /*params*/, long doubleBufferIndex, ASIOBool directProcess) {
    asioBufferSwitch(doubleBufferIndex, directProcess);
    return nullptr;
}

ASIOCallbacks gAsioCallbacks = {
    &asioBufferSwitch,
    &asioSampleRateChanged,
    &asioMessageHandler,
    &asioBufferSwitchTimeInfo
};

QString sanitizeDriverKey(QString name) {
    return name.replace(':', '_').replace('/', '_').replace('\\', '_');
}

QList<AsioDriverEntry> enumerateDrivers() {
    QList<AsioDriverEntry> result;
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0,
                      KEY_READ | KEY_WOW64_64KEY, &root) != ERROR_SUCCESS) {
        return result;
    }
    DWORD index = 0;
    wchar_t subkey[256]{};
    DWORD subkeyLen = 256;
    while (RegEnumKeyExW(root, index++, subkey, &subkeyLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
        HKEY driverKey = nullptr;
        if (RegOpenKeyExW(root, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &driverKey) == ERROR_SUCCESS) {
            wchar_t clsidStr[128]{};
            DWORD clsidSize = sizeof(clsidStr);
            DWORD type = 0;
            CLSID clsid{};
            bool hasClsid = RegQueryValueExW(driverKey, L"CLSID", nullptr, &type,
                                             reinterpret_cast<LPBYTE>(clsidStr), &clsidSize) == ERROR_SUCCESS &&
                            SUCCEEDED(CLSIDFromString(clsidStr, &clsid));
            wchar_t desc[256]{};
            DWORD descSize = sizeof(desc);
            QString display = QString::fromWCharArray(subkey);
            if (RegQueryValueExW(driverKey, L"Description", nullptr, &type,
                                 reinterpret_cast<LPBYTE>(desc), &descSize) == ERROR_SUCCESS) {
                QString d = QString::fromWCharArray(desc).trimmed();
                if (!d.isEmpty()) display = d;
            }
            if (hasClsid) {
                result.append({sanitizeDriverKey(QString::fromWCharArray(subkey)), display, clsid});
            }
            RegCloseKey(driverKey);
        }
        subkeyLen = 256;
    }
    RegCloseKey(root);
    return result;
}

bool parseAsioPort(const QString &port, QString &driverName, int &channelIndex) {
    const int sep = port.indexOf(':');
    if (sep <= 5 || !port.startsWith("ASIO_")) return false;
    driverName = port.mid(5, sep - 5);
    const QString ch = port.mid(sep + 1);
    const int us = ch.lastIndexOf('_');
    bool ok = false;
    int num = (us >= 0 ? ch.mid(us + 1) : ch).toInt(&ok);
    if (!ok || num <= 0) return false;
    channelIndex = num - 1;
    return true;
}

bool supportedType(ASIOSampleType type) {
    return (type >= ASIOSTInt16LSB && type <= ASIOSTFloat64LSB) ||
           (type >= ASIOSTInt32LSB16 && type <= ASIOSTInt32LSB24);
}

void convertFromAsio(const void *src, ASIOSampleType type, float *dst, Frames frames) {
    if (!src) {
        std::fill_n(dst, frames, 0.f);
        return;
    }
    switch (type) {
    case ASIOSTFloat32LSB:
        std::memcpy(dst, src, frames * sizeof(float));
        break;
    case ASIOSTFloat64LSB: {
        const auto *s = static_cast<const double*>(src);
        for (Frames i = 0; i < frames; ++i) dst[i] = static_cast<float>(s[i]);
        break;
    }
    case ASIOSTInt16LSB: {
        const auto *s = static_cast<const int16_t*>(src);
        for (Frames i = 0; i < frames; ++i) dst[i] = static_cast<float>(s[i]) / 32768.f;
        break;
    }
    case ASIOSTInt24LSB: {
        const auto *p = static_cast<const uint8_t*>(src);
        for (Frames i = 0; i < frames; ++i, p += 3) {
            int32_t v = (int32_t(p[0]) << 8) | (int32_t(p[1]) << 16) | (int32_t(p[2]) << 24);
            dst[i] = static_cast<float>(v) / 2147483648.f;
        }
        break;
    }
    case ASIOSTInt32LSB: {
        const auto *s = static_cast<const int32_t*>(src);
        for (Frames i = 0; i < frames; ++i) dst[i] = static_cast<float>(s[i]) / 2147483648.f;
        break;
    }
    case ASIOSTInt32LSB16: {
        const auto *s = static_cast<const int32_t*>(src);
        for (Frames i = 0; i < frames; ++i) dst[i] = static_cast<float>(s[i]) / 32768.f;
        break;
    }
    case ASIOSTInt32LSB18: {
        const auto *s = static_cast<const int32_t*>(src);
        for (Frames i = 0; i < frames; ++i) dst[i] = static_cast<float>(s[i]) / 131072.f;
        break;
    }
    case ASIOSTInt32LSB20: {
        const auto *s = static_cast<const int32_t*>(src);
        for (Frames i = 0; i < frames; ++i) dst[i] = static_cast<float>(s[i]) / 524288.f;
        break;
    }
    case ASIOSTInt32LSB24: {
        const auto *s = static_cast<const int32_t*>(src);
        for (Frames i = 0; i < frames; ++i) dst[i] = static_cast<float>(s[i]) / 8388608.f;
        break;
    }
    default:
        std::fill_n(dst, frames, 0.f);
        break;
    }
}

void convertToAsio(const float *src, void *dst, ASIOSampleType type, Frames frames) {
    if (!dst) return;
    switch (type) {
    case ASIOSTFloat32LSB: {
        auto *d = static_cast<float*>(dst);
        for (Frames i = 0; i < frames; ++i) d[i] = std::clamp(src[i], -1.f, 1.f);
        break;
    }
    case ASIOSTFloat64LSB: {
        auto *d = static_cast<double*>(dst);
        for (Frames i = 0; i < frames; ++i) d[i] = std::clamp<double>(src[i], -1.0, 1.0);
        break;
    }
    case ASIOSTInt16LSB: {
        auto *d = static_cast<int16_t*>(dst);
        for (Frames i = 0; i < frames; ++i)
            d[i] = static_cast<int16_t>(std::lrint(std::clamp(src[i] * 32767.f, -32768.f, 32767.f)));
        break;
    }
    case ASIOSTInt24LSB: {
        auto *p = static_cast<uint8_t*>(dst);
        for (Frames i = 0; i < frames; ++i, p += 3) {
            int32_t v = static_cast<int32_t>(std::llround(std::clamp(double(src[i]) * 8388607.0, -8388608.0, 8388607.0)));
            p[0] = static_cast<uint8_t>(v & 0xFF);
            p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
            p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        }
        break;
    }
    case ASIOSTInt32LSB: {
        auto *d = static_cast<int32_t*>(dst);
        for (Frames i = 0; i < frames; ++i)
            d[i] = static_cast<int32_t>(std::llround(std::clamp(double(src[i]) * 2147483647.0, -2147483648.0, 2147483647.0)));
        break;
    }
    case ASIOSTInt32LSB16: {
        auto *d = static_cast<int32_t*>(dst);
        for (Frames i = 0; i < frames; ++i)
            d[i] = static_cast<int32_t>(std::lrint(std::clamp(src[i] * 32767.f, -32768.f, 32767.f)));
        break;
    }
    case ASIOSTInt32LSB18: {
        auto *d = static_cast<int32_t*>(dst);
        for (Frames i = 0; i < frames; ++i)
            d[i] = static_cast<int32_t>(std::lrint(std::clamp(src[i] * 131071.f, -131072.f, 131071.f)));
        break;
    }
    case ASIOSTInt32LSB20: {
        auto *d = static_cast<int32_t*>(dst);
        for (Frames i = 0; i < frames; ++i)
            d[i] = static_cast<int32_t>(std::lrint(std::clamp(src[i] * 524287.f, -524288.f, 524287.f)));
        break;
    }
    case ASIOSTInt32LSB24: {
        auto *d = static_cast<int32_t*>(dst);
        for (Frames i = 0; i < frames; ++i)
            d[i] = static_cast<int32_t>(std::llround(std::clamp(double(src[i]) * 8388607.0, -8388608.0, 8388607.0)));
        break;
    }
    default:
        break;
    }
}

int cachedChannels(const QString &driverName, bool input) {
    QSettings s("Resonance", "Pedalboard");
    const QString key = QString("asio/channels/%1/%2").arg(driverName, input ? "in" : "out");
    return std::clamp(s.value(key, input ? 4 : 2).toInt(), 1, 32);
}

void saveChannelCount(const QString &driverName, bool input, int count) {
    QSettings s("Resonance", "Pedalboard");
    const QString key = QString("asio/channels/%1/%2").arg(driverName, input ? "in" : "out");
    s.setValue(key, std::clamp(count, 1, 32));
}

} // namespace

struct AsioBackend::DriverHandle {
    IASIO *iface = nullptr;
    bool buffersCreated = false;
    bool started = false;
    long numInputs = 0;
    long numOutputs = 0;
    long bufferSize = 0;
    std::vector<ASIOBufferInfo> infos;
    std::vector<ASIOSampleType> types;
    WinInputMeters *meters = nullptr;
    int inputSlot = -1;
    int leftSlot = -1;
    int rightSlot = -1;

    ~DriverHandle() {
        if (iface) {
            if (started) iface->stop();
            if (buffersCreated) iface->disposeBuffers();
            iface->Release();
            iface = nullptr;
        }
    }
};

AsioBackend::AsioBackend() = default;

AsioBackend::~AsioBackend() {
    stop();
}

QString AsioBackend::inputName(const QString &port) {
    return inputNames.value(port);
}

QStringList AsioBackend::ports(const char *type, unsigned direction) {
    if (std::strcmp(type, Midi) == 0) return WinMidiIn::enumerate();
    const bool capture = (direction & Output) != 0;
    QStringList result;
    for (const auto &drv : enumerateDrivers()) {
        const int count = cachedChannels(drv.name, capture);
        const QString prefix = capture ? "capture_" : "playback_";
        for (int i = 0; i < count; ++i)
            result << QString("ASIO_%1:%2%3").arg(drv.name, prefix).arg(i + 1);
    }
    return result;
}

DeviceNames AsioBackend::deviceNames() {
    DeviceNames names;
    for (const auto &drv : enumerateDrivers()) {
        const QString client = "ASIO_" + drv.name;
        const QString label = drv.displayName + " (ASIO)";
        names.inputs[client] = label;
        names.outputs[client] = label;
        const int inCount = cachedChannels(drv.name, true);
        const int outCount = cachedChannels(drv.name, false);
        for (int i = 0; i < inCount; ++i)
            names.inputs[QString("%1:capture_%2").arg(client).arg(i + 1)] = label;
        for (int i = 0; i < outCount; ++i)
            names.outputs[QString("%1:playback_%2").arg(client).arg(i + 1)] = label;
    }
    return names;
}

bool AsioBackend::isLinked(const QString &source, const QString &left, const QString &right) const {
    if (!running.load(std::memory_order_acquire)) return false;
    if (!source.isEmpty() && source != activeSource) return false;
    if (!left.isEmpty() && left != activeLeft) return false;
    if (!right.isEmpty() && right != activeRight) return false;
    return true;
}

bool AsioBackend::attachPlayback(const QString &left, const QString &right) {
    if (!running.load(std::memory_order_acquire) || left.isEmpty() || !driver) return false;
    QString drv;
    int lCh = 0, rCh = 1;
    if (!parseAsioPort(left, drv, lCh)) return false;
    if (drv != activeDriver) return false;
    if (!right.isEmpty()) parseAsioPort(right, drv, rCh);
    else rCh = lCh;
    // Only possible immediately if the playback channels were already registered.
    for (size_t i = 0; i < driver->infos.size(); ++i) {
        if (!driver->infos[i].isInput && driver->infos[i].channelNum == lCh)
            driver->leftSlot = int(i);
        if (!driver->infos[i].isInput && driver->infos[i].channelNum == rCh)
            driver->rightSlot = int(i);
    }
    if (driver->leftSlot >= 0) {
        activeLeft = left;
        activeRight = right;
        leftIndex = lCh;
        rightIndex = rCh;
        tuneOnlyMode = false;
        return true;
    }
    return false;
}

QString AsioBackend::start(const QString &source, const QString &left, const QString &right,
                           bool hasLoop, bool tuneOnly,
                           WinMidiIn *midi, WinObsOutput *obs,
                           RenderCallback render,
                           std::atomic<Frames> &rate, std::atomic<bool> &lost,
                           WinInputMeters *meters) {
    stop();

    QString inDriver, outDriver;
    int inCh = -1, lCh = -1, rCh = -1;
    if (!hasLoop && !parseAsioPort(source, inDriver, inCh))
        return "Invalid ASIO input port.";
    if (!left.isEmpty() && !parseAsioPort(left, outDriver, lCh))
        return "Invalid ASIO output port.";
    if (!right.isEmpty()) {
        QString rDrv;
        if (!parseAsioPort(right, rDrv, rCh) || rDrv != outDriver)
            return "Invalid ASIO output pair.";
    } else {
        rCh = lCh;
    }
    if (!inDriver.isEmpty() && !outDriver.isEmpty() && inDriver != outDriver)
        return "ASIO requires input and output to use the same driver.";

    const QString targetDriver = !outDriver.isEmpty() ? outDriver : inDriver;
    if (targetDriver.isEmpty()) return "Select an ASIO device.";

    const auto drivers = enumerateDrivers();
    auto it = std::find_if(drivers.begin(), drivers.end(),
                           [&](const auto &d) { return d.name == targetDriver; });
    if (it == drivers.end()) return "ASIO driver not found.";

    auto h = std::make_unique<DriverHandle>();
    HRESULT hr = CoCreateInstance(it->clsid, nullptr, CLSCTX_INPROC_SERVER,
                                  it->clsid, reinterpret_cast<void**>(&h->iface));
    if (FAILED(hr) || !h->iface) {
        return QString("Could not load ASIO driver %1.").arg(it->displayName);
    }
    if (!h->iface->init(GetForegroundWindow())) {
        char msg[256]{};
        h->iface->getErrorMessage(msg);
        return msg[0] ? QString::fromLocal8Bit(msg)
                      : QString("ASIO driver %1 failed to initialize.").arg(it->displayName);
    }

    if (h->iface->getChannels(&h->numInputs, &h->numOutputs) != ASE_OK) {
        return "ASIO driver failed to report channels.";
    }
    if (h->numInputs > 0) saveChannelCount(targetDriver, true, int(h->numInputs));
    if (h->numOutputs > 0) saveChannelCount(targetDriver, false, int(h->numOutputs));
    if (!hasLoop && inCh >= h->numInputs)
        return QString("ASIO input %1 is unavailable. This driver has %2 inputs.").arg(inCh + 1).arg(h->numInputs);
    if (lCh >= h->numOutputs || rCh >= h->numOutputs)
        return "ASIO output unavailable. Refresh devices and select an output.";
    for (long i = 0; i < std::min(32L, h->numInputs); ++i) {
        ASIOChannelInfo info{};
        info.channel = i;
        info.isInput = ASIOTrue;
        const QString port = QString("ASIO_%1:capture_%2").arg(targetDriver).arg(i + 1);
        inputNames.remove(port);
        if (h->iface->getChannelInfo(&info) == ASE_OK) {
            info.name[sizeof(info.name)-1] = 0;
            inputNames.insert(port, QString::fromLocal8Bit(info.name).trimmed());
        }
    }

    long minSize = 0, maxSize = 0, prefSize = 0, gran = 0;
    if (h->iface->getBufferSize(&minSize, &maxSize, &prefSize, &gran) != ASE_OK || prefSize <= 0) {
        return "ASIO driver failed to report buffer size.";
    }
    h->bufferSize = prefSize;

    ASIOSampleRate sr = 48000.0;
    if (h->iface->getSampleRate(&sr) != ASE_OK || sr < 8000.0) {
        sr = 48000.0;
        h->iface->setSampleRate(sr);
    }
    rate.store(Frames(std::llround(sr)), std::memory_order_release);
    if (obs) obs->setSourceRate(Frames(std::llround(sr)));

    // Register only the channels we actually need.
    if (meters) {
        h->meters = meters;
        for (const auto &port : meters->sources) {
            QString name;
            int channel = -1;
            if (!parseAsioPort(port, name, channel) || name != targetDriver || channel >= h->numInputs)
                return "ASIO inputs changed. Refresh devices and run Find input again.";
            h->infos.push_back({ASIOTrue, channel, {nullptr, nullptr}});
        }
    } else if (!hasLoop) {
        h->inputSlot = int(h->infos.size());
        h->infos.push_back({ASIOTrue, inCh, {nullptr, nullptr}});
    }
    if (lCh >= 0 && lCh < h->numOutputs) {
        h->leftSlot = int(h->infos.size());
        h->infos.push_back({ASIOFalse, lCh, {nullptr, nullptr}});
    }
    if (rCh >= 0 && rCh < h->numOutputs && rCh != lCh) {
        h->rightSlot = int(h->infos.size());
        h->infos.push_back({ASIOFalse, rCh, {nullptr, nullptr}});
    } else {
        h->rightSlot = h->leftSlot;
    }
    if (h->infos.empty()) {
        return "No valid ASIO channels selected.";
    }

    ASIOError err = h->iface->createBuffers(h->infos.data(), long(h->infos.size()),
                                            h->bufferSize, &gAsioCallbacks);
    if (err != ASE_OK)
        return QString("ASIO could not allocate audio buffers (%1).").arg(err);
    h->buffersCreated = true;
    h->types.resize(h->infos.size());
    for (size_t i = 0; i < h->infos.size(); ++i) {
        ASIOChannelInfo info{};
        info.channel = h->infos[i].channelNum;
        info.isInput = h->infos[i].isInput;
        if (h->iface->getChannelInfo(&info) != ASE_OK)
            return "Could not determine the ASIO channel format.";
        if (!supportedType(info.type))
            return QString("Unsupported ASIO sample format (%1).").arg(info.type);
        if (!h->infos[i].buffers[0] || !h->infos[i].buffers[1])
            return "ASIO driver returned an empty buffer pointer.";
        h->types[i] = info.type;
    }
    canOutputReady = h->leftSlot >= 0 && h->iface->outputReady() == ASE_OK;

    scratchIn.assign(size_t(h->bufferSize), 0.f);
    scratchOutL.assign(size_t(h->bufferSize), 0.f);
    scratchOutR.assign(size_t(h->bufferSize), 0.f);
    scratchObsL.assign(size_t(h->bufferSize), 0.f);
    scratchObsR.assign(size_t(h->bufferSize), 0.f);

    driver = std::move(h);
    activeDriver = targetDriver;
    activeSource = source;
    activeLeft = left;
    activeRight = right;
    inputIndex = inCh;
    leftIndex = lCh;
    rightIndex = rCh;
    hasLoopMode = hasLoop;
    tuneOnlyMode = tuneOnly;
    midiPtr = midi;
    obsPtr = obs;
    renderFn = std::move(render);
    ratePtr = &rate;
    lostPtr = &lost;
    activeBufferSize.store(Frames(driver->bufferSize), std::memory_order_relaxed);

    running.store(true, std::memory_order_release);
    gActiveAsio.store(this, std::memory_order_release);
    if (driver->iface->start() != ASE_OK) {
        stop();
        return "ASIO driver failed to start.";
    }
    driver->started = true;
    return {};
}

void AsioBackend::stop() {
    running.store(false, std::memory_order_release);
    AsioBackend *expected = this;
    gActiveAsio.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    // Let any callback already in progress finish before resetting its storage.
    if (driver && driver->started) {
        driver->iface->stop();
        driver->started = false;
    }
    driver.reset();
    activeBufferSize.store(0, std::memory_order_relaxed);
    activeDriver.clear();
    activeSource.clear();
    activeLeft.clear();
    activeRight.clear();
}

void AsioBackend::onBufferSwitch(long doubleBufferIndex) {
    if (!running.load(std::memory_order_acquire) || !driver) return;
    const Frames n = Frames(driver->bufferSize);
    const int bufIdx = (doubleBufferIndex != 0) ? 1 : 0;

    if (auto *meters = driver->meters) {
        for (size_t i = 0; i < driver->infos.size(); ++i) {
            convertFromAsio(driver->infos[i].buffers[bufIdx], driver->types[i], scratchIn.data(), n);
            float peak = 0.f;
            for (float sample : scratchIn)
                if (std::isfinite(sample)) peak = std::max(peak, std::abs(sample));
            meters->publish(i, peak);
        }
        meters->blocks.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    if (hasLoopMode || driver->inputSlot < 0) {
        std::fill_n(scratchIn.data(), n, 0.f);
    } else {
        const auto &info = driver->infos[driver->inputSlot];
        convertFromAsio(info.buffers[bufIdx], driver->types[driver->inputSlot], scratchIn.data(), n);
    }

    const uint32_t eventCount = midiPtr ? midiPtr->drain(scratchEvents, 64, scratchMidiBytes) : 0;
    const bool sendObs = obsPtr && obsPtr->isRunning();
    if (renderFn) {
        renderFn(scratchIn.data(),
                 driver->leftSlot >= 0 ? scratchOutL.data() : nullptr,
                 driver->rightSlot >= 0 ? scratchOutR.data() : nullptr,
                 sendObs ? scratchObsL.data() : nullptr,
                 sendObs ? scratchObsR.data() : nullptr,
                 scratchEvents, eventCount, n);
    } else {
        std::fill_n(scratchOutL.data(), n, 0.f);
        std::fill_n(scratchOutR.data(), n, 0.f);
    }

    if (sendObs) obsPtr->pushStereo(scratchObsL.data(), scratchObsR.data(), n);

    if (driver->leftSlot >= 0) {
        const auto &info = driver->infos[driver->leftSlot];
        convertToAsio(scratchOutL.data(), info.buffers[bufIdx], driver->types[driver->leftSlot], n);
    }
    if (driver->rightSlot >= 0 && driver->rightSlot != driver->leftSlot) {
        const auto &info = driver->infos[driver->rightSlot];
        convertToAsio(scratchOutR.data(), info.buffers[bufIdx], driver->types[driver->rightSlot], n);
    }
    if (canOutputReady && driver->iface) driver->iface->outputReady();
}

void AsioBackend::onSampleRateChange(double newRate) {
    if (newRate >= 8000.0 && ratePtr) {
        const Frames r = Frames(std::llround(newRate));
        ratePtr->store(r, std::memory_order_release);
        if (obsPtr) obsPtr->setSourceRate(r);
    }
}

long AsioBackend::onMessage(long selector, long value, void * /*message*/, double * /*opt*/) {
    switch (selector) {
    case kAsioSelectorSupported:
        return (value == kAsioEngineVersion || value == kAsioResetRequest ||
                value == kAsioResyncRequest || value == kAsioLatenciesChanged ||
                value == kAsioSupportsTimeInfo) ? 1 : 0;
    case kAsioEngineVersion:
        return 2;
    case kAsioSupportsTimeInfo:
        return 1;
    case kAsioResetRequest:
    case kAsioResyncRequest:
        if (lostPtr) lostPtr->store(true, std::memory_order_release);
        return 1;
    case kAsioLatenciesChanged:
        return 1;
    default:
        return 0;
    }
}

QString AsioBackend::openControlPanel(const QString &driverName) {
    if (driver && driver->iface && (driverName.isEmpty() || driverName == activeDriver || driverName == "ASIO_" + activeDriver)) {
        driver->iface->controlPanel();
        return {};
    }
    const auto drivers = enumerateDrivers();
    auto it = driverName.isEmpty()
        ? drivers.begin()
        : std::find_if(drivers.begin(), drivers.end(),
                       [&](const auto &d) { return d.name == driverName || ("ASIO_" + d.name) == driverName; });
    if (it == drivers.end()) return "No ASIO driver found.";
    IASIO *iface = nullptr;
    if (FAILED(CoCreateInstance(it->clsid, nullptr, CLSCTX_INPROC_SERVER,
                                it->clsid, reinterpret_cast<void**>(&iface))) || !iface) {
        return QString("Could not load ASIO driver %1.").arg(it->displayName);
    }
    if (iface->init(GetForegroundWindow())) iface->controlPanel();
    iface->Release();
    return {};
}

#endif // _WIN32
