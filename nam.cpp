#include "nam.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {
using Values=std::vector<float>;
constexpr int maxWidth=32;
using Frame=std::array<float,maxWidth>;

void require(bool ok,const char *reason="Unsupported NAM configuration.") {
    if(!ok) throw QString::fromLatin1(reason);
}
int width(QJsonValue value,int maximum=maxWidth) {
    int n=value.toInt();
    require(n>0 && n<=maximum);
    return n;
}
struct Reader {
    QJsonArray values;
    int pos=0;
    float next() {
        require(pos<values.size(),"Incomplete NAM weights.");
        auto v=values.at(pos++);
        require(v.isDouble() && std::abs(v.toDouble())<1e5,"Invalid NAM weight.");
        return float(v.toDouble());
    }
    Values take(int n) {
        Values v(n);
        for(auto &x:v) x=next();
        return v;
    }
};

// File order is output, input, kernel tap. Store contiguous output columns
// so one input scalar can be accumulated across a whole SIMD vector.
struct Matrix {
    int rows,cols;
    Values weights;
    Matrix(Reader &r,int in,int out,int taps=1):rows(out),cols(in),weights(in*out*taps) {
        for(int i=0;i<out;++i)
            for(int j=0;j<in;++j)
                for(int k=0;k<taps;++k)
                    weights[(k*cols+j)*rows+i]=r.next();
    }
    void add(const float *x,float *y,int tap=0) const {
        const float *w=weights.data()+tap*rows*cols;
        for(int j=0;j<cols;++j,w+=rows) {
            const float v=x[j];
            for(int i=0;i<rows;++i) y[i]+=v*w[i];
        }
    }
};

struct Block {
    int channels, taps, stride, cursor=0;
    Matrix conv;
    Values bias,condition;
    Matrix residual;
    Values offset,history;
    Block(Reader &r,int n,int kernel,int dilation):
        channels(n),taps(kernel),stride(dilation*n),conv(r,n,n,kernel),
        bias(r.take(n)),condition(r.take(n)),residual(r,n,n),
        offset(r.take(n)),history((kernel-1)*stride+n) {}

    void run(Frame &x,Frame &skip,float input) {
        Frame z;
        for(int i=0;i<channels;++i) z[i]=bias[i]+condition[i]*input;
        std::copy_n(x.data(),channels,history.data()+cursor);
        int index=cursor+channels;
        if(index==int(history.size())) index=0;
        cursor=index;
        for(int k=0;k<taps;++k) {
            conv.add(history.data()+index,z.data(),k);
            index+=stride;
            if(index>=int(history.size())) index-=history.size();
        }
        for(int i=0;i<channels;++i) {
            z[i]=std::tanh(z[i]);
            skip[i]+=z[i];
            x[i]+=offset[i];
        }
        residual.add(z.data(),x.data());
    }
};

struct Stage {
    Matrix input;
    std::vector<Block> blocks;
    Matrix head;
    Frame bias{};
    Stage(Reader &r,int in,int n,int out,const QJsonObject &cfg,int &memory):
        input(r,in,n),head(r,0,0) {
        auto dilations=cfg["dilations"].toArray();
        int kernel=width(cfg["kernel_size"],8);
        require(!dilations.empty() && dilations.size()<=32);
        for(auto d:dilations) {
            int dilation=width(d,16384);
            memory+=n*((kernel-1)*dilation+1);
            require(memory<=2000000,"NAM delay buffers are too large.");
            blocks.emplace_back(r,n,kernel,dilation);
        }
        head=Matrix(r,n,out);
        if(cfg["head_bias"].toBool()) for(int i=0;i<out;++i) bias[i]=r.next();
    }
};

struct WaveNet final:Nam {
    std::vector<Stage> stages;
    float scale;
    WaveNet(const QJsonObject &cfg,Reader &r) {
        auto layers=cfg["layers"].toArray();
        require(!layers.empty() && layers.size()<=4 && !cfg.contains("condition_dsp") &&
                (!cfg.contains("head") || cfg["head"].isNull()),"Expected a classic mono WaveNet without an extra head.");
        int previous=1,skip=0,memory=0;
        for(const QJsonValue layer:layers) {
            auto settings=layer.toObject();
            int n=width(settings["channels"]),out=width(settings["head_size"]);
            require(width(settings["input_size"])==previous && (!skip || skip==n));
            require(settings["condition_size"].toInt()==1 && !settings["gated"].toBool() &&
                    settings["activation"].toString().toLower()=="tanh",
                    "Only mono, ungated Tanh WaveNet captures are supported.");
            stages.emplace_back(r,previous,n,out,settings,memory);
            previous=n;
            skip=out;
        }
        require(skip==1);
        scale=r.next();
    }
    float process(float sample) override {
        Frame x{sample},skip{};
        for(auto &s:stages) {
            Frame current{};
            s.input.add(x.data(),current.data());
            for(auto &b:s.blocks) b.run(current,skip,sample);
            Frame head=s.bias;
            s.head.add(skip.data(),head.data());
            skip=head;
            x=current;
        }
        return skip[0]*scale;
    }
    void reset() override {
        for(auto &s:stages) for(auto &b:s.blocks) {
            std::fill(b.history.begin(),b.history.end(),0.f);
            b.cursor=0;
        }
    }
};

struct Cell {
    int in,n;
    Matrix matrix;
    Values bias,h0,c0;
    Frame h{},c{};
    Cell(Reader &r,int inputs,int size):in(inputs),n(size),matrix(r,in+n,4*n),
        bias(r.take(4*n)),h0(r.take(n)),c0(r.take(n)) {}
    void run(const float *x) {
        float joined[2*maxWidth],g[4*maxWidth];
        std::copy_n(x,in,joined);
        std::copy_n(h.data(),n,joined+in);
        std::copy_n(bias.data(),4*n,g);
        matrix.add(joined,g);
        auto sigmoid=[](float a){ return 1.f/(1.f+std::exp(-a)); };
        for(int i=0;i<n;++i) {
            c[i]=sigmoid(g[i+n])*c[i]+sigmoid(g[i])*std::tanh(g[i+2*n]);
            h[i]=sigmoid(g[i+3*n])*std::tanh(c[i]);
        }
    }
};

struct Lstm final:Nam {
    std::vector<Cell> cells;
    Values head;
    float bias;
    Lstm(const QJsonObject &cfg,Reader &r) {
        require(cfg["input_size"].toInt()==1);
        int count=width(cfg["num_layers"],4),n=width(cfg["hidden_size"]);
        for(int i=0;i<count;++i) cells.emplace_back(r,i?n:1,n);
        head=r.take(n);
        bias=r.next();
    }
    void reset() override {
        for(auto &cell:cells) {
            std::copy_n(cell.h0.data(),cell.n,cell.h.data());
            std::copy_n(cell.c0.data(),cell.n,cell.c.data());
        }
    }
    float process(float sample) override {
        const float *x=&sample;
        for(auto &cell:cells) { cell.run(x); x=cell.h.data(); }
        float y=bias;
        for(size_t i=0;i<head.size();++i) y+=head[i]*x[i];
        return y;
    }
};
}

float Nam::warmUp() {
    reset();
    float y=0;
    for(int i=0;i<8192;++i) y=process(0);
    return std::isfinite(y)?y:0;
}

std::unique_ptr<Nam> Nam::load(const QByteArray &data,QString &error) {
    error.clear();
    try {
        require(data.size()<=maxBytes,"NAM file exceeds 4 MiB.");
        auto doc=QJsonDocument::fromJson(data).object();
        require(!doc.empty(),"Invalid .nam JSON. Extract zipped captures first.");
        auto cfg=doc["config"].toObject();
        auto type=doc["architecture"].toString();
        Reader reader{doc["weights"].toArray()};
        require(reader.values.size()<=60000,"This capture exceeds the realtime model size limit.");
        std::unique_ptr<Nam> model;
        if(type=="WaveNet") model=std::make_unique<WaveNet>(cfg,reader);
        else if(type=="LSTM") model=std::make_unique<Lstm>(cfg,reader);
        else throw QString("Unsupported architecture %1. Try a classic WaveNet or LSTM.").arg(type);
        require(reader.pos==reader.values.size(),"Unexpected NAM weights. Try a classic mono capture.");
        model->architecture=type;
        auto rate=doc["sample_rate"];
        if(!rate.isUndefined() && !rate.isNull()) model->rate=width(rate,192000);
        require(model->rate>=8000);
        // Approximate loudness matching for the Scarlett's measured 0.024 full-scale peak.
        // This probe never reaches the output device.
        float idle=model->warmUp();
        float peak=0;
        for(int i=0;i<4096;++i) {
            float y=model->process(.024f*std::sin(6.2831853f*110*i/model->rate))-idle;
            require(std::isfinite(y),"Unstable NAM output.");
            peak=std::max(peak,std::abs(y));
        }
        model->trim=std::min(2.f,.024f/std::max(peak,.00001f));
        model->reset();
        return model;
    } catch(const QString &message) {
        error=message;
        return {};
    }
}
