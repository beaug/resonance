#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <ksmedia.h>
#include <propsys.h>

#include "audio_win.h"
#include "probe.h"
#include <QScopeGuard>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

namespace {

// PKEY_Device_FriendlyName {a45c254e-df1c-4efd-8020-67d146a850e0}, 14
constexpr PROPERTYKEY kFriendlyNameKey = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
    14
};

// Lightweight RAII wrapper for COM interfaces.
template <typename T>
struct ComPtr {
    T *ptr = nullptr;
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr &operator=(const ComPtr&) = delete;
    ComPtr(ComPtr &&other) noexcept : ptr(other.ptr) { other.ptr = nullptr; }
    ComPtr &operator=(ComPtr &&other) noexcept {
        if (this != &other) { reset(); ptr = other.ptr; other.ptr = nullptr; }
        return *this;
    }
    void reset(T *p = nullptr) {
        if (ptr) ptr->Release();
        ptr = p;
    }
    T **put() { reset(); return &ptr; }
    T *operator->() const { return ptr; }
    T *get() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

struct CoInit {
    bool shouldUninit = false;
    explicit CoInit(DWORD model = COINIT_MULTITHREADED) {
        HRESULT hr = CoInitializeEx(nullptr, model);
        shouldUninit = SUCCEEDED(hr);
    }
    ~CoInit() {
        if (shouldUninit) CoUninitialize();
    }
};

struct MMCSSGuard {
    HANDLE task = nullptr;
    explicit MMCSSGuard(const wchar_t *name = L"Pro Audio") {
        DWORD index = 0;
        task = AvSetMmThreadCharacteristicsW(name, &index);
        if (task) AvSetMmThreadPriority(task, AVRT_PRIORITY_CRITICAL);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    }
    ~MMCSSGuard() {
        if (task) AvRevertMmThreadCharacteristics(task);
    }
};

struct SampleFormatInfo {
    bool isFloat = false;
    int bits = 32;        // container bits (16, 24, 32)
    int validBits = 32;   // significant bits
    int channels = 2;
    int blockAlign = 8;
    Frames sampleRate = 48000;
};

SampleFormatInfo parseFormat(const WAVEFORMATEX *wf) {
    SampleFormatInfo info{};
    if (!wf) return info;
    info.channels = std::max<int>(1, wf->nChannels);
    info.sampleRate = wf->nSamplesPerSec ? wf->nSamplesPerSec : 48000;
    info.bits = wf->wBitsPerSample;
    info.validBits = wf->wBitsPerSample;
    info.blockAlign = wf->nBlockAlign;
    if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        info.isFloat = true;
    } else if (wf->wFormatTag == WAVE_FORMAT_PCM) {
        info.isFloat = false;
    } else if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
               wf->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
        const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf);
        info.isFloat = IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
        if (ext->Samples.wValidBitsPerSample > 0)
            info.validBits = ext->Samples.wValidBitsPerSample;
    }
    return info;
}

float readSample(const uint8_t *frame, int ch, const SampleFormatInfo &fmt) {
    if (ch < 0 || ch >= fmt.channels) return 0.f;
    const int bytesPerSample = fmt.bits / 8;
    const uint8_t *p = frame + ch * bytesPerSample;
    if (fmt.isFloat && fmt.bits == 32) {
        float v = 0.f;
        std::memcpy(&v, p, sizeof(float));
        return v;
    }
    if (fmt.bits == 16) {
        int16_t v = 0;
        std::memcpy(&v, p, sizeof(int16_t));
        return static_cast<float>(v) / 32768.f;
    }
    if (fmt.bits == 24) {
        int32_t v = (static_cast<int32_t>(p[0]) << 8) |
                    (static_cast<int32_t>(p[1]) << 16) |
                    (static_cast<int32_t>(p[2]) << 24);
        return static_cast<float>(v) / 2147483648.f;
    }
    if (fmt.bits == 32) {
        int32_t v = 0;
        std::memcpy(&v, p, sizeof(int32_t));
        return static_cast<float>(v) / 2147483648.f;
    }
    return 0.f;
}

void writeSample(uint8_t *frame, int ch, float sample, const SampleFormatInfo &fmt) {
    if (ch < 0 || ch >= fmt.channels) return;
    sample = std::clamp(sample, -1.f, 1.f);
    const int bytesPerSample = fmt.bits / 8;
    uint8_t *p = frame + ch * bytesPerSample;
    if (fmt.isFloat && fmt.bits == 32) {
        std::memcpy(p, &sample, sizeof(float));
        return;
    }
    if (fmt.bits == 16) {
        int16_t v = static_cast<int16_t>(std::lrint(std::clamp(sample * 32767.f, -32768.f, 32767.f)));
        std::memcpy(p, &v, sizeof(int16_t));
        return;
    }
    if (fmt.bits == 24) {
        int32_t v = static_cast<int32_t>(std::llround(std::clamp(double(sample) * 8388607.0, -8388608.0, 8388607.0)));
        p[0] = static_cast<uint8_t>(v & 0xFF);
        p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        return;
    }
    if (fmt.bits == 32) {
        int32_t v = static_cast<int32_t>(std::llround(std::clamp(double(sample) * 2147483647.0, -2147483648.0, 2147483647.0)));
        std::memcpy(p, &v, sizeof(int32_t));
    }
}

QString endpointId(IMMDevice *dev) {
    LPWSTR raw = nullptr;
    if (FAILED(dev->GetId(&raw)) || !raw) return {};
    QString id = QString::fromWCharArray(raw);
    CoTaskMemFree(raw);
    return id;
}

QString endpointName(IMMDevice *dev) {
    ComPtr<IPropertyStore> store;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, store.put()))) return {};
    PROPVARIANT var;
    PropVariantInit(&var);
    QString name;
    if (SUCCEEDED(store->GetValue(kFriendlyNameKey, &var)) && var.vt == VT_LPWSTR && var.pwszVal)
        name = QString::fromWCharArray(var.pwszVal);
    PropVariantClear(&var);
    return name;
}

int endpointChannels(IMMDevice *dev) {
    ComPtr<IAudioClient> client;
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void**>(client.put())))) return 2;
    WAVEFORMATEX *wf = nullptr;
    if (FAILED(client->GetMixFormat(&wf)) || !wf) return 2;
    int ch = std::clamp<int>(wf->nChannels, 1, 16);
    CoTaskMemFree(wf);
    return ch;
}

struct EndpointEntry {
    QString id;
    QString name;
    int channels = 2;
};

QList<EndpointEntry> enumEndpoints(EDataFlow flow) {
    QList<EndpointEntry> result;
    CoInit co(COINIT_APARTMENTTHREADED);
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(enumerator.put())))) return result;
    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, collection.put())))
        return result;
    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, dev.put()))) continue;
        QString id = endpointId(dev.get());
        if (id.isEmpty()) continue;
        QString name = endpointName(dev.get());
        if (name.isEmpty()) name = id;
        result.append({id, name, endpointChannels(dev.get())});
    }
    return result;
}

bool parsePort(const QString &port, std::wstring &deviceId, int &channelIndex) {
    const int sep = port.indexOf(':');
    if (sep <= 0) return false;
    deviceId = port.left(sep).toStdWString();
    const QString ch = port.mid(sep + 1);
    const int underscore = ch.lastIndexOf('_');
    bool ok = false;
    int num = (underscore >= 0 ? ch.mid(underscore + 1) : ch).toInt(&ok);
    if (!ok || num <= 0) return false;
    channelIndex = num - 1;
    return true;
}

QString wasapiError(HRESULT hr, const QString &message) {
    if (hr == E_ACCESSDENIED)
        return "WASAPI access denied. Check Windows microphone access for desktop apps (0x80070005).";
    if (hr == AUDCLNT_E_DEVICE_IN_USE)
        return "WASAPI device in use. Close other audio apps or try Shared mode.";
    return message + QString(" (0x%1)").arg(quint32(hr), 8, 16, QChar('0'));
}

// GetNextPacketSize only works in shared mode. Exclusive event streams
// supply one whole buffer per event. Shared streams can queue several.
template<class Consume>
HRESULT readPackets(IAudioCaptureClient *capture, bool exclusive, Consume consume) {
    do {
        BYTE *data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        HRESULT hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if (hr == AUDCLNT_S_BUFFER_EMPTY) return S_OK;
        if (FAILED(hr)) return hr;
        if (frames) consume((flags & AUDCLNT_BUFFERFLAGS_SILENT) ? nullptr : data, frames);
        hr = capture->ReleaseBuffer(frames);
        if (FAILED(hr) || !frames) return hr;
    } while (!exclusive);
    return S_OK;
}

// Initializes an IAudioClient for either low-latency shared mode (IAudioClient3
// with fallback to standard IAudioClient shared mode) or exclusive mode.
HRESULT initAudioClient(IMMDevice *device, bool exclusive, HANDLE eventHandle,
                        ComPtr<IAudioClient> &outClient, WAVEFORMATEX *&outFormat,
                        Frames &outPeriodFrames, QString &error, bool capture = false) {
    outClient.reset();
    outFormat = nullptr;
    outPeriodFrames = 0;

    HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                  reinterpret_cast<void**>(outClient.put()));
    if (FAILED(hr) || !outClient) {
        error = "Could not activate WASAPI device.";
        return hr;
    }

    WAVEFORMATEX *mix = nullptr;
    hr = outClient->GetMixFormat(&mix);
    if (FAILED(hr) || !mix) {
        error = "Could not query device format.";
        return hr;
    }

    if (!exclusive) {
        // Shared mode: prefer IAudioClient3 low-latency period if supported.
        ComPtr<IAudioClient3> client3;
        hr = outClient->QueryInterface(__uuidof(IAudioClient3),
                                       reinterpret_cast<void**>(client3.put()));
        if (SUCCEEDED(hr) && client3) {
            // Avoid speech processing on instrument inputs where the driver
            // supports raw capture. Keep the standard shared fallback below.
            if (capture) {
                AudioClientProperties properties{};
                properties.cbSize = sizeof(properties);
                properties.eCategory = AudioCategory_Other;
                properties.Options = AUDCLNT_STREAMOPTIONS_RAW;
                client3->SetClientProperties(&properties);
            }
            UINT32 defaultPeriod = 0, fundamentalPeriod = 0, minPeriod = 0, maxPeriod = 0;
            hr = client3->GetSharedModeEnginePeriod(mix, &defaultPeriod, &fundamentalPeriod,
                                                    &minPeriod, &maxPeriod);
            if (SUCCEEDED(hr) && minPeriod > 0) {
                hr = client3->InitializeSharedAudioStream(
                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK, minPeriod, mix, nullptr);
                if (SUCCEEDED(hr)) {
                    hr = outClient->SetEventHandle(eventHandle);
                    if (SUCCEEDED(hr)) {
                        outFormat = mix;
                        outPeriodFrames = minPeriod;
                        return S_OK;
                    }
                }
            }
            // Retry with an unconfigured client, including when raw mode or
            // the requested engine period is unavailable on this endpoint.
            client3.reset();
            outClient.reset();
            device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void**>(outClient.put()));
        }
        // Standard shared mode fallback.
        if (!outClient) {
            CoTaskMemFree(mix);
            error = "Could not re-open WASAPI device.";
            return E_FAIL;
        }
        REFERENCE_TIME defaultDur = 0, minDur = 0;
        outClient->GetDevicePeriod(&defaultDur, &minDur);
        hr = outClient->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                   AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                   0, 0, mix, nullptr);
        if (FAILED(hr)) {
            CoTaskMemFree(mix);
            error = "Could not initialize WASAPI shared stream.";
            return hr;
        }
        hr = outClient->SetEventHandle(eventHandle);
        if (FAILED(hr)) {
            CoTaskMemFree(mix);
            error = "Could not bind WASAPI event handle.";
            return hr;
        }
        UINT32 bufFrames = 0;
        outClient->GetBufferSize(&bufFrames);
        outPeriodFrames = bufFrames ? bufFrames : Frames(defaultDur * mix->nSamplesPerSec / 10000000);
        outFormat = mix;
        return S_OK;
    }

    // Exclusive mode: probe closest supported format (prefer mix format, then 48k/44.1k PCM).
    WAVEFORMATEX *chosen = nullptr;
    auto tryFormat = [&](const WAVEFORMATEX *candidate) -> bool {
        if (outClient->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, candidate, nullptr) == S_OK) {
            size_t bytes = sizeof(WAVEFORMATEX) + candidate->cbSize;
            chosen = static_cast<WAVEFORMATEX*>(CoTaskMemAlloc(bytes));
            if (chosen) {
                std::memcpy(chosen, candidate, bytes);
                return true;
            }
        }
        return false;
    };

    if (!tryFormat(mix)) {
        // Try standard 48kHz / 44.1kHz stereo/multi-channel PCM formats.
        const WORD ch = mix->nChannels;
        for (DWORD sr : {mix->nSamplesPerSec, DWORD(48000), DWORD(44100)}) {
            for (WORD bits : {WORD(32), WORD(24), WORD(16)}) {
                WAVEFORMATEXTENSIBLE ext{};
                ext.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
                ext.Format.nChannels = ch;
                ext.Format.nSamplesPerSec = sr;
                ext.Format.wBitsPerSample = bits;
                ext.Format.nBlockAlign = WORD(ch * (bits / 8));
                ext.Format.nAvgBytesPerSec = sr * ext.Format.nBlockAlign;
                ext.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
                if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix->cbSize >= ext.Format.cbSize)
                    ext.dwChannelMask = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix)->dwChannelMask;
                ext.Samples.wValidBitsPerSample = bits;
                ext.SubFormat = (bits == 32) ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : KSDATAFORMAT_SUBTYPE_PCM;
                if (tryFormat(&ext.Format)) break;
                if (bits == 32) {
                    ext.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
                    if (tryFormat(&ext.Format)) break;
                    ext.Samples.wValidBitsPerSample = 24;
                    if (tryFormat(&ext.Format)) break;
                }
            }
            if (chosen) break;
        }
    }
    CoTaskMemFree(mix);
    if (!chosen) {
        error = "Device rejected WASAPI exclusive formats.";
        return AUDCLNT_E_UNSUPPORTED_FORMAT;
    }

    REFERENCE_TIME defaultDur = 0, minDur = 0;
    outClient->GetDevicePeriod(&defaultDur, &minDur);
    REFERENCE_TIME duration = minDur > 0 ? minDur : 100000; // 10 ms fallback

    hr = outClient->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                               AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                               duration, duration, chosen, nullptr);
    if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        UINT32 alignedFrames = 0;
        hr = outClient->GetBufferSize(&alignedFrames);
        if (SUCCEEDED(hr) && alignedFrames > 0) {
            duration = static_cast<REFERENCE_TIME>(
                10000000.0 * alignedFrames / chosen->nSamplesPerSec + 0.5);
            outClient.reset();
            hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                  reinterpret_cast<void**>(outClient.put()));
            if (SUCCEEDED(hr) && outClient) {
                hr = outClient->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                           AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                           duration, duration, chosen, nullptr);
            }
        }
    }
    if (FAILED(hr)) {
        CoTaskMemFree(chosen);
        error = "Could not initialize WASAPI exclusive mode (device may be in use).";
        return hr;
    }
    hr = outClient->SetEventHandle(eventHandle);
    if (FAILED(hr)) {
        CoTaskMemFree(chosen);
        error = "Could not bind WASAPI exclusive event handle.";
        return hr;
    }
    UINT32 bufFrames = 0;
    outClient->GetBufferSize(&bufFrames);
    outFormat = chosen;
    outPeriodFrames = bufFrames;
    return S_OK;
}

bool isLikelyVirtualCable(const QString &name) {
    const QString lower = name.toLower();
    return lower.contains("cable input") || lower.contains("vb-audio") ||
           lower.contains("voicemeeter") || lower.contains("virtual audio") ||
           lower.contains("hi-fi cable");
}

} // namespace

// ---------------------------------------------------------------------------
// WasapiBackend
// ---------------------------------------------------------------------------

QStringList WasapiBackend::ports(const char *type, unsigned direction) {
    if (std::strcmp(type, Midi) == 0) return WinMidiIn::enumerate();
    const bool capture = (direction & Output) != 0;
    const auto endpoints = enumEndpoints(capture ? eCapture : eRender);
    QStringList result;
    for (const auto &ep : endpoints) {
        const QString prefix = capture ? "capture_" : "playback_";
        for (int i = 0; i < ep.channels; ++i)
            result << QString("%1:%2%3").arg(ep.id, prefix).arg(i + 1);
    }
    return result;
}

DeviceNames WasapiBackend::deviceNames() {
    DeviceNames names;
    for (const auto &ep : enumEndpoints(eCapture)) {
        names.inputs[ep.id] = ep.name;
        for (int i = 0; i < ep.channels; ++i)
            names.inputs[QString("%1:capture_%2").arg(ep.id).arg(i + 1)] = ep.name;
    }
    for (const auto &ep : enumEndpoints(eRender)) {
        names.outputs[ep.id] = ep.name;
        for (int i = 0; i < ep.channels; ++i)
            names.outputs[QString("%1:playback_%2").arg(ep.id).arg(i + 1)] = ep.name;
    }
    return names;
}

WasapiBackend::~WasapiBackend() {
    stop();
}

bool WasapiBackend::isLinked(const QString &source, const QString &left, const QString &right) const {
    if (!running.load(std::memory_order_acquire)) return false;
    if (!source.isEmpty() && source != activeSource) return false;
    if (!left.isEmpty() && left != activeLeft) return false;
    if (!right.isEmpty() && right != activeRight) return false;
    return true;
}

bool WasapiBackend::attachPlayback(const QString &left, const QString &right) {
    if (!running.load(std::memory_order_acquire) || left.isEmpty() || left == right) return false;
    if (hasPlayback.load(std::memory_order_acquire) && left == activeLeft && right == activeRight)
        return true;
    std::wstring devId;
    int lCh = 0, rCh = 1;
    if (!parsePort(left, devId, lCh)) return false;
    if (!right.isEmpty()) {
        std::wstring rDev;
        parsePort(right, rDev, rCh);
    } else {
        rCh = lCh;
    }
    if (renderThread) return false;
    pendingPlaybackId = devId;
    pendingLeftCh = lCh;
    pendingRightCh = rCh;
    activeLeft = left;
    activeRight = right;
    renderReady.store(false, std::memory_order_release);
    auto *t = new std::thread([this, devId, lCh, rCh] {
        renderLoop(devId, lCh, rCh, exclusiveMode, usingLoop, midiPtr, obsPtr, renderFn, *ratePtr, *lostPtr);
        renderReady.store(true, std::memory_order_release);
    });
    renderThread = t;
    for (int i = 0; i < 150 && !renderReady.load(std::memory_order_acquire) && running.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (hasPlayback.load(std::memory_order_acquire)) {
        playbackRequested.store(true, std::memory_order_release);
        return true;
    }
    // A late start after timeout must also be stopped before joining.
    stop();
    lostPtr->store(true, std::memory_order_release);
    return false;
}

QString WasapiBackend::start(const QString &source, const QString &left, const QString &right,
                             bool exclusive, bool hasLoop, bool tuneOnly,
                             WinMidiIn *midi, WinObsOutput *obs,
                             RenderCallback render,
                             std::atomic<Frames> &rate, std::atomic<bool> &lost) {
    stop();
    if ((!hasLoop && source.isEmpty()) || (!tuneOnly && left.isEmpty()))
        return "Select an input and output device.";

    lastError.clear();
    stopFlag.store(false, std::memory_order_release);
    captureReady.store(false, std::memory_order_release);
    renderReady.store(false, std::memory_order_release);
    hasPlayback.store(false, std::memory_order_release);
    playbackRequested.store(!left.isEmpty(), std::memory_order_release);
    captureRing.clear();

    activeSource = source;
    activeLeft = left;
    activeRight = right;
    tuneOnlyMode = tuneOnly;
    exclusiveMode = exclusive;
    usingLoop = hasLoop;
    midiPtr = midi;
    obsPtr = obs;
    renderFn = std::move(render);
    ratePtr = &rate;
    lostPtr = &lost;

    const bool directTune = tuneOnly && left.isEmpty();

    if (!hasLoop) {
        std::wstring capId;
        int capCh = 0;
        if (!parsePort(source, capId, capCh))
            return "Invalid WASAPI input port.";
        captureThread = new std::thread([this, capId, capCh, exclusive, directTune, midi, obs, &rate, &lost] {
            captureLoop(capId, capCh, exclusive, directTune, midi, obs, renderFn, rate, lost);
            captureReady.store(true, std::memory_order_release);
        });
        for (int i = 0; i < 200 && !captureReady.load(std::memory_order_acquire); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const bool ready = captureReady.load(std::memory_order_acquire);
        if (!ready || !lastError.isEmpty()) {
            QString err = !ready ? "Timed out opening WASAPI input." : lastError;
            stop();
            return err;
        }
    } else {
        captureReady.store(true, std::memory_order_release);
    }

    if (!left.isEmpty()) {
        std::wstring renId;
        int lCh = 0, rCh = 1;
        if (!parsePort(left, renId, lCh)) {
            stop();
            return "Invalid WASAPI output port.";
        }
        if (!right.isEmpty()) {
            std::wstring rDev;
            parsePort(right, rDev, rCh);
        } else {
            rCh = lCh;
        }
        renderThread = new std::thread([this, renId, lCh, rCh, exclusive, hasLoop, midi, obs, &rate, &lost] {
            renderLoop(renId, lCh, rCh, exclusive, hasLoop, midi, obs, renderFn, rate, lost);
            renderReady.store(true, std::memory_order_release);
        });
        for (int i = 0; i < 200 && !renderReady.load(std::memory_order_acquire); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const bool ready = renderReady.load(std::memory_order_acquire);
        if (!ready || !lastError.isEmpty()) {
            QString err = !ready ? "Timed out opening WASAPI output." : lastError;
            stop();
            return err;
        }
    }

    running.store(true, std::memory_order_release);
    return {};
}

void WasapiBackend::stop() {
    stopFlag.store(true, std::memory_order_release);
    running.store(false, std::memory_order_release);
    if (captureThread) {
        auto *t = static_cast<std::thread*>(captureThread);
        if (t->joinable()) t->join();
        delete t;
        captureThread = nullptr;
    }
    if (renderThread) {
        auto *t = static_cast<std::thread*>(renderThread);
        if (t->joinable()) t->join();
        delete t;
        renderThread = nullptr;
    }
    hasPlayback.store(false, std::memory_order_release);
    captureRing.clear();
    activeBufferSize.store(0, std::memory_order_relaxed);
    activeSource.clear();
    activeLeft.clear();
    activeRight.clear();
}

void WasapiBackend::captureLoop(std::wstring deviceId, int channelIndex, bool exclusive,
                                bool directTune, WinMidiIn * /*midi*/, WinObsOutput * /*obs*/,
                                RenderCallback render, std::atomic<Frames> &rate,
                                std::atomic<bool> &lost) {
    CoInit co(COINIT_MULTITHREADED);
    MMCSSGuard mmcss;

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(enumerator.put())))) {
        lastError = "Could not create MMDeviceEnumerator.";
        return;
    }
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDevice(deviceId.c_str(), device.put())) || !device) {
        lastError = "Selected input device is unavailable.";
        return;
    }
    HANDLE eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!eventHandle) {
        lastError = "Could not create capture event.";
        return;
    }

    ComPtr<IAudioClient> client;
    WAVEFORMATEX *wf = nullptr;
    Frames period = 0;
    QString err;
    HRESULT hr = initAudioClient(device.get(), exclusive, eventHandle, client, wf, period, err, true);
    if (FAILED(hr) || !client || !wf) {
        CloseHandle(eventHandle);
        lastError = wasapiError(hr, err);
        return;
    }

    ComPtr<IAudioCaptureClient> capture;
    hr = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(capture.put()));
    if (FAILED(hr) || !capture) {
        CoTaskMemFree(wf);
        CloseHandle(eventHandle);
        lastError = "Could not obtain WASAPI capture client.";
        return;
    }

    const SampleFormatInfo fmt = parseFormat(wf);
    CoTaskMemFree(wf);
    if (channelIndex < 0 || channelIndex >= fmt.channels) {
        CloseHandle(eventHandle);
        lastError = "Selected WASAPI input channel is unavailable. Refresh devices.";
        return;
    }
    captureRate.store(fmt.sampleRate, std::memory_order_release);
    if (directTune) {
        rate.store(fmt.sampleRate, std::memory_order_release);
        activeBufferSize.store(period, std::memory_order_relaxed);
    }

    hr = client->Start();
    if (FAILED(hr)) {
        CloseHandle(eventHandle);
        lastError = wasapiError(hr, "Could not start WASAPI capture.");
        return;
    }

    std::vector<float> mono(std::max<Frames>(period, 1024) * 4);
    captureReady.store(true, std::memory_order_release);

    while (!stopFlag.load(std::memory_order_acquire)) {
        DWORD wait = WaitForSingleObject(eventHandle, 100);
        if (stopFlag.load(std::memory_order_acquire)) break;
        if (wait != WAIT_OBJECT_0) continue;

        hr = readPackets(capture.get(), exclusive, [&](const BYTE *data, UINT32 framesRead) {
            if (framesRead > mono.size()) mono.resize(framesRead);
            if (!data) {
                std::fill_n(mono.data(), framesRead, 0.f);
            } else {
                for (UINT32 i = 0; i < framesRead; ++i)
                    mono[i] = readSample(data + size_t(i) * fmt.blockAlign, channelIndex, fmt);
            }

            if (directTune && !hasPlayback.load(std::memory_order_acquire) && render) {
                render(mono.data(), nullptr, nullptr, nullptr, nullptr, nullptr, 0, framesRead);
            } else {
                // Only the render thread may advance the ring's read cursor.
                captureRing.pushMany(mono.data(), framesRead);
            }
        });
        if (FAILED(hr)) {
            lost.store(true, std::memory_order_release);
            break;
        }
    }

    client->Stop();
    CloseHandle(eventHandle);
}

void WasapiBackend::renderLoop(std::wstring deviceId, int leftCh, int rightCh, bool exclusive,
                               bool hasLoop, WinMidiIn *midi, WinObsOutput *obs,
                               RenderCallback render, std::atomic<Frames> &rate,
                               std::atomic<bool> &lost) {
    CoInit co(COINIT_MULTITHREADED);
    MMCSSGuard mmcss;

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(enumerator.put())))) {
        lastError = "Could not create MMDeviceEnumerator.";
        return;
    }
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDevice(deviceId.c_str(), device.put())) || !device) {
        lastError = "Selected output device is unavailable.";
        return;
    }
    HANDLE eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!eventHandle) {
        lastError = "Could not create render event.";
        return;
    }

    ComPtr<IAudioClient> client;
    WAVEFORMATEX *wf = nullptr;
    Frames period = 0;
    QString err;
    HRESULT hr = initAudioClient(device.get(), exclusive, eventHandle, client, wf, period, err);
    if (FAILED(hr) || !client || !wf) {
        CloseHandle(eventHandle);
        lastError = wasapiError(hr, err);
        return;
    }

    ComPtr<IAudioRenderClient> renderClient;
    hr = client->GetService(__uuidof(IAudioRenderClient),
                            reinterpret_cast<void**>(renderClient.put()));
    if (FAILED(hr) || !renderClient) {
        CoTaskMemFree(wf);
        CloseHandle(eventHandle);
        lastError = "Could not obtain WASAPI render client.";
        return;
    }

    UINT32 bufferFrameCount = 0;
    client->GetBufferSize(&bufferFrameCount);

    const SampleFormatInfo fmt = parseFormat(wf);
    CoTaskMemFree(wf);
    rate.store(fmt.sampleRate, std::memory_order_release);
    if (obs) obs->setSourceRate(fmt.sampleRate);
    activeBufferSize.store(period ? period : bufferFrameCount, std::memory_order_relaxed);

    // Pre-fill initial silence to avoid startup crackle.
    {
        BYTE *initial = nullptr;
        if (SUCCEEDED(renderClient->GetBuffer(bufferFrameCount, &initial)) && initial) {
            std::memset(initial, 0, size_t(bufferFrameCount) * fmt.blockAlign);
            renderClient->ReleaseBuffer(bufferFrameCount, AUDCLNT_BUFFERFLAGS_SILENT);
        }
    }

    hr = client->Start();
    if (FAILED(hr)) {
        CloseHandle(eventHandle);
        lastError = "Could not start WASAPI playback.";
        return;
    }

    const size_t blockCap = std::max<size_t>(bufferFrameCount, 2048);
    std::vector<float> inBuf(blockCap, 0.f);
    std::vector<float> outL(blockCap, 0.f);
    std::vector<float> outR(blockCap, 0.f);
    std::vector<float> obsL(blockCap, 0.f);
    std::vector<float> obsR(blockCap, 0.f);
    std::vector<float> resampleSrc;
    Event events[64]{};
    unsigned char midiBytes[64][3]{};
    double resamplePos = 0.0;
    float lastSample = 0.f;

    hasPlayback.store(true, std::memory_order_release);
    renderReady.store(true, std::memory_order_release);

    while (!stopFlag.load(std::memory_order_acquire)) {
        DWORD wait = WaitForSingleObject(eventHandle, 100);
        if (stopFlag.load(std::memory_order_acquire)) break;
        if (wait != WAIT_OBJECT_0) continue;

        UINT32 padding = 0;
        if (exclusive) {
            padding = 0;
        } else {
            hr = client->GetCurrentPadding(&padding);
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                lost.store(true, std::memory_order_release);
                break;
            }
            if (FAILED(hr)) continue;
        }

        const UINT32 framesToWrite = exclusive ? bufferFrameCount : (bufferFrameCount - padding);
        if (framesToWrite == 0) continue;

        BYTE *dst = nullptr;
        hr = renderClient->GetBuffer(framesToWrite, &dst);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
            lost.store(true, std::memory_order_release);
            break;
        }
        if (FAILED(hr) || !dst) continue;

        if (framesToWrite > inBuf.size()) {
            inBuf.resize(framesToWrite);
            outL.resize(framesToWrite);
            outR.resize(framesToWrite);
            obsL.resize(framesToWrite);
            obsR.resize(framesToWrite);
        }

        if (hasLoop) {
            std::fill_n(inBuf.data(), framesToWrite, 0.f);
        } else {
            const Frames capRate = captureRate.load(std::memory_order_relaxed);
            const size_t maxDrift = std::max<size_t>(framesToWrite * 6, 4096);
            if (capRate == fmt.sampleRate || capRate == 0) {
                const size_t avail = captureRing.availableRead();
                if (avail > maxDrift)
                    captureRing.discard(avail - framesToWrite * 2);
                const size_t got = captureRing.popMany(inBuf.data(), framesToWrite);
                if (got < framesToWrite)
                    std::fill(inBuf.begin() + got, inBuf.begin() + framesToWrite, 0.f);
            } else {
                // Lightweight linear resampling when capture and render devices
                // run at different shared-mode sample rates.
                const double step = double(capRate) / double(fmt.sampleRate);
                const size_t needed = size_t(std::ceil(framesToWrite * step)) + 2;
                if (resampleSrc.size() < needed) resampleSrc.resize(needed);
                const size_t avail = captureRing.availableRead();
                if (avail > maxDrift) captureRing.discard(avail - needed * 2);
                const size_t got = captureRing.popMany(resampleSrc.data(), needed);
                if (got == 0) {
                    std::fill_n(inBuf.data(), framesToWrite, 0.f);
                } else {
                    for (UINT32 i = 0; i < framesToWrite; ++i) {
                        const size_t idx = size_t(resamplePos);
                        const float frac = float(resamplePos - idx);
                        const float a = (idx < got) ? resampleSrc[idx] : lastSample;
                        const float b = (idx + 1 < got) ? resampleSrc[idx + 1] : a;
                        inBuf[i] = std::lerp(a, b, frac);
                        resamplePos += step;
                    }
                    lastSample = resampleSrc[got - 1];
                    resamplePos -= std::floor(resamplePos);
                }
            }
        }

        const uint32_t eventCount = midi ? midi->drain(events, 64, midiBytes) : 0;
        if (render) {
            render(inBuf.data(), outL.data(), outR.data(),
                   obs && obs->isRunning() ? obsL.data() : nullptr,
                   obs && obs->isRunning() ? obsR.data() : nullptr,
                   events, eventCount, framesToWrite);
        } else {
            std::fill_n(outL.data(), framesToWrite, 0.f);
            std::fill_n(outR.data(), framesToWrite, 0.f);
        }

        if (obs && obs->isRunning())
            obs->pushStereo(obsL.data(), obsR.data(), framesToWrite);

        std::memset(dst, 0, size_t(framesToWrite) * fmt.blockAlign);
        const int lCh = std::clamp(leftCh, 0, fmt.channels - 1);
        const int rCh = std::clamp(rightCh, 0, fmt.channels - 1);
        for (UINT32 i = 0; i < framesToWrite; ++i) {
            uint8_t *frame = dst + size_t(i) * fmt.blockAlign;
            writeSample(frame, lCh, outL[i], fmt);
            if (rCh != lCh) writeSample(frame, rCh, outR[i], fmt);
        }

        renderClient->ReleaseBuffer(framesToWrite, 0);
    }

    hasPlayback.store(false, std::memory_order_release);
    client->Stop();
    CloseHandle(eventHandle);
}

// ---------------------------------------------------------------------------
// WinObsOutput (secondary WASAPI render stream for virtual audio cable / OBS)
// ---------------------------------------------------------------------------

QList<WinObsDevice> WinObsOutput::enumerateOutputs() {
    QList<WinObsDevice> result;
    for (const auto &ep : enumEndpoints(eRender)) {
        result.append({ep.id, ep.name, isLikelyVirtualCable(ep.name)});
    }
    std::stable_sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
        return a.virtualCable > b.virtualCable;
    });
    return result;
}

WinObsOutput::~WinObsOutput() {
    stop();
}

QString WinObsOutput::start(const QString &deviceId, Frames srcRate) {
    stop();
    if (deviceId.isEmpty()) return "Select an OBS loopback output device.";
    sourceRate.store(srcRate ? srcRate : 48000, std::memory_order_relaxed);
    stopFlag.store(false, std::memory_order_release);
    startError.clear();
    ringL.clear();
    ringR.clear();
    activeDevice = deviceId;
    const std::wstring wid = deviceId.toStdWString();
    auto *t = new std::thread([this, wid] { runThread(wid); });
    threadHandle = t;
    for (int i = 0; i < 150 && !running.load(std::memory_order_acquire) && startError.isEmpty(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (!startError.isEmpty() || !running.load(std::memory_order_acquire)) {
        QString err = startError.isEmpty() ? "Timed out opening OBS output." : startError;
        stop();
        return err;
    }
    return {};
}

void WinObsOutput::stop() {
    stopFlag.store(true, std::memory_order_release);
    running.store(false, std::memory_order_release);
    if (threadHandle) {
        auto *t = static_cast<std::thread*>(threadHandle);
        if (t->joinable()) t->join();
        delete t;
        threadHandle = nullptr;
    }
    ringL.clear();
    ringR.clear();
    activeDevice.clear();
}

void WinObsOutput::pushStereo(const float *left, const float *right, Frames frames) {
    if (!running.load(std::memory_order_acquire)) return;
    if (ringL.availableWrite() < frames) ringL.discard(frames);
    if (ringR.availableWrite() < frames) ringR.discard(frames);
    ringL.pushMany(left, frames);
    ringR.pushMany(right, frames);
}

void WinObsOutput::runThread(std::wstring deviceId) {
    CoInit co(COINIT_MULTITHREADED);
    MMCSSGuard mmcss;

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(enumerator.put())))) {
        startError = "Could not create MMDeviceEnumerator.";
        return;
    }
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDevice(deviceId.c_str(), device.put())) || !device) {
        startError = "Selected OBS output device was not found.";
        return;
    }
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ev) {
        startError = "Could not create OBS output event.";
        return;
    }
    ComPtr<IAudioClient> client;
    WAVEFORMATEX *wf = nullptr;
    Frames period = 0;
    QString err;
    if (FAILED(initAudioClient(device.get(), false, ev, client, wf, period, err)) || !client || !wf) {
        CloseHandle(ev);
        startError = err;
        return;
    }
    ComPtr<IAudioRenderClient> rc;
    if (FAILED(client->GetService(__uuidof(IAudioRenderClient),
                                  reinterpret_cast<void**>(rc.put()))) || !rc) {
        CoTaskMemFree(wf);
        CloseHandle(ev);
        startError = "Could not open OBS render client.";
        return;
    }
    UINT32 bufFrames = 0;
    client->GetBufferSize(&bufFrames);
    const SampleFormatInfo fmt = parseFormat(wf);
    CoTaskMemFree(wf);
    if (FAILED(client->Start())) {
        CloseHandle(ev);
        startError = "Could not start OBS output stream.";
        return;
    }

    std::vector<float> tmpL(std::max<size_t>(bufFrames, 2048), 0.f);
    std::vector<float> tmpR(std::max<size_t>(bufFrames, 2048), 0.f);
    std::vector<float> srcBufL, srcBufR;
    double resamplePos = 0.0;
    float lastL = 0.f, lastR = 0.f;
    running.store(true, std::memory_order_release);

    while (!stopFlag.load(std::memory_order_acquire)) {
        DWORD wait = WaitForSingleObject(ev, 100);
        if (stopFlag.load(std::memory_order_acquire)) break;
        if (wait != WAIT_OBJECT_0) continue;
        UINT32 padding = 0;
        if (FAILED(client->GetCurrentPadding(&padding))) break;
        const UINT32 avail = bufFrames - padding;
        if (avail == 0) continue;
        BYTE *dst = nullptr;
        if (FAILED(rc->GetBuffer(avail, &dst)) || !dst) continue;
        if (avail > tmpL.size()) {
            tmpL.resize(avail);
            tmpR.resize(avail);
        }
        const Frames srcRateVal = sourceRate.load(std::memory_order_relaxed);
        const size_t maxDrift = std::max<size_t>(avail * 6, 8192);
        if (srcRateVal == 0 || srcRateVal == fmt.sampleRate) {
            if (ringL.availableRead() > maxDrift) {
                ringL.discard(ringL.availableRead() - avail * 2);
                ringR.discard(ringR.availableRead() - avail * 2);
            }
            const size_t gotL = ringL.popMany(tmpL.data(), avail);
            const size_t gotR = ringR.popMany(tmpR.data(), avail);
            if (gotL < avail) std::fill(tmpL.begin() + gotL, tmpL.begin() + avail, 0.f);
            if (gotR < avail) std::fill(tmpR.begin() + gotR, tmpR.begin() + avail, 0.f);
        } else {
            const double step = double(srcRateVal) / double(fmt.sampleRate);
            const size_t needed = size_t(std::ceil(avail * step)) + 2;
            if (srcBufL.size() < needed) { srcBufL.resize(needed); srcBufR.resize(needed); }
            if (ringL.availableRead() > maxDrift) {
                ringL.discard(ringL.availableRead() - needed * 2);
                ringR.discard(ringR.availableRead() - needed * 2);
            }
            const size_t got = std::min(ringL.popMany(srcBufL.data(), needed),
                                        ringR.popMany(srcBufR.data(), needed));
            if (got == 0) {
                std::fill_n(tmpL.data(), avail, 0.f);
                std::fill_n(tmpR.data(), avail, 0.f);
            } else {
                for (UINT32 i = 0; i < avail; ++i) {
                    const size_t idx = size_t(resamplePos);
                    const float frac = float(resamplePos - idx);
                    const float aL = idx < got ? srcBufL[idx] : lastL;
                    const float bL = idx + 1 < got ? srcBufL[idx + 1] : aL;
                    const float aR = idx < got ? srcBufR[idx] : lastR;
                    const float bR = idx + 1 < got ? srcBufR[idx + 1] : aR;
                    tmpL[i] = std::lerp(aL, bL, frac);
                    tmpR[i] = std::lerp(aR, bR, frac);
                    resamplePos += step;
                }
                lastL = srcBufL[got - 1];
                lastR = srcBufR[got - 1];
                resamplePos -= std::floor(resamplePos);
            }
        }
        std::memset(dst, 0, size_t(avail) * fmt.blockAlign);
        for (UINT32 i = 0; i < avail; ++i) {
            uint8_t *frame = dst + size_t(i) * fmt.blockAlign;
            writeSample(frame, 0, tmpL[i], fmt);
            if (fmt.channels > 1) writeSample(frame, 1, tmpR[i], fmt);
        }
        rc->ReleaseBuffer(avail, 0);
    }

    running.store(false, std::memory_order_release);
    client->Stop();
    CloseHandle(ev);
}

// ---------------------------------------------------------------------------
// WinInputProbe
// ---------------------------------------------------------------------------

struct WinInputProbe::Impl {
    WinInputMeters meters;
    std::atomic<Frames> rate{0};
    std::unique_ptr<AsioBackend> asio;
    std::atomic<bool> stopFlag{false};
    std::unique_ptr<std::thread> thread;
    QString error;
    std::atomic<bool> ready{false};
    explicit Impl(const QStringList &sources) : meters(sources) {}
};

WinInputProbe::WinInputProbe() = default;

WinInputProbe::~WinInputProbe() {
    stop();
}

float WinInputProbe::takePeak(int index) {
    if (!impl || index < 0 || index >= int(impl->meters.peaks.size())) return 0.f;
    return impl->meters.peaks[index].exchange(0.f, std::memory_order_relaxed);
}

unsigned WinInputProbe::callbacks() const {
    return impl ? impl->meters.blocks.load(std::memory_order_relaxed) : 0;
}

void WinInputProbe::stop() {
    if (!impl) return;
    impl->stopFlag.store(true, std::memory_order_release);
    if (impl->thread && impl->thread->joinable()) impl->thread->join();
    impl.reset();
}

QString WinInputProbe::start(const QStringList &sources, WinAudioMode mode, bool exclusive) {
    stop();
    if (sources.isEmpty()) return "Choose a capture device first.";
    lost.store(false, std::memory_order_release);
    impl = std::make_unique<Impl>(sources);
    if (mode == WinAudioMode::Asio) {
        impl->asio = std::make_unique<AsioBackend>();
        return impl->asio->start(sources.first(), {}, {}, false, true, nullptr, nullptr, {},
                                 impl->rate, lost, &impl->meters);
    }
    std::wstring devId;
    int firstCh = 0;
    if (!parsePort(sources[0], devId, firstCh))
        return "Invalid capture port.";

    std::vector<int> channels;
    channels.reserve(sources.size());
    for (const auto &s : sources) {
        std::wstring d;
        int ch = 0;
        if (!parsePort(s, d, ch) || d != devId) return "Invalid WASAPI input selection.";
        channels.push_back(ch);
    }

    impl->thread = std::make_unique<std::thread>([this, devId, channels, exclusive] {
        // Publish startup failure only after the worker finishes writing its message.
        auto finished = qScopeGuard([this]{ impl->ready.store(true, std::memory_order_release); });
        CoInit co(COINIT_MULTITHREADED);
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    __uuidof(IMMDeviceEnumerator),
                                    reinterpret_cast<void**>(enumerator.put())))) {
            impl->error = "Cannot connect to WASAPI.";
            return;
        }
        ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDevice(devId.c_str(), device.put())) || !device) {
            impl->error = "Cannot open selected capture device.";
            return;
        }
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!ev) {
            impl->error = "Cannot create probe event.";
            return;
        }
        ComPtr<IAudioClient> client;
        WAVEFORMATEX *wf = nullptr;
        Frames period = 0;
        QString err;
        HRESULT hr = initAudioClient(device.get(), exclusive, ev, client, wf, period, err, true);
        if (FAILED(hr) || !client || !wf) {
            CloseHandle(ev);
            impl->error = wasapiError(hr, err);
            return;
        }
        ComPtr<IAudioCaptureClient> cap;
        if (FAILED(client->GetService(__uuidof(IAudioCaptureClient),
                                      reinterpret_cast<void**>(cap.put()))) || !cap) {
            CoTaskMemFree(wf);
            CloseHandle(ev);
            impl->error = "Cannot create input meters.";
            return;
        }
        const SampleFormatInfo fmt = parseFormat(wf);
        CoTaskMemFree(wf);
        if (*std::max_element(channels.begin(), channels.end()) >= fmt.channels) {
            CloseHandle(ev);
            impl->error = "WASAPI inputs changed. Refresh devices and run Find input again.";
            return;
        }
        hr = client->Start();
        if (FAILED(hr)) {
            CloseHandle(ev);
            impl->error = wasapiError(hr, "Cannot start input probe.");
            return;
        }
        impl->ready.store(true, std::memory_order_release);
        while (!impl->stopFlag.load(std::memory_order_acquire)) {
            if (WaitForSingleObject(ev, 100) != WAIT_OBJECT_0) continue;
            hr = readPackets(cap.get(), exclusive, [&](const BYTE *data, UINT32 frames) {
                if (data) {
                    for (size_t i = 0; i < channels.size(); ++i) {
                        const int ch = channels[i];
                        float peak = 0.f;
                        for (UINT32 f = 0; f < frames; ++f) {
                            const float v = readSample(data + size_t(f) * fmt.blockAlign, ch, fmt);
                            if (std::isfinite(v)) peak = std::max(peak, std::abs(v));
                        }
                        impl->meters.publish(i, peak);
                    }
                }
                impl->meters.blocks.fetch_add(1, std::memory_order_relaxed);
            });
            if (FAILED(hr)) {
                lost.store(true, std::memory_order_release);
                break;
            }
        }
        client->Stop();
        CloseHandle(ev);
    });

    for (int i = 0; i < 150 && !impl->ready.load(std::memory_order_acquire); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const bool ready = impl->ready.load(std::memory_order_acquire);
    if (!ready || !impl->error.isEmpty()) {
        QString err = !ready ? "Timed out starting input probe." : impl->error;
        stop();
        return err;
    }
    return {};
}

#endif // _WIN32
