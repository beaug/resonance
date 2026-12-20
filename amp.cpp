#include "engine.h"
#include <algorithm>
#include <cmath>

namespace {
// Original preamp voicings. The tighter input filters keep bass from
// dominating the higher-gain stages. Match levels near a 0.024 peak input.
struct Voice {
    float inputCut, drive, trim, speakerCut;
};
constexpr Voice voices[]={
    {40,  5,   .22f,  7200}, // Clean
    {70,  44,  .032f, 5500}, // Crunch
    {115, 150, .026f, 4400}, // High gain
    {18,  1,   1,     5200}  // NAM
};
float filter(float &state,float x,float coeff) {
    state+=coeff*(x-state);
    if(std::abs(state)<1e-18f) state=0;
    return state;
}
}

void Amplifier::prepare(Frames rate) {
    const auto &v=voices[int(voice)];
    auto pole=[rate](float hz) { return 1.f-std::exp(-6.2831853f*hz/rate); };
    auto scale=[](int setting,float range) { return std::pow(10.f,(setting-50)*range/1000.f); };
    slew=1.f-std::exp(-1.f/(.005f*rate));
    inputPole=pole(v.inputCut);
    antiAlias=pole(std::min(10500.f,.4f*rate)/4);
    bassPole=pole(250);
    treblePole=pole(2200);
    cabPole=pole(v.speakerCut);
    float volume=.02f*master.load();
    target={v.drive*scale(gain,20),scale(bass,12),scale(mid,12),scale(treble,12),
            v.trim*(capture?capture->trim:1.f)*volume*volume,float(cabinet.load())};
}

void Amplifier::reset(Frames rate) {
    prepare(rate);
    current=target;
    wet=engaged?1.f:0.f;
    previous=inputLow=low=midLow=0;
    dc=capture?capture->warmUp():0;
    std::fill_n(preFilter,2,0.f);
    std::fill_n(speaker,3,0.f);
}

float Amplifier::process(float x) {
    auto smooth=[this](float &v,float goal) {
        v+=slew*(goal-v);
        if(std::abs(goal-v)<.00002f) v=goal;
    };
    smooth(wet,float(engaged.load(std::memory_order_relaxed)));
    smooth(current.drive,target.drive);
    smooth(current.low,target.low);
    smooth(current.middle,target.middle);
    smooth(current.high,target.high);
    smooth(current.level,target.level);
    smooth(current.cab,target.cab);
    float y;
    if(capture) {
        // Run the capture at its native rate. Keep tone controls after the model.
        y=capture->process(std::clamp(x*current.drive,-1.f,1.f));
        if(!std::isfinite(y)) return x;
        y-=filter(dc,y,inputPole);
    } else {
        float pre=(x-filter(inputLow,x,inputPole))*current.drive;
        // Four substeps through the preamp, then low-pass before decimation.
        for(int step=1;step<=4;++step) {
            float v=std::lerp(previous,pre,.25f*step);
            if(voice==AmpVoice::Crunch)
                v=std::tanh(v+.18f)-std::tanh(.18f);
            else if(voice==AmpVoice::HighGain)
                v=std::tanh(2.2f*std::tanh(v));
            else v=std::tanh(v);
            for(auto &state:preFilter) v=filter(state,v,antiAlias);
            y=v;
        }
        previous=pre;
        if(voice==AmpVoice::Crunch) y-=filter(dc,y,inputPole*.25f);
    }
    // Complementary bands sum to the original signal at noon.
    float bottom=filter(low,y,bassPole);
    float body=filter(midLow,y,treblePole);
    y=bottom*current.low+(body-bottom)*current.middle+(y-body)*current.high;
    float cab=y;
    for(auto &stage:speaker) cab=filter(stage,cab,cabPole);
    y=std::lerp(y,cab,current.cab)*current.level;
    return std::lerp(x,std::clamp(y,-1.f,1.f),wet);
}
