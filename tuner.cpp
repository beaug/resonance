#include "tuner.h"
#include <algorithm>
#include <cmath>
#include <vector>

QString Pitch::name(bool flats) const {
    static const char *names[]={"C","C♯","D","D♯","E","F","F♯","G","G♯","A","A♯","B"};
    static const char *flatNames[]={"C","D♭","D","E♭","E","F","G♭","G","A♭","A","B♭","B"};
    return note<0 ? QStringLiteral("—") : QString::fromUtf8((flats?flatNames:names)[note%12])+QString::number(note/12-1);
}

TuningTarget GuitarTuning::target(Pitch pitch,int locked) const {
    // Keep octave and fractional pitch when choosing the nearest open string.
    auto distance=[&](int note) { return 100.*(pitch.note-note)+pitch.cents; };
    int index=locked;
    if(index<0 || index>=int(notes.size())) {
        if(pitch.note<0) return {};
        index=0;
        for(int i=1;i<int(notes.size());++i)
            if(std::abs(distance(notes[i]))<std::abs(distance(notes[index]))) index=i;
        // Half a standard fourth is the limit for guessing an open string.
        // For example, a low E is closer to G than C in Drop C.
        if(std::abs(distance(notes[index]))>250.) return {};
    }
    return {index,notes[index],pitch.note<0?0.:distance(notes[index])};
}

void Tuner::push(const float *input,uint32_t frames) {
    uint32_t end=head.load(std::memory_order_relaxed);
    if(frames>capacity-(end-tail.load(std::memory_order_acquire))) return;
    uint32_t pos=end%capacity;
    uint32_t first=std::min(frames,capacity-pos);
    std::copy_n(input,first,samples.data()+pos);
    std::copy_n(input+first,frames-first,samples.data());
    head.store(end+frames,std::memory_order_release);
}

void Tuner::clear() {
    last={};
    lastHead=head.load(std::memory_order_acquire);
    tail.store(lastHead,std::memory_order_release);
}

// YIN cumulative mean normalized difference. Choose the first convincing
// period, then refine the raw difference minimum to sub-sample precision.
static double fundamental(const std::vector<double> &x,double rate) {
    int maxLag=int(std::ceil(rate/40));
    int minLag=std::max(2,int(rate/1400));
    int count=int(x.size())-maxLag-1;
    std::vector<double> diff(maxLag+2);
    double sum=0;
    auto difference=[&](int lag) {
        double distance=0;
        for(int i=0;i<count;++i) {
            double delta=x[i]-x[i+lag];
            distance+=delta*delta;
        }
        return distance;
    };
    bool candidate=false;
    for(int lag=1;lag<=maxLag+1;++lag) {
        double distance=difference(lag);
        diff[lag]=distance;
        sum+=distance;
        if(lag<minLag || sum==0) continue;
        if(candidate && distance>=diff[lag-1]) {
            int k=lag-1;
            double curvature=diff[k-1]+diff[k+1]-2*diff[k];
            if(curvature<=0) return 0;
            double offset=.5*(diff[k-1]-diff[k+1])/curvature;
            double period=k+std::clamp(offset,-.5,.5);
            // High notes have few samples per cycle. Refine across several
            // cycles so interpolation error is a smaller fraction of a period.
            int cycles=int(rate/(100*period));
            if(cycles>1) {
                int center=int(std::round(cycles*period));
                double a=difference(center-1), b=difference(center), c=difference(center+1);
                if(a>b && c>b) period=(center+.5*(a-c)/(a+c-2*b))/cycles;
            }
            double hz=rate/period;
            return hz>=39.9 && hz<=1401 ? hz : 0;
        }
        if(lag*distance/sum<.14) candidate=true;
    }
    return 0;
}

Pitch Tuner::read(uint32_t rate) {
    if(rate<8000 || rate>384000) return {};
    uint32_t end=head.load(std::memory_order_acquire);
    if(lastHead==end) return last;
    lastHead=end;
    uint32_t step=std::max(1u,rate/16000);
    uint32_t size=rate/10/step; // most recent 100 ms, averaged before decimation
    uint32_t length=size*step;
    if(end-tail.load(std::memory_order_relaxed)<length) return last={};
    uint32_t start=end-length;
    std::vector<double> x(size);
    double power=0;
    for(uint32_t i=0;i<size;++i) {
        for(uint32_t j=0;j<step;++j) x[i]+=samples[(start+i*step+j)%capacity];
        x[i]/=step;
        if(i>=size/2) power+=x[i]*x[i];
    }
    tail.store(start,std::memory_order_release);
    if(!(power>size*0.5*1e-8)) return last={};
    double hz=fundamental(x,double(rate)/step);
    if(!hz) return last={};
    // Smooth small fluctuations, but follow a new string immediately.
    if(std::abs(hz-last.hz)<.01*hz) hz=.55*last.hz+.45*hz;
    double midi=69+12*std::log2(hz/440.);
    int note=int(std::round(midi));
    return last={hz,note,100*(midi-note)};
}
