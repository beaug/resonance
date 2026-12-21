#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include "audio_win.h"
#include <QHash>

QStringList WinMidiIn::enumerate() {
    QStringList result;
    QHash<QString, int> counts;
    const UINT count = midiInGetNumDevs();
    for (UINT i = 0; i < count; ++i) {
        MIDIINCAPSW caps{};
        if (midiInGetDevCapsW(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
        QString name = QString::fromWCharArray(caps.szPname).trimmed();
        if (name.isEmpty()) name = QString("MIDI In %1").arg(i + 1);
        const int seen = ++counts[name];
        if (seen > 1) name += QString(" (%1)").arg(seen);
        result << name;
    }
    return result;
}

WinMidiIn::~WinMidiIn() {
    close();
}

void CALLBACK WinMidiIn::midiCallback(void * /*hMidiIn*/, unsigned int msg,
                                      uintptr_t instance, uintptr_t param1, uintptr_t /*param2*/) {
    if (msg != MIM_DATA) return;
    auto *self = reinterpret_cast<WinMidiIn*>(instance);
    if (!self) return;
    const DWORD raw = static_cast<DWORD>(param1);
    const uint8_t status = static_cast<uint8_t>(raw & 0xFFu);
    const uint8_t type = status & 0xF0u;
    if (type != 0x90u && type != 0xB0u && type != 0xC0u) return;
    MidiMsg m{};
    m.size = (type == 0xC0u) ? 2 : 3;
    m.data[0] = status;
    m.data[1] = static_cast<uint8_t>((raw >> 8) & 0x7Fu);
    m.data[2] = static_cast<uint8_t>((raw >> 16) & 0x7Fu);
    self->queue.push(m);
}

QString WinMidiIn::open(const QString &portName) {
    close();
    if (portName.isEmpty()) return {};
    const QStringList names = enumerate();
    const int idx = names.indexOf(portName);
    if (idx < 0) return "MIDI device not found.";
    HMIDIIN h = nullptr;
    MMRESULT res = midiInOpen(&h, static_cast<UINT>(idx),
                              reinterpret_cast<DWORD_PTR>(&WinMidiIn::midiCallback),
                              reinterpret_cast<DWORD_PTR>(this),
                              CALLBACK_FUNCTION);
    if (res != MMSYSERR_NOERROR || !h) return "Could not open MIDI input.";
    queue.clear();
    res = midiInStart(h);
    if (res != MMSYSERR_NOERROR) {
        midiInClose(h);
        return "Could not start MIDI input.";
    }
    handle = h;
    openedPort = portName;
    active = true;
    return {};
}

void WinMidiIn::close() {
    if (!handle) {
        active = false;
        openedPort.clear();
        return;
    }
    auto h = static_cast<HMIDIIN>(handle);
    handle = nullptr;
    active = false;
    openedPort.clear();
    midiInStop(h);
    midiInReset(h);
    midiInClose(h);
    queue.clear();
}

uint32_t WinMidiIn::drain(Event *out, uint32_t maxEvents, unsigned char (*scratch)[3]) {
    uint32_t count = 0;
    MidiMsg msg{};
    while (count < maxEvents && queue.pop(msg)) {
        scratch[count][0] = msg.data[0];
        scratch[count][1] = msg.data[1];
        scratch[count][2] = msg.data[2];
        out[count].time = 0;
        out[count].size = msg.size;
        out[count].buffer = scratch[count];
        ++count;
    }
    return count;
}

#endif // _WIN32
