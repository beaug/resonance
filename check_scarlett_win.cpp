// Independent Scarlett check using the Windows wave input API. No Qt, ASIO,
// Resonance capture code, playback, device changes or audio files.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <mmddk.h>
#include <mmdeviceapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cwchar>

namespace {
// Some MinGW releases only forward-declare IAudioMeterInformation.
struct EndpointMeter : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetPeakValue(float *) = 0;
};
constexpr IID meterIID{0xc02216f6,0x8c67,0x4b5b,{0x9d,0,0xd0,8,0xe7,0x3e,0,0x64}};
FILE *logFile = nullptr;
void report(const char *format, ...) {
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    fflush(stdout);
    if (logFile) {
        va_start(args, format);
        vfprintf(logFile, format, args);
        va_end(args);
        fflush(logFile);
    }
}

struct Capture {
    HWAVEIN input = nullptr;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    WAVEHDR headers[4]{};
    short samples[4][1920]{};
    EndpointMeter *meter = nullptr;
    ~Capture() {
        if (input) {
            waveInReset(input);
            for (auto &header : headers)
                if (header.dwFlags & WHDR_PREPARED)
                    waveInUnprepareHeader(input, &header, sizeof header);
            waveInClose(input);
        }
        if (meter) meter->Release();
        if (event) CloseHandle(event);
    }
    void openMeter(UINT index) {
        wchar_t path[512]{};
        if (waveInMessage(reinterpret_cast<HWAVEIN>(UINT_PTR(index)), DRV_QUERYFUNCTIONINSTANCEID,
                          reinterpret_cast<DWORD_PTR>(path), sizeof path)) return;
        IMMDeviceEnumerator *devices = nullptr;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    IID_PPV_ARGS(&devices)))) return;
        IMMDevice *device = nullptr;
        if (SUCCEEDED(devices->GetDevice(path, &device))) {
            device->Activate(meterIID, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&meter));
            device->Release();
        }
        devices->Release();
    }
    MMRESULT run(UINT index) {
        if (!event) return MMSYSERR_ERROR;
        openMeter(index);
        WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
        auto error = waveInOpen(&input, index, &format, reinterpret_cast<DWORD_PTR>(event), 0, CALLBACK_EVENT);
        if (error) return error;
        for (int k = 0; k < 4; ++k) {
            auto &header = headers[k];
            header.lpData = reinterpret_cast<char*>(samples[k]);
            header.dwBufferLength = sizeof samples[k];
            error = waveInPrepareHeader(input, &header, sizeof header);
            if (error) return error;
            error = waveInAddBuffer(input, &header, sizeof header);
            if (error) return error;
        }
        error = waveInStart(input);
        if (error) return error;
        int maxSample = 0, total = 0;
        float maxMeter = -1;
        report("Keep the strings quiet for two seconds.\n");
        for (int second = 1; second <= 10; ++second) {
            if (second == 3) report("\nPLAY NOW - repeat notes for eight seconds.\n");
            int peaks[2]{}, blocks = 0;
            float peak = -1;
            const auto start = GetTickCount64();
            while (GetTickCount64() - start < 1000) {
                WaitForSingleObject(event, 100);
                float value = 0;
                if (meter && SUCCEEDED(meter->GetPeakValue(&value))) peak = std::max(peak, value);
                for (int k = 0; k < 4; ++k) {
                    auto &header = headers[k];
                    if (!(header.dwFlags & WHDR_DONE)) continue;
                    for (DWORD i = 0; i < header.dwBytesRecorded / sizeof(short); ++i)
                        peaks[i % 2] = std::max(peaks[i % 2], std::abs(int(samples[k][i])));
                    ++blocks;
                    error = waveInAddBuffer(input, &header, sizeof header);
                    if (error) return error;
                }
            }
            report("%2ds   Input 1 %5d   Input 2 %5d   Blocks %3d", second, peaks[0], peaks[1], blocks);
            if (peak >= 0) report("   Windows meter %.6f", peak);
            report("\n");
            if (second > 2) {
                total += blocks;
                maxSample = std::max({maxSample, peaks[0], peaks[1]});
                maxMeter = std::max(maxMeter, peak);
            }
        }
        if (!total) report("\nWindows returned no input buffers.\n");
        else if (maxSample || maxMeter > 0) report("\nWindows detected nonzero samples. Check for a rise while playing.\n");
        else report("\nWindows also returned silence. Check Focusrite Control 2 > Preferences > Device > Loopback modes.\n");
        return MMSYSERR_NOERROR;
    }
};

int check() {
    for (UINT i = 0; i < waveInGetNumDevs(); ++i) {
        WAVEINCAPSW caps{};
        if (waveInGetDevCapsW(i, &caps, sizeof caps) || !wcsstr(caps.szPname, L"Focusrite") ||
            !wcsstr(caps.szPname, L"Analogue 1 + 2")) continue;
        report("Focusrite Analogue 1 + 2   /   Windows wave input   /   48 kHz\n");
        Capture capture;
        auto error = capture.run(i);
        if (!error) return 0;
        wchar_t message[256]{};
        waveInGetErrorTextW(error, message, 256);
        report("Windows input failed (%u) %ls\n", error, message);
        return 1;
    }
    report("Focusrite Analogue 1 + 2 is unavailable. No other microphone was opened.\n");
    return 2;
}
}

int main() {
    wchar_t file[MAX_PATH]{};
    const auto length = GetModuleFileNameW(nullptr, file, MAX_PATH);
    if (length && length < MAX_PATH) {
        auto *name = wcsrchr(file, L'\\');
        if (name && name - file + 1 + sizeof(L"scarlett-check.txt") / sizeof(wchar_t) <= MAX_PATH) {
            wcscpy(name + 1, L"scarlett-check.txt");
            logFile = _wfopen(file, L"w");
        }
    }
    report("Scarlett input check   /   No playback or audio saved\n");
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int result = check();
    if (SUCCEEDED(hr)) CoUninitialize();
    if (logFile) {
        fclose(logFile);
        printf("\nResults saved beside this program in scarlett-check.txt.\n");
    }
    printf("\nPress Enter to close.\n");
    getchar();
    return result;
}
