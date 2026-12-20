#include "engine.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr float tau=6.283185307f;
float flush(float x) { return std::abs(x)<1e-18f?0.f:x; }
}

float Modulation::hertz(int value) {
    return .05f*std::pow(100.f,value*.01f);
}

void Modulation::prepare(Frames rate) {
    sampleRate=rate;
    stepTarget=tau*hertz(speed)/rate;
    rangeTarget=depth*.01f;
    blendTarget=mix*.01f;
    slew=1.f-std::exp(-1.f/(.005f*rate));
}

void Modulation::silence() {
    valid=0;
    feedback=0;
    std::fill_n(state,6,0.f);
}

void Modulation::reset(Frames rate) {
    prepare(rate);
    line.assign(std::max(192000u,rate)/100+4,0);
    cursor=0;
    phase=0;
    silence();
    step=stepTarget;
    range=rangeTarget;
    blend=blendTarget;
    wet=engaged?1.f:0.f;
}

float Modulation::process(float input,bool phaser) {
    step+=slew*(stepTarget-step);
    range+=slew*(rangeTarget-range);
    blend+=slew*(blendTarget-blend);
    wet+=slew*(float(engaged.load(std::memory_order_relaxed))-wet);
    phase+=step;
    if(phase>=tau) phase-=tau;
    if(wet<1e-6f) {
        if(wet>0) silence();
        wet=0;
        return input;
    }
    float sweep=range*std::sin(phase);
    float shifted;
    if(phaser) {
        // Six first-order all-pass stages. The dry sum creates three moving notches.
        float hz=std::min(720.f*std::exp2(2.45f*sweep),sampleRate*.42f);
        float g=std::tan(.5f*tau*hz/sampleRate);
        float a=(g-1)/(g+1);
        shifted=input+.28f*feedback;
        for(float &memory:state) {
            float y=a*shifted+memory;
            memory=flush(shifted-a*y);
            shifted=y;
        }
        feedback=flush(shifted);
    } else {
        // Sweep a fractional delay between 0.4 and 7.6 ms, with regeneration.
        float lag=std::clamp(sampleRate*(.004f+.0036f*sweep),1.f,float(line.size()-2));
        size_t n=size_t(lag);
        auto tap=[&](size_t d) {
            if(d>valid) return 0.f;
            return line[cursor>=d?cursor-d:line.size()+cursor-d];
        };
        shifted=std::lerp(tap(n),tap(n+1),lag-n);
        line[cursor]=flush(input+.45f*shifted);
        if(++cursor==line.size()) cursor=0;
        if(valid<line.size()) ++valid;
    }
    return std::lerp(input,shifted,wet*blend);
}

Unit::Unit(Kind type):kind(type) {
    if(kind==Kind::Amp) amp.engaged=true;
    if(kind==Kind::Capture) { drive.drive=50; drive.tone=80; }
    if(kind==Kind::Phaser) { mod.speed=58; mod.depth=80; }
}

Footswitch &Unit::bypass() {
    if(kind==Kind::Amp) return amp;
    if(kind==Kind::Delay) return delay;
    if(kind==Kind::Phaser || kind==Kind::Flanger) return mod;
    return drive;
}

std::vector<std::atomic<int>*> Unit::controls() {
    if(kind==Kind::Amp) return {&amp.gain,&amp.bass,&amp.mid,&amp.treble,&amp.master};
    if(kind==Kind::Delay) return {&delay.time,&delay.feedback,&delay.mix};
    if(kind==Kind::Phaser || kind==Kind::Flanger) return {&mod.speed,&mod.depth,&mod.mix};
    return {&drive.drive,&drive.tone,&drive.level};
}

QString Unit::title() const {
    switch(kind) {
    case Kind::Ember: return "Ember";
    case Kind::Delay: return "Drift";
    case Kind::Phaser: return "Phaser";
    case Kind::Flanger: return "Flanger";
    case Kind::Capture: return "NAM";
    case Kind::Amp: return "Amp";
    }
    return {};
}

QStringList Unit::labels() const {
    if(kind==Kind::Amp) return {"Gain","Bass","Mid","Treble","Master"};
    if(kind==Kind::Delay) return {"Time","Feedback","Mix"};
    if(kind==Kind::Phaser || kind==Kind::Flanger) return {"Rate","Depth","Mix"};
    return {kind==Kind::Capture?"Input":"Drive","Tone","Level"};
}

void Unit::reset(Frames hz) {
    if(kind==Kind::Amp) amp.reset(hz);
    else if(kind==Kind::Delay) delay.reset(hz);
    else if(kind==Kind::Flanger || kind==Kind::Phaser) mod.reset(hz);
    else { drive.prepare(hz); drive.reset(); }
}

void Unit::prepare(Frames hz,bool tuning) {
    if(kind==Kind::Amp) { amp.prepare(hz); return; }
    if(kind==Kind::Delay) {
        delay.prepare(hz);
        if(tuning) delay.discardEchoes();
    } else if(kind==Kind::Flanger || kind==Kind::Phaser) {
        mod.prepare(hz);
        if(tuning) mod.silence();
    } else drive.prepare(hz);
}

float Unit::process(float x) {
    if(kind==Kind::Amp) return amp.process(x);
    if(kind==Kind::Delay) return delay.process(x);
    if(kind==Kind::Flanger || kind==Kind::Phaser) return mod.process(x,kind==Kind::Phaser);
    return drive.process(x);
}

Chain starterChain() {
    return {std::make_shared<Unit>(Kind::Ember),std::make_shared<Unit>(Kind::Delay)};
}

int requiredRate(const Chain &chain) {
    int hz=0;
    for(auto &u:chain) {
        const auto &model=u->kind==Kind::Amp?u->amp.capture:u->drive.model;
        if(!model) continue;
        if(hz && hz!=model->rate) return -1;
        hz=model->rate;
    }
    return hz;
}

QString Engine::replace(Chain next) {
    int hz=requiredRate(next);
    if(hz<0) return "Choose NAM captures with matching sample rates.";
    if(running() && hz && Frames(hz)!=rate)
        return QString("Board requires %1 Hz. Change the server rate or choose another capture.").arg(hz);
    // Existing units keep their delay lines and modulation phase on reorder.
    if(running()) for(auto &u:next)
        if(std::find(owner->begin(),owner->end(),u)==owner->end()) u->reset(rate);
    if(!running() || observed.load()==owner.get()) retired.clear();
    retired.push_back(std::move(owner));
    owner=std::make_unique<Chain>(std::move(next));
    published.store(owner.get());
    return {};
}
