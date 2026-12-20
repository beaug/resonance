#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <QString>

struct Pitch {
    double hz=0;
    int note=-1;
    double cents=0;
    QString name(bool flats=false) const;
};

struct TuningTarget {
    int stringIndex=-1, note=-1;
    double cents=0;
};

struct GuitarTuning {
    const char *name;
    std::array<int,6> notes; // MIDI notes from lowest to highest string
    bool flats=false;
    TuningTarget target(Pitch pitch,int locked=-1) const;
};

inline constexpr GuitarTuning guitarTunings[]={
    {"Standard", {40,45,50,55,59,64}},
    {"E Flat",   {39,44,49,54,58,63},true},
    {"Drop D",   {38,45,50,55,59,64}},
    {"Drop C",   {36,43,48,53,57,62}},
    {"Open C",   {36,43,48,55,60,64}}
};

// One writer (audio callback), one reader (GUI timer). Only the GUI computes pitch.
class Tuner {
public:
    void push(const float *input,uint32_t frames);
    void clear();
    Pitch read(uint32_t rate);
private:
    static constexpr uint32_t capacity=65536;
    std::array<float,capacity> samples{};
    std::atomic<uint32_t> head{0},tail{0};
    Pitch last;
    uint32_t lastHead=0;
};
