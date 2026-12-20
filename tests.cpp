#include "storage.h"
#include "board.h"
#include "presets.h"
#include "library.h"
#include "devices.h"
#include "probe.h"
#include <QtWidgets>
#include <sndfile.hh>
#include <cmath>
#include <array>

#define CHECK(expr) do { if(!(expr)) qFatal("Failed at line %d: %s",__LINE__,#expr); } while(false)

// In-process JACK test double. Drive the production callback with known buffers.
struct Client {
    void *context;
    int (*process)(Frames,void*);
    void (*shutdown)(void*);
    bool active;
    int connections;
    bool obsL,obsR,outL,outR,input,midi;
} server,probeServer;
struct Port {
    QByteArray name;
    float samples[128];
};
Port ports[6],probePorts[6];
bool feedVisible=false, scarlettVisible=true, midiVisible=true, serverAvailable=true;
int activations=0;
QByteArray feedName() {
    return "ResonanceFeed_"+QByteArray::number(QCoreApplication::applicationPid());
}
int portIndex;
int expectedInput=1;
bool surroundProfile=false;
const char *surroundCapture[]={
    "Scarlett 2i2 4th Gen Analog Surround 4.0:capture_FL",
    "Scarlett 2i2 4th Gen Analog Surround 4.0:capture_FR",
    "Scarlett 2i2 4th Gen Analog Surround 4.0:capture_RL",
    "Scarlett 2i2 4th Gen Analog Surround 4.0:capture_RR", nullptr};
QString capturePort(int index) {
    if(surroundProfile) return surroundCapture[index-1];
    return QString("Scarlett 2i2 4th Gen:capture_%1").arg(index);
}
std::vector<Event> messages;

Client *jack_client_open(const char* name,unsigned,unsigned*,...) {
    portIndex=0;
    auto client=!strcmp(name,"ResonanceCheck")?&probeServer:&server;
    *client={};
    return serverAvailable?client:nullptr;
}
int jack_client_close(Client* client) { client->active=false; return 0; }
int jack_activate(Client* client) { ++activations; client->active=true; return 0; }
int jack_deactivate(Client*) { server.active=false; server.connections=0; server.obsL=server.obsR=server.outL=server.outR=server.input=server.midi=false; return 0; }
void jack_on_shutdown(Client* client,void(*fn)(void*),void*) { client->shutdown=fn; }
int jack_set_process_callback(Client* client,int(*fn)(Frames,void*),void* p) {
    client->context=p; client->process=fn; return 0;
}
int jack_set_sample_rate_callback(Client*,int(*)(Frames,void*),void*) { return 0; }
Frames jack_get_sample_rate(Client*) { return 48000; }
Frames jack_get_buffer_size(Client*) { return 128; }
Port *jack_port_register(Client* client,const char* name,const char*,unsigned long,unsigned long) {
    CHECK(portIndex<6);
    auto bank=client==&probeServer?probePorts:ports;
    bank[portIndex].name=name;
    return &bank[portIndex++];
}
const char *jack_port_name(const Port* p) { return p->name.constData(); }
int jack_port_is_mine(const Client*,const Port*) { return 0; }
Port *jack_port_by_name(Client*,const char*) { return ports; }
const char **jack_get_ports(Client*,const char*,const char* type,unsigned long direction) {
    // USB 1235:8219 reports four capture and two playback channels.
    // The JACK names here are illustrative and depend on the desktop profile.
    static const char *capture[]={
        "Scarlett 2i2 4th Gen:capture_1","Scarlett 2i2 4th Gen:capture_2",
        "Scarlett 2i2 4th Gen:capture_3","Scarlett 2i2 4th Gen:capture_4",nullptr};
    static const char *playback[]={"Scarlett 2i2 4th Gen:playback_1","Scarlett 2i2 4th Gen:playback_2",nullptr};
    static const char *control[]={"AIRSTEP:MIDI 1",nullptr};
    if(!strcmp(type,Midi)) return midiVisible?control:nullptr;
    static const char *mic[]={"Internal:mic",nullptr};
    static const char *speakers[]={"Internal:speakers",nullptr};
    if(!scarlettVisible) return direction&Input?speakers:mic;
    static const QByteArray fl="pw-loopback/"+feedName()+":input_FL", fr="pw-loopback/"+feedName()+":input_FR";
    static const char *withFeed[]={playback[0],playback[1],fr.constData(),fl.constData(),nullptr};
    if(feedVisible && direction==Input) return withFeed;
    return (direction&Input)?playback:(surroundProfile?surroundCapture:capture);
}
void jack_free(void*) {}
int jack_port_connected_to(const Port *p,const char*) {
    if(p==&ports[0]) return server.input;
    if(p==&ports[3]) return server.midi;
    if(p==&ports[1]) return server.outL;
    if(p==&ports[2]) return server.outR;
    return p==&ports[4]?server.obsL:server.obsR;
}
int jack_connect(Client* client,const char* from,const char* to) {
    if(!strcmp(to,"gone")) return 1;
    if(!strncmp(to,"check_",6)) {
        CHECK(QString::fromUtf8(from)==capturePort(to[6]-'0'));
    }
    else if(!strcmp(to,"guitar")) {
        CHECK(QString::fromUtf8(from)==capturePort(expectedInput));
        server.input=true;
    }
    else if(!strcmp(to,"footswitch")) { CHECK(!strcmp(from,"AIRSTEP:MIDI 1")); server.midi=true; }
    else if(!strcmp(from,"obs_left")) {
        CHECK(QByteArray(to).endsWith(":input_FL") && !server.obsL);
        server.obsL=true;
    } else if(!strcmp(from,"obs_right")) {
        CHECK(QByteArray(to).endsWith(":input_FR") && !server.obsR);
        server.obsR=true;
    }
    else if(!strcmp(from,"left")) {
        CHECK(!strcmp(to,"Scarlett 2i2 4th Gen:playback_1") && !server.outL);
        server.outL=true;
    } else {
        CHECK(!strcmp(from,"right") && !strcmp(to,"Scarlett 2i2 4th Gen:playback_2") && !server.outR);
        server.outR=true;
    }
    ++client->connections;
    return 0;
}
void *jack_port_get_buffer(Port* p,Frames n) { CHECK(n<=128); return p->samples; }
uint32_t jack_midi_get_event_count(void*) { return messages.size(); }
int jack_midi_event_get(Event* e,void*,uint32_t i) { *e=messages.at(i); return 0; }
void render(Client &client=server) {
    CHECK(client.active);
    CHECK(!client.process(128,client.context));
    messages.clear();
}
void testProbe() {
    QStringList inputs;
    for(int i=1;i<=4;++i) inputs<<QString("Scarlett 2i2 4th Gen:capture_%1").arg(i);
    std::vector<Reading> readings(4);
    {
        InputProbe probe;
        CHECK(probe.start(inputs).isEmpty() && probeServer.connections==4);
        for(int tick=0;tick<80;++tick) {
            for(int i=0;i<4;++i) {
                probePorts[i].samples[0]=(tick>=20 && i==1) ? -0.15f : 0.0001f;
                probePorts[i].samples[1]=i==3 ? 0.02f : 0.f;
            }
            render(probeServer);
            for(int i=0;i<4;++i) {
                readings[i].add(probe.takePeak(i),tick>=20);
                CHECK(probe.takePeak(i)==0);
            }
        }
        CHECK(probe.callbacks()==80);
        CHECK(strongestInput(readings)==1);
        CHECK(readings[1].hits==60 && readings[3].hits==0);
        probeServer.shutdown(probeServer.context);
        CHECK(probe.disconnected());
    }
    CHECK(!probeServer.active);
    readings[0]=readings[1];
    CHECK(strongestInput(readings)==-1);
    readings.assign(4,{});
    CHECK(strongestInput(readings)==-1);
    readings[0].add(0.5f,true);
    CHECK(strongestInput(readings)==-1);
    for(auto &port:probePorts) port={};
}
void testNam() {
    // A single two-tap convolution, delayed by two samples, then tanh.
    QByteArray wave=R"({"architecture":"WaveNet","sample_rate":44100,
        "config":{"layers":[{"input_size":1,"condition_size":1,"channels":1,
            "head_size":1,"activation":"Tanh","kernel_size":2,"dilations":[2]}]},
        "weights":[1,1,0,0,0,0,0,1,1]})";
    QString error;
    auto m=Nam::load(wave,error);
    CHECK(m && m->rate==44100 && m->process(.5f)==0 && m->process(0)==0);
    CHECK(std::abs(m->process(0)-std::tanh(.5f))<1e-6f);
    m->reset();
    CHECK(m->process(0)==0);
    Engine engine;
    CHECK(engine.open().isEmpty());
    engine.chain()[0]->drive.model=std::move(m);
    CHECK(engine.start("source","left",{},{}).contains("44100") && !engine.running());
    CHECK(!Nam::load("invalid",error) && !error.isEmpty());
    CHECK(!Nam::load(QByteArray(wave).replace("[2]","[99999999]"),error));
    CHECK(!Nam::load(QByteArray(wave).replace(",1,1]",",1]"),error));
    CHECK(!Nam::load(QByteArray(wave).replace("Tanh","PReLU"),error));
    auto lstm=Nam::load(R"({"architecture":"LSTM","config":{"num_layers":1,"hidden_size":1,
        "input_size":1},"weights":[0,0,0,0,1,0,0,0, 0,0,0,0, 0,0, 1,0]})",error);
    CHECK(lstm && lstm->rate==48000);
    CHECK(std::abs(lstm->process(1)-.5f*std::tanh(.5f*std::tanh(1.f)))<1e-6f);
}

void testImport(Board &b) {
    QTemporaryDir temporary;
    CHECK(temporary.isValid());
    QString name=QUuid::createUuid().toString(QUuid::Id128)+".nam";
    const QByteArray data=R"({"architecture":"LSTM","config":{"num_layers":1,"hidden_size":1,
        "input_size":1},"weights":[0,0,0,0,1,0,0,0, 0,0,0,0, 0,0, 1,0]})";
    QFile source(temporary.filePath(name));
    CHECK(source.open(QIODevice::WriteOnly) && source.write(data)==data.size());
    source.close();
    QFile saved(Storage::captures()+"/"+name);
    CHECK(!saved.exists());
    Library library(&b);
    QTimer::singleShot(0,&library,[&]{
        QTimer::singleShot(0,&library,[&]{
            auto dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            CHECK(dialog);
            dialog->selectFile(source.fileName());
            static_cast<QDialog*>(dialog)->accept();
        });
        library.findChild<QPushButton*>("importNam")->click();
        CHECK(library.model && library.model->architecture=="LSTM");
    });
    CHECK(library.exec()==QDialog::Accepted);
    CHECK(saved.open(QIODevice::ReadOnly) && saved.readAll()==data);
    CHECK(saved.remove());
    auto result=Storage::importFolder(temporary.path());
    CHECK(result.copied==1 && saved.exists() && source.exists());
    CHECK(Storage::importFolder(temporary.path()).existing==1);
    CHECK(saved.remove());
}

void testSavedCapture(Board &b) {
    QFile file(QCoreApplication::applicationDirPath()+"/../pedals/Peter N HM-2_SWEDE_Feather_ESR-0.0097.nam");
    if(!file.exists()) return; // Local cache is optional on a clean checkout.
    CHECK(QFile::copy(file.fileName(),Storage::captures()+"/"+QFileInfo(file).fileName()));
    CHECK(file.open(QIODevice::ReadOnly));
    QString error;
    Pedal p;
    p.model=Nam::load(file.readAll(),error);
    CHECK(p.model && p.model->architecture=="WaveNet");
    {
        Engine host;
        auto capture=std::make_shared<Unit>(Kind::Capture);
        capture->filename=QFileInfo(file).fileName();
        capture->drive.model=std::move(p.model);
        capture->drive.engaged=true;
        capture->drive.level=41;
        capture->emberDefaults[1]=49;
        CHECK(host.replace({capture,std::make_shared<Unit>(Kind::Phaser)}).isEmpty());
        auto data=Presets::snapshot(host);
        CHECK(Presets::save("NAM round trip",data).isEmpty());
        Chain restored;
        int in=0,out=0;
        CHECK(Presets::load("NAM round trip",restored,in,out).isEmpty());
        CHECK(restored.size()==2 && restored[0]->drive.model && restored[0]->drive.level==41);
        CHECK(host.replace(restored).isEmpty() && Presets::snapshot(host)==data);
        CHECK(Presets::remove("NAM round trip").isEmpty());
        p.model=std::move(capture->drive.model);
    }
    p.drive=50; p.tone=80;
    p.prepare(48000); p.reset();
    CHECK(p.process(.01f)==.01f);
    p.engaged=true;
    float peak=0;
    for(int i=0;i<48000;++i) {
        float x=.024f*std::sin(6.2831853f*110*i/48000);
        float y=p.process(x);
        CHECK(std::isfinite(y));
        if(i>4096) peak=std::max(peak,std::abs(y));
    }
    qInfo("HM-2 calibrated peak %.5f",peak);
    CHECK(peak>.005f && peak<.06f);
    p.engaged=false;
    for(int i=0;i<2000;++i) p.process(0);
    CHECK(p.process(.01f)==.01f);

    QTimer::singleShot(0,&b,[&]{
        auto dialog=QApplication::activeModalWidget();
        CHECK(dialog);
        CHECK(dialog->grab().save("library-preview.png"));
        dialog->findChild<QLineEdit*>()->setText("HM-2_SWEDE_Feather");
        CHECK(dialog->findChild<QListWidget*>()->count()==1);
        dialog->findChild<QPushButton*>("load")->click();
    });
    b.findChild<QPushButton*>("library")->click();
    auto ember=b.findChild<QPushButton*>("ember");
    CHECK(ember->isVisible());
    CHECK(b.grab().save("nam-preview.png"));
    ember->click();
    CHECK(!ember->isVisible());
}

void testAmplifier() {
    Unit unit(Kind::Amp);
    auto &a=unit.amp;
    CHECK(unit.bypass().engaged && unit.controls().size()==5);
    auto measure=[&](int hz,int rate=48000) {
        unit.reset(rate);
        double power=0;
        for(int i=0;i<rate/5;++i) {
            float x=.024f*std::sin(6.283185307*hz*i/rate);
            float y=unit.process(x);
            CHECK(std::isfinite(y) && std::abs(y)<1.f);
            if(i>=rate/10) power+=y*y;
        }
        return std::sqrt(power*10/rate);
    };
    double previousHarmonics=-1;
    for(auto voice:{AmpVoice::Clean,AmpVoice::Crunch,AmpVoice::HighGain}) {
        a.voice=voice;
        for(int rate:{44100,48000,96000,192000}) {
            double rms=measure(110,rate);
            CHECK(rms>.008 && rms<.04);
        }
        // Progressively more harmonics at the same pickup level and gain.
        unit.reset(48000);
        double energy=0,sine=0,cosine=0;
        for(int i=-4800;i<4800;++i) {
            double phase=6.283185307*110*i/48000;
            float y=unit.process(.024f*std::sin(phase));
            if(i<0) continue;
            energy+=y*y;
            sine+=y*std::sin(phase);
            cosine+=y*std::cos(phase);
        }
        double harmonics=1-2*(sine*sine+cosine*cosine)/(4800*energy);
        CHECK(harmonics>previousHarmonics+.001);
        previousHarmonics=harmonics;
        a.engaged=false;
        unit.reset(48000);
        CHECK(unit.process(.12f)==.12f);
        a.engaged=true;
        a.master=0;
        CHECK(measure(220)==0);
        a.master=50;
    }
    a.voice=AmpVoice::Clean;
    double bright=measure(6000);
    a.cabinet=false;
    CHECK(measure(6000)>bright*1.5);
    for(auto [knob,hz]:{std::pair{&a.bass,90},std::pair{&a.mid,750},std::pair{&a.treble,6000}}) {
        auto flat=measure(hz);
        *knob=100;
        CHECK(measure(hz)>2*flat);
        *knob=0;
        CHECK(measure(hz)<.7*flat);
        *knob=50;
    }
    a.gain=20;
    double quiet=measure(440);
    a.gain=80;
    CHECK(measure(440)>quiet*5);
}

void testAmpPicker(QApplication &app) {
    Board b;
    b.resize(1100,750);
    b.show();
    app.processEvents();
    auto picker=b.findChild<QPushButton*>("ampPicker");
    CHECK(picker && picker->menu());
    auto choose=[&](QString name) {
        for(auto action:picker->menu()->actions()) if(action->text()==name) {
            action->trigger();
            app.processEvents();
            CHECK(server.active && server.connections==3);
            return;
        }
        CHECK(false);
    };
    CHECK(server.active);
    choose("Clean");
    auto model=b.findChild<QPushButton*>("ampModel");
    auto power=b.findChild<QPushButton*>("ampPower");
    auto cab=b.findChild<QPushButton*>("ampCab");
    CHECK(model && model->text()=="Clean" && model->menu()==picker->menu());
    CHECK(power->isChecked() && cab->isChecked());
    CHECK(b.findChildren<QDial*>().size()==11);
    power->click();
    CHECK(!power->isChecked());
    power->click();
    for(auto dial:b.findChildren<QDial*>()) if(dial->accessibleName()=="Bass") dial->setValue(63);
    choose("High Gain");
    CHECK(b.findChildren<QDial*>().size()==11);
    CHECK(b.findChild<QPushButton*>("ampModel")->text()=="High Gain");
    b.findChild<QPushButton*>("delayStomp")->click();
    for(int i=0;i<30;++i) {
        for(int j=0;j<128;++j) ports[0].samples[j]=.024f*std::sin(.1f*(i*128+j));
        render();
    }
    QEventLoop wait;
    QTimer::singleShot(60,&wait,&QEventLoop::quit); wait.exec();
    CHECK(b.grab().save("amp-preview.png"));
    b.findChild<QPushButton*>("ampCab")->click();
    auto save=[&](QString name){
        QTimer::singleShot(0,&b,[name]{
            auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            CHECK(dialog);
            dialog->setTextValue(name);
            dialog->accept();
        });
        b.findChild<QPushButton*>("saveAs")->click();
    };
    save("Head");
    Chain loaded;
    int in=0,out=0;
    CHECK(Presets::load("Head",loaded,in,out).isEmpty());
    CHECK(loaded.size()==3 && loaded[0]->kind==Kind::Ember && loaded[2]->kind==Kind::Delay);
    CHECK(loaded[1]->kind==Kind::Amp && loaded[1]->amp.voice==AmpVoice::HighGain);
    CHECK(loaded[1]->amp.bass==63 && loaded[1]->amp.engaged && !loaded[1]->amp.cabinet);
    CHECK(loaded[2]->bypass().engaged);
    loaded[1]->bypass().mapping=0xb018;
    unsigned char ampCC[]={0xb0,24,127};
    loaded[1]->bypass().midi({0,3,ampCC});
    CHECK(!loaded[1]->amp.engaged);
    QTemporaryFile file(Storage::captures()+"/test-amp-XXXXXX.nam");
    CHECK(file.open());
    file.write(R"({"architecture":"LSTM","config":{"num_layers":1,"hidden_size":1,
        "input_size":1},"weights":[0,0,0,0,1,0,0,0, 0,0,0,0, 0,0, 1,0]})");
    file.close();
    QTimer::singleShot(0,&b,[&]{
        auto dialog=QApplication::activeModalWidget();
        CHECK(dialog && dialog->windowTitle().contains("Amp library"));
        CHECK(dialog->grab().save("amp-library-preview.png"));
        dialog->findChild<QLineEdit*>()->setText(QFileInfo(file).fileName());
        CHECK(dialog->findChild<QListWidget*>()->count()==1);
        dialog->findChild<QPushButton*>("load")->click();
    });
    choose("NAM amp…");
    render();
    CHECK(b.findChildren<QDial*>().size()==11);
    CHECK(!b.findChild<QPushButton*>("ember")->isVisible());
    save("NAM head");
    CHECK(Presets::load("NAM head",loaded,in,out).isEmpty());
    CHECK(loaded[1]->amp.capture && loaded[1]->amp.bass==63 && loaded[1]->amp.voice==AmpVoice::Nam);
    loaded[1]->reset(48000);
    CHECK(loaded[1]->process(.1f)>0);
    loaded[1]->amp.capture->rate=44100;
    CHECK(requiredRate(loaded)==44100);
    CHECK(file.remove());
    CHECK(!Presets::load("NAM head",loaded,in,out).isEmpty() && loaded[1]->amp.capture);
    for(auto button:b.findChildren<QPushButton*>())
        if(button->accessibleName()=="Remove Amp") button->click();
    CHECK(b.findChildren<QDial*>().size()==6);
    CHECK(Presets::remove("Head").isEmpty());
    CHECK(Presets::remove("NAM head").isEmpty());
    QSettings("Resonance","Pedalboard").remove("lastBoard");
    std::fill_n(ports[0].samples,128,0.f);
}

void testMetal() {
    // Match the measured -32.5 dBFS Scarlett peak. Use whole cycles to
    // separate the fundamental from harmonics without FFT window leakage.
    for(int rate:{44100,48000,96000,192000}) {
        Pedal p;
        p.engaged=true;
        p.prepare(rate);
        p.reset();
        double power=0, sine=0, cosine=0;
        const double amplitude=std::pow(10.,-32.5/20);
        for(int i=-rate/2;i<rate;++i) {
            double phase=6.283185307179586*110*i/rate;
            float sample=p.process(amplitude*std::sin(phase));
            CHECK(std::isfinite(sample));
            if(i<0) continue;
            power+=sample*sample;
            sine+=sample*std::sin(phase);
            cosine+=sample*std::cos(phase);
        }
        double fundamental=2*(sine*sine+cosine*cosine)/rate;
        double thd=std::sqrt((power-fundamental)/fundamental);
        double delta=10*std::log10(2*power/(rate*amplitude*amplitude));
        qInfo("Metal %d Hz: %.1f%% THD, %+.2f dB RMS",rate,100*thd,delta);
        CHECK(thd>0.20 && std::abs(delta)<3);
        for(int i=0;i<rate/2;++i) p.process(0);
        CHECK(std::abs(p.process(0))<1e-7f);
        p.level=0;
        p.prepare(rate);
        for(int i=0;i<rate/4;++i) p.process(0.1f*std::sin(0.1f*i));
        CHECK(std::abs(p.process(0.1f))<1e-6f);
    }
}

void testDelay() {
    for(int rate:{44100,48000,96000,192000}) {
        Delay d;
        d.mix=50;
        d.feedback=50;
        d.engaged=true;
        d.reset(rate);
        int length=rate*360/1000;
        for(int i=0;i<=3*length;++i) {
            float x=i==0?.4f:0.f;
            float y=d.process(x);
            float expected=i==length?.2f:i==2*length?.09f:i==3*length?.0405f:x;
            CHECK(std::abs(y-expected)<1e-6f);
        }
        d.engaged=false;
        for(int i=0;i<rate/100;++i) d.process(0);
        CHECK(d.process(.3f)==.3f);
        d.engaged=true;
        for(int i=0;i<=length;++i) CHECK(d.process(0)==0);
        d.time=100; d.feedback=100; d.mix=100;
        d.prepare(rate);
        // The delay mix keeps floating-point headroom until the output fader.
        for(int i=0;i<rate*3;++i) CHECK(std::abs(d.process(.9f))<10.f);
    }
}

void testPitch() {
    Tuner tuner;
    for(int rate:{44100,48000,96000,192000}) {
        std::vector<float> samples(rate/8);
        for(int note:{28,36,38,39,40,43,44,45,48,49,50,53,54,55,57,58,59,60,62,63,64,69,76,84}) {
            for(int cents:{-37,0,23}) {
                double hz=440*std::exp2((note-69+cents/100.)/12);
                for(size_t i=0;i<samples.size();++i) {
                    double phase=6.283185307179586*hz*i/rate;
                    samples[i]=.012*(std::sin(phase)+.75*std::sin(2*phase)+.35*std::sin(3*phase));
                }
                tuner.clear();
                tuner.push(samples.data(),samples.size());
                auto pitch=tuner.read(rate);
                if(pitch.note!=note || std::abs(pitch.cents-cents)>1)
                    qWarning()<<"Expected"<<rate<<note<<cents<<"detected"<<pitch.note<<pitch.cents;
                CHECK(pitch.note==note && std::abs(pitch.cents-cents)<=1);
            }
        }
        std::fill(samples.begin(),samples.end(),0);
        tuner.push(samples.data(),samples.size());
        CHECK(tuner.read(rate).note<0);
        std::fill(samples.begin(),samples.end(),.02f);
        tuner.push(samples.data(),samples.size());
        CHECK(tuner.read(rate).note<0);
    }
}

void testTuningTargets() {
    for(const auto &tuning:guitarTunings) {
        CHECK(tuning.target({}).note==-1);
        for(int i=0;i<6;++i) {
            int note=tuning.notes[i];
            for(double cents:{-27.,0.,32.}) {
                auto t=tuning.target({0,note,cents});
                CHECK(t.note==note && t.stringIndex==i && t.cents==cents);
            }
        }
    }
    // Start on a perfectly pitched E2. Drop D should still ask for a lower pitch.
    auto dropD=guitarTunings[2].target({82.41,40,0});
    CHECK(dropD.note==38 && dropD.cents==200);
    CHECK(guitarTunings[3].target({82.41,40,0}).note==-1);
    auto locked=guitarTunings[3].target({82.41,40,-5},0);
    CHECK(locked.note==36 && locked.cents==395);
    auto flat=guitarTunings[1].target({0,39,-12});
    CHECK(flat.stringIndex==0 && flat.cents==-12);
}

void playForTuner(double hz) {
    for(int block=0;block<60;++block) {
        for(int i=0;i<128;++i)
            ports[0].samples[i]=.024*std::sin(6.283185307179586*hz*(block*128+i)/48000);
        render();
        if(block>=2) for(int i=0;i<128;++i) CHECK(ports[1].samples[i]==0 && ports[2].samples[i]==0);
    }
}

void testTuningPicker(QApplication &app) {
    {
        Board board;
        board.resize(1050,750);
        board.show();
        app.processEvents();
        board.findChild<QPushButton*>("tune")->click();
        auto picker=board.findChild<QComboBox*>("tuningPreset");
        CHECK(picker && picker->isVisible() && picker->currentText()=="Standard");
        auto string=[&](int n) { return board.findChild<QPushButton*>(QString("tunerString%1").arg(n)); };
        auto check=[&](QString tuning,QString names) {
            picker->setCurrentText(tuning);
            CHECK(picker->currentText()==tuning);
            for(int i=0;i<6;++i) CHECK(string(6-i)->text()==names.section(' ',i,i));
        };
        check("Standard","E2 A2 D3 G3 B3 E4");
        check("E Flat","E♭2 A♭2 D♭3 G♭3 B♭3 E♭4");
        check("Drop D","D2 A2 D3 G3 B3 E4");
        check("Drop C","C2 G2 C3 F3 A3 D4");
        string(6)->click();
        CHECK(string(6)->isChecked());
        playForTuner(82.41);
        QEventLoop wait;
        QTimer::singleShot(55,&wait,&QEventLoop::quit); wait.exec();
        CHECK(board.grab().save("tuner-drop-c-preview.png"));
        string(6)->click();
        CHECK(!string(6)->isChecked());
        string(2)->click();
        picker->setCurrentText("Chromatic");
        CHECK(!string(2)->isVisible() && !string(2)->isChecked());
        check("Open C","C2 G2 C3 G3 C4 E4");
        CHECK(string(2)->isVisible() && server.connections==3);
    }
    Board next;
    CHECK(next.findChild<QComboBox*>("tuningPreset")->currentText()=="Open C");
    QSettings("Resonance","Pedalboard").remove("tuningPreset");
}

void testTuneBypass() {
    Engine e;
    CHECK(e.open().isEmpty());
    auto in=e.ports(Audio,Output)[0],out=e.ports(Audio,Input)[0];
    CHECK(e.start(in,out,{},e.ports(Midi,Output)[0]).isEmpty());
    e.chain()[0]->drive.engaged=true;
    e.chain()[1]->delay.engaged=true;
    e.chain()[0]->drive.mapping=0xb014;
    e.chain()[1]->delay.mapping=0xb015;
    unsigned char drive[]={0xb0,20,127},echo[]={0xb0,21,127};
    messages={{0,3,drive},{30,3,echo}};
    e.inputGain.db=Gain::mute;
    e.tuning=true;
    playForTuner(110);
    CHECK(e.tuner.read(48000).name()=="A2");
    CHECK(e.chain()[0]->drive.engaged && e.chain()[1]->delay.engaged);
    e.hearGuitar=true;
    e.inputGain.db=0;
    e.outputGain.db=-20;
    for(int i=0;i<8;++i) render();
    for(int i=0;i<128;++i) {
        CHECK(std::abs(ports[1].samples[i]-ports[0].samples[i]*.1f)<1e-6f);
        CHECK(ports[2].samples[i]==ports[1].samples[i]);
    }
    e.hearGuitar=false;
    playForTuner(110);
    e.tuning=false;
    e.outputGain.db=0;
    for(int i=0;i<15;++i) render();
    CHECK(e.outPeak>0.001f);
    CHECK(e.start(in,{},{},{},{},true).isEmpty());
    CHECK(e.tuning && server.connections==1);
    playForTuner(329.63);
    CHECK(e.tuner.read(48000).name()=="E4");
    e.stop();
    CHECK(!e.tuning && e.tuner.read(48000).note<0);
}

void testMasterLevels() {
    Engine e;
    CHECK(e.open().isEmpty());
    auto input=e.ports(Audio,Output)[0], output=e.ports(Audio,Input)[0];
    auto start=[&]{ CHECK(e.start(input,output,{},{}).isEmpty()); };
    std::fill_n(ports[0].samples,128,.05f);
    e.inputGain.db=20;
    e.outputGain.db=-20;
    start();
    render();
    CHECK(std::abs(e.inPeak-.5f)<1e-6f && std::abs(e.outPeak-.05f)<1e-6f);
    CHECK(std::abs(ports[1].samples[0]-.05f)<1e-6f);
    e.outputGain.db=Gain::mute;
    render();
    CHECK(ports[1].samples[0]>.049f && ports[1].samples[127]<.04f);
    for(int i=0;i<3;++i) render();
    CHECK(ports[1].samples[127]==0 && ports[2].samples[127]==0);
    e.outputGain.db=12;
    for(int i=0;i<4;++i) render();
    CHECK(ports[1].samples[127]==1.f && e.outPeak>1);
    e.inputGain.db=Gain::mute;
    for(int i=0;i<4;++i) render();
    CHECK(ports[1].samples[127]==0);

    // At 100% mix the dry signal plus first echo reaches 1.6 before output trim.
    std::fill_n(ports[0].samples,128,.8f);
    e.inputGain.db=0;
    e.outputGain.db=-20;
    e.chain()[1]->delay.time=0;
    e.chain()[1]->delay.feedback=0;
    e.chain()[1]->delay.mix=100;
    e.chain()[1]->delay.engaged=true;
    start();
    for(int i=0;i<8;++i) render();
    CHECK(std::abs(ports[1].samples[127]-.16f)<1e-5f);
    CHECK(e.chain()[1]->delay.mix==100 && e.chain()[0]->drive.level==50);

    // Compare the entire chain to the same pedals driven by pre-scaled samples.
    e.chain()[0]->drive.engaged=true;
    e.inputGain.db=20;
    start();
    Pedal drive;
    drive.engaged=true;
    drive.prepare(48000);
    drive.reset();
    Delay delay;
    delay.time=0; delay.feedback=0; delay.mix=100; delay.engaged=true;
    delay.reset(48000);
    for(int b=0;b<20;++b) {
        for(int i=0;i<128;++i) ports[0].samples[i]=.0024f*std::sin((128*b+i)*.04f);
        render();
        for(int i=0;i<128;++i) {
            float expected=delay.process(drive.process(ports[0].samples[i]*10.f))*.1f;
            CHECK(std::abs(ports[1].samples[i]-expected)<1e-6f);
        }
    }
}

void testObsSend(QApplication &app) {
    // Simulate the external process and its JACK ports without touching a live desktop.
    QTemporaryDir bin;
    CHECK(bin.isValid());
    auto path=qgetenv("PATH");
    auto program=bin.filePath("pw-loopback");
    QFile helper(program);
    CHECK(helper.open(QIODevice::WriteOnly));
    helper.write(R"(#!/bin/sh
test "$PIPEWIRE_AUTOCONNECT" = false || exit 1
printf '%s\n' "$@" > "$0.args"
exec /bin/sleep 20
)");
    helper.close();
    CHECK(helper.setPermissions(QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
    qputenv("PATH",bin.path().toUtf8()+":"+path);
    auto waitFor=[&](auto ready) {
        QElapsedTimer elapsed;
        elapsed.start();
        while(!ready() && elapsed.elapsed()<2500) {
            app.processEvents();
            QThread::msleep(10);
        }
        CHECK(ready());
    };
    {
        Board board;
        auto mute=board.findChild<QPushButton*>("masterMute");
        auto toggle=board.findChild<QPushButton*>("sendObs");
        auto slider=board.findChild<QSlider*>("obsDb");
        auto output=board.findChild<QSlider*>("outputDb");
        auto tune=board.findChild<QPushButton*>("tune");
        CHECK(toggle && !toggle->isChecked() && !slider->isEnabled());
        CHECK(server.active);
        std::fill_n(ports[0].samples,128,.25f);
        render();
        CHECK(ports[1].samples[0]==.25f && ports[4].samples[0]==0 && ports[5].samples[0]==0);
        toggle->click();
        CHECK(slider->isEnabled());
        feedVisible=true;
        waitFor([]{return server.connections==5;});
        QFile args(program+".args");
        waitFor([&]{return args.size()>0;});
        CHECK(args.open(QIODevice::ReadOnly));
        auto props=args.readAll();
        CHECK(props.contains("node.autoconnect=false") && props.contains("media.class=Audio/Source"));
        CHECK(props.contains("node.description=\"Resonance Guitar\"") && props.contains(feedName()));
        // Relink only the lost side without restarting the board.
        server.obsR=false;
        --server.connections;
        waitFor([]{return server.connections==5 && server.obsR;});
        // At 0 dB OBS Level the send follows every sample of the Output ramp.
        board.findChild<QPushButton*>("stomp")->click();
        board.findChild<QPushButton*>("delayStomp")->click();
        for(int block=0;block<30;++block) {
            if(block==8) output->setValue(-12);
            if(block==18) output->setValue(0);
            for(int i=0;i<128;++i) ports[0].samples[i]=.25f*std::cos(i*.1f);
            render();
            for(int i=0;i<128;++i) {
                CHECK(ports[1].samples[i]==ports[4].samples[i]);
                CHECK(ports[4].samples[i]==ports[5].samples[i]);
            }
        }
        CHECK(std::abs(ports[4].samples[0]-.25f)>.01f);
        board.findChild<QPushButton*>("stomp")->click();
        board.findChild<QPushButton*>("delayStomp")->click();
        output->setValue(-20);
        slider->setValue(-20);
        for(int i=0;i<12;++i) render();
        CHECK(std::abs(ports[1].samples[0]-.025f)<1e-6f);
        CHECK(std::abs(ports[4].samples[0]-.0025f)<1e-6f);
        // Wait for the 480-sample gain ramp before checking the first sample of a block.
        output->setValue(Gain::mute);
        for(int i=0;i<5;++i) render();
        CHECK(ports[1].samples[0]==0 && ports[4].samples[0]==0 && ports[5].samples[0]==0);
        output->setValue(0);
        for(int i=0;i<5;++i) render();
        CHECK(ports[1].samples[0]==.25f && std::abs(ports[4].samples[0]-.025f)<1e-6f);
        tune->click();
        render();
        CHECK(ports[4].samples[0]==0 && ports[5].samples[0]==0);
        board.findChild<QPushButton*>("hearGuitar")->click();
        for(int i=0;i<6;++i) render();
        CHECK(ports[1].samples[0]==.25f && ports[4].samples[0]==0 && ports[5].samples[0]==0);
        tune->click();
        render();
        CHECK(ports[4].samples[0]<.001f); // clean tuner monitor must not leak during the crossfade
        for(int i=0;i<4;++i) render();
        CHECK(std::abs(ports[4].samples[0]-.025f)<1e-6f);
        mute->click();
        for(int i=0;i<4;++i) render();
        CHECK(server.active && server.connections==5 && ports[1].samples[0]==0);
        CHECK(ports[4].samples[0]==0 && ports[5].samples[0]==0);
        mute->click();
        for(int i=0;i<4;++i) render();
        CHECK(ports[1].samples[0]==.25f && std::abs(ports[4].samples[0]-.025f)<1e-6f);
        auto route=board.findChildren<QComboBox*>();
        for(auto box:route) if(box->accessibleName()=="OUTPUT DEVICE") {
            box->setCurrentIndex(0);
            CHECK(!server.active && toggle->isChecked());
            box->setCurrentIndex(1);
        }
        waitFor([]{return server.connections==5;});
        render();
        CHECK(ports[1].samples[0]==.25f && std::abs(ports[4].samples[0]-.025f)<1e-6f);
        board.resize(1050,750);
        board.show();
        app.processEvents();
        CHECK(board.grab().save("obs-preview.png"));
        CHECK(args.remove());
    }
    {
        Board board;
        auto toggle=board.findChild<QPushButton*>("sendObs");
        CHECK(toggle->isChecked() && board.findChild<QSlider*>("obsDb")->value()==-20);
        CHECK(server.active);
        waitFor([]{return server.connections==5;});
        // Make a replacement microphone impossible. OBS must keep the original
        // one through every mute and unmute, with both JACK links intact.
        waitFor([&]{return QFileInfo(program+".args").size()>0;});
        CHECK(helper.remove());
        qputenv("PATH",bin.path().toUtf8());
        for(int i=0;i<3;++i) {
            toggle->click();
            app.processEvents();
            render();
            CHECK(ports[1].samples[0]==.25f && ports[4].samples[0]==0 && ports[5].samples[0]==0);
            toggle->click();
            app.processEvents();
            render();
            CHECK(toggle->isChecked() && server.connections==5);
            CHECK(std::abs(ports[4].samples[0]-.025f)<1e-6f && ports[4].samples[0]==ports[5].samples[0]);
        }
        toggle->click();
    }
    {
        feedVisible=false;
        Board board;
        CHECK(server.active);
        auto toggle=board.findChild<QPushButton*>("sendObs");
        CHECK(!toggle->isChecked());
        toggle->click();
        waitFor([&]{return !toggle->isChecked();});
        CHECK(server.active && board.findChild<QLabel*>("obsStatus")->text().contains("pipewire-bin"));
    }
    qputenv("PATH",path);
    QSettings("Resonance","Pedalboard").remove("obsDb");
}

void testFaders() {
    {
        Board b;
        auto input=b.findChild<QSlider*>("inputDb");
        auto output=b.findChild<QSlider*>("outputDb");
        CHECK(input && output && input->value()==0 && output->value()==0);
        input->setValue(9);
        output->setValue(-14);
    }
    Board b;
    for(auto f:b.findChildren<QSlider*>()) {
        if(f->objectName()=="obsDb") continue;
        CHECK(f->value()==(f->objectName()=="inputDb"?9:-14));
        QMouseEvent event(QEvent::MouseButtonDblClick,QPointF(5,5),QPointF(5,5),
                          Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(f,&event);
        CHECK(f->value()==0);
    }
}

void testChain() {
    Engine e;
    CHECK(e.open().isEmpty());
    auto in=e.ports(Audio,Output)[0],out=e.ports(Audio,Input)[0];
    auto midi=e.ports(Midi,Output)[0];
    e.chain()[1]->delay.time=8; // 100 ms, not aligned to a 128-frame callback.
    e.chain()[1]->delay.feedback=0;
    e.chain()[1]->delay.mix=50;
    e.chain()[0]->drive.engaged=true;
    e.chain()[1]->delay.engaged=true;
    CHECK(e.start(in,out,{},midi).isEmpty());
    std::vector<float> samples;
    for(int block=0;block<80;++block) {
        for(int i=0;i<128;++i) {
            int n=block*128+i;
            ports[0].samples[i]=n<1800?.024f*std::sin(n*.04f):0.f;
        }
        render();
        samples.insert(samples.end(),ports[1].samples,ports[1].samples+128);
    }
    float peak=0;
    for(int i=0;i<1800;++i) {
        peak=std::max(peak,std::abs(samples[i]));
        CHECK(std::abs(samples[4800+i]-.5f*samples[i])<1e-5f);
    }
    CHECK(peak>.01f);
    unsigned char drive[]={0xb0,20,127},echo[]={0xb0,21,127};
    e.chain()[0]->drive.mapping=0xb014;
    e.chain()[1]->delay.mapping=Footswitch::Learn;
    messages={{32,3,echo}};
    render();
    CHECK(e.chain()[1]->delay.mapping==0xb015 && e.chain()[1]->delay.engaged && e.chain()[0]->drive.engaged);
    messages={{16,3,drive}};
    render();
    CHECK(e.chain()[1]->delay.engaged && !e.chain()[0]->drive.engaged);
    messages={{32,3,drive},{55,3,echo}};
    render();
    CHECK(!e.chain()[1]->delay.engaged && e.chain()[0]->drive.engaged);
}

void testEngine() {
    Engine engine;
    CHECK(engine.open().isEmpty());
    auto in=engine.ports(Audio,Output)[0], l=engine.ports(Audio,Input)[0],
         r=engine.ports(Audio,Input)[1], m=engine.ports(Midi,Output)[0];
    auto capture=engine.ports(Audio,Output);
    CHECK(capture.size()==4 && engine.ports(Audio,Input).size()==2);
    expectedInput=2;
    CHECK(engine.start(capture[1],l,r,{}).isEmpty());
    CHECK(server.connections==3);
    engine.stop();
    expectedInput=1;
    CHECK(!engine.start(in,l,l,m).isEmpty());
    CHECK(!engine.start(in,l,"gone",m).isEmpty());
    CHECK(!server.active && !server.connections);
    CHECK(engine.start(in,l,r,m).isEmpty());
    CHECK(server.connections==4);
    for(auto &sample:ports[0].samples) sample=0.1f;
    render();
    for(int i=0;i<128;++i) CHECK(ports[1].samples[i]==0.1f && ports[2].samples[i]==0.1f);
    auto &p=engine.chain()[0]->drive;
    p.mapping=Pedal::Learn;
    unsigned char cc[]={0xb2,33,127},release[]={0xb2,33,0},other[]={0xb1,33,127};
    messages={{0,3,cc},{12,3,release},{22,3,other}};
    render();
    CHECK(p.mapping==0xb221 && !p.engaged);
    messages={{64,3,cc},{96,3,release}};
    render();
    CHECK(p.engaged && ports[1].samples[63]==0.1f && ports[1].samples[127]<0.09f);
    for(int i=0;i<20;++i) render();
    CHECK(std::abs(ports[1].samples[127])<0.002f);
    messages={{0,3,cc}};
    for(int i=0;i<20;++i) render();
    CHECK(!p.engaged && ports[1].samples[127]==0.1f);
    unsigned char pc[]={0xc0,4},note[]={0x90,45,120};
    for(Event e: {Event{0,2,pc},Event{0,3,note}}) {
        p.mapping=Pedal::Learn;
        p.midi(e); CHECK(!p.engaged);
        p.midi(e); CHECK(p.engaged);
        p.midi(e); CHECK(!p.engaged);
    }
    engine.stop();
    CHECK(!server.active && !engine.running());
    QTemporaryDir dir;
    for(int format:{SF_FORMAT_WAV,SF_FORMAT_FLAC}) {
        auto path=dir.filePath("test");
        {
            SndfileHandle f(path.toStdString(),SFM_WRITE,format|SF_FORMAT_PCM_16,2,48000);
            float data[]={0.25,0.75,-0.5,-0.25};
            CHECK(f.writef(data,2)==2);
        }
        CHECK(engine.start({},l,{},{},path).isEmpty());
        CHECK(server.connections==1);
        render();
        CHECK(std::abs(ports[1].samples[126]-0.5f)<0.00004f && std::abs(ports[1].samples[127]+0.375f)<0.00004f);
        engine.stop();
    }
    server.shutdown(server.context);
    CHECK(engine.lost && !engine.running());
    CHECK(engine.open().isEmpty() && !engine.lost);
}
void testDevices() {
    auto os=DeviceNames::parse(R"([
      {"type":"PipeWire:Interface:Node","id":5,"info":{"props":{
       "media.class":"Audio/Source","node.nick":"usb","node.description":"Guitar interface"}}},
      {"type":"PipeWire:Interface:Node","id":7,"info":{"props":{
       "media.class":"Audio/Sink","node.name":"hw","node.description":"Headphones"}}},
      {"type":"PipeWire:Interface:Port","info":{"props":{
       "node.id":7,"port.alias":"stereo:playback_MONO"}}}
    ])");
    QStringList inputs={"usb:capture_AUX10","usb:capture_AUX1","usb:capture_AUX0",
                        "usb:monitor_FL","OBS:output_1","OBS:output_2",
                        "pw-loopback/ResonanceFeed_123:input_FL","Resonance Guitar:capture_FL"};
    auto devices=audioDevices(inputs,{},os.inputs,false);
    CHECK(devices.size()==1 && devices[0].label=="Guitar interface");
    CHECK(devices[0].ports==QStringList({"usb:capture_AUX0","usb:capture_AUX1","usb:capture_AUX10"}));
    CHECK(audioDevices(inputs,{},os.inputs,true).size()==2);
    auto outputs=audioDevices({"hw:playback_RL","hw:playback_FR","hw:playback_FL",
                               "stereo:playback_MONO","Browser:input"},{},os.outputs,false);
    CHECK(outputs.size()==2 && outputs[0].label=="Headphones");
    CHECK(outputs[0].ports[0]=="hw:playback_FL" && outputs[0].ports[1]=="hw:playback_FR");
    CHECK(outputs[1].ports.size()==1 && outputs[1].label=="Headphones (2)");
}
void testKnobDrag(Board &board) {
    auto knobs=board.findChildren<QDial*>();
    CHECK(knobs.size()==6);
    for(auto knob:knobs) {
        int initial=knob->value();
        auto send=[&](QEvent::Type type,int offset) {
            QPoint pos=knob->rect().center()+QPoint(0,offset);
            QMouseEvent event(type,pos,knob->mapToGlobal(pos),
                              type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton,
                              type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton,
                              Qt::NoModifier);
            QApplication::sendEvent(knob,&event);
        };
        for(int target:{100,0,51,initial}) {
            int offset=knob->value()-target;
            send(QEvent::MouseButtonPress,0);
            send(QEvent::MouseMove,offset);
            CHECK(knob->value()==target);
            send(QEvent::MouseButtonRelease,offset);
            CHECK(knob->value()==target && !knob->isSliderDown());
        }
    }
}

void testModulation() {
    for(auto kind:{Kind::Flanger,Kind::Phaser}) for(unsigned hz:{44100,48000,96000,192000}) {
        Unit effect(kind);
        effect.reset(hz);
        CHECK(effect.process(.2f)==.2f);
        effect.mod.engaged=true;
        effect.mod.speed=100;
        effect.mod.depth=100;
        effect.prepare(hz,false);
        float difference=0;
        for(unsigned i=0;i<hz/2;++i) {
            float x=.1f*std::sin(6.2831853f*440*i/hz);
            float y=effect.process(x);
            CHECK(std::isfinite(y) && std::abs(y)<1);
            difference+=std::abs(y-x);
        }
        CHECK(difference>hz*.005f);
        effect.mod.engaged=false;
        for(unsigned i=0;i<hz/6;++i) effect.process(0);
        CHECK(effect.process(-.25f)==-.25f);
    }
}

void testRack() {
    Engine e;
    CHECK(e.open().isEmpty());
    auto guitar=e.ports(Audio,Output)[0],out=e.ports(Audio,Input)[0];
    CHECK(e.start(guitar,out,{},e.ports(Midi,Output)[0]).isEmpty());
    auto flanger=std::make_shared<Unit>(Kind::Flanger);
    auto phaser=std::make_shared<Unit>(Kind::Phaser);
    flanger->mod.engaged=true;
    phaser->mod.mapping=Footswitch::Learn;
    CHECK(e.replace({flanger,phaser}).isEmpty());
    unsigned char press[]={0xb0,41,127};
    messages={{0,3,press}};
    render();
    CHECK(phaser->mod.mapping==0xb029 && !phaser->mod.engaged);
    messages={{30,3,press}};
    render();
    CHECK(phaser->mod.engaged && flanger->mod.engaged);
    CHECK(e.replace({phaser,flanger}).isEmpty());
    CHECK(e.chain()[0]->mod.mapping==0xb029);
    CHECK(e.replace({}).isEmpty());
    std::fill_n(ports[0].samples,128,.02f);
    render(); render();
    CHECK(ports[1].samples[127]==.02f && server.connections==3);
    // Compare against independent serial reference effects, including a second flanger.
    Chain rack,reference;
    for(auto kind:{Kind::Flanger,Kind::Ember,Kind::Phaser,Kind::Flanger,Kind::Delay}) {
        for(auto chain:{&rack,&reference}) {
            auto u=std::make_shared<Unit>(kind);
            u->bypass().engaged=true;
            u->reset(48000);
            chain->push_back(u);
        }
    }
    CHECK(e.replace(rack).isEmpty());
    for(int b=0;b<200;++b) {
        for(int i=0;i<128;++i) ports[0].samples[i]=.03f*std::sin(.05f*(128*b+i));
        render();
        for(int i=0;i<128;++i) {
            float y=ports[0].samples[i];
            for(auto &u:reference) y=u->process(y);
            if(b>2) CHECK(std::abs(ports[1].samples[i]-y)<1e-5f);
        }
    }
    CHECK(server.active && server.connections==3);
    e.inputGain.db=7; e.outputGain.db=-9;
    rack[0]->mod.speed=19;
    rack[0]->mod.mapping=0xb02b;
    rack[3]->mod.speed=72;
    const QString title="Intro / solo #1";
    auto original=Presets::snapshot(e);
    CHECK(Presets::save(title,original).isEmpty());
    CHECK(Presets::names().contains(title));
    int in=0,level=0;
    Chain restored;
    CHECK(Presets::load(title,restored,in,level).isEmpty());
    CHECK(in==7 && level==-9);
    CHECK(e.replace(restored).isEmpty());
    CHECK(Presets::snapshot(e)==original);
    CHECK(e.chain()[0]->mod.speed==19 && e.chain()[3]->mod.speed==72);
    CHECK(e.chain()[0]->mod.mapping==0xb02b);
    CHECK(Presets::remove(title).isEmpty());
    auto missing=std::make_shared<Unit>(Kind::Capture);
    missing->filename="nonexistent-test-capture.nam";
    Engine broken;
    CHECK(broken.replace({missing}).isEmpty());
    CHECK(Presets::save(title,Presets::snapshot(broken)).isEmpty());
    CHECK(!Presets::load(title,restored,in,level).isEmpty());
    CHECK(restored.size()==5 && Presets::snapshot(e)==original);
    CHECK(Presets::remove(title).isEmpty());
    std::fill_n(ports[0].samples,128,0.f);
}

void testSongBoards(QApplication &app) {
    auto saveAs=[](Board &b,QString name) {
        QTimer::singleShot(0,&b,[name]{
            auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            CHECK(dialog);
            dialog->setTextValue(name);
            dialog->accept();
        });
        b.findChild<QPushButton*>("saveAs")->click();
        CHECK(Presets::names().contains(name));
    };
    {
        Board b;
        b.resize(1200,760);
        b.show();
        app.processEvents();
        CHECK(server.active);
        CHECK(server.active);
        auto add=b.findChild<QPushButton*>("addPedal");
        for(QString type:{"Flanger","Phaser"}) {
            for(auto action:add->menu()->actions()) if(action->text()==type) action->trigger();
            render();
        }
        for(int step=0;step<2;++step) {
            for(auto button:b.findChildren<QPushButton*>()) if(button->accessibleName()=="Move right Drift") {
                button->click();
                break;
            }
            render();
        }
        for(auto button:b.findChildren<QPushButton*>()) {
            if(button->objectName()=="stomp" || button->objectName()=="delayStomp") button->click();
        }
        auto targets=b.findChildren<QComboBox*>();
        for(auto combo:targets) if(combo->accessibleName()=="MIDI TARGET") {
            CHECK(combo->count()==4 && combo->itemText(3).contains("Drift"));
        }
        b.findChildren<QDial*>()[3]->setValue(61);
        saveAs(b,"Midnight solo");
        for(int i=0;i<128;++i) ports[0].samples[i]=.024f*std::cos(6.2831853f*i/128);
        for(int i=0;i<35;++i) render();
        QEventLoop wait;
        QTimer::singleShot(60,&wait,&QEventLoop::quit); wait.exec();
        CHECK(b.grab().save("board-preview.png"));
        b.findChild<QPushButton*>("newBoard")->click();
        CHECK(b.findChildren<QDial*>().isEmpty());
        for(auto action:add->menu()->actions()) if(action->text()=="Phaser") action->trigger();
        CHECK(b.findChildren<QDial*>().size()==3);
        saveAs(b,"Quiet verse");
        auto picker=b.findChild<QComboBox*>("boards");
        for(QString name:{"Midnight solo","Quiet verse","Midnight solo"}) {
            int row=picker->findData(name);
            CHECK(row>0);
            picker->setCurrentIndex(row);
            picker->activated(row);
            render();
            CHECK(server.active && server.connections==3);
            CHECK(b.findChildren<QDial*>().size()==(name=="Quiet verse"?3:12));
        }
    }
    {
        Board b;
        CHECK(b.findChild<QComboBox*>("boards")->currentText()=="Midnight solo");
        auto knobs=b.findChildren<QDial*>();
        CHECK(knobs.size()==12 && knobs[3]->value()==61);
        for(auto button:b.findChildren<QPushButton*>()) if(button->accessibleName()=="Remove Flanger") {
            button->click(); break;
        }
        CHECK(b.findChildren<QDial*>().size()==9);
        QTimer::singleShot(0,&b,[]{
            auto box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            CHECK(box);
            box->button(QMessageBox::Cancel)->click();
        });
        QCloseEvent close;
        QApplication::sendEvent(&b,&close);
        CHECK(!close.isAccepted());
        b.findChild<QPushButton*>("saveBoard")->click();
        Chain updated;
        int in=0,out=0;
        CHECK(Presets::load("Midnight solo",updated,in,out).isEmpty());
        CHECK(updated.size()==3);
    }
    CHECK(Presets::remove("Midnight solo").isEmpty());
    CHECK(Presets::remove("Quiet verse").isEmpty());
    QSettings("Resonance","Pedalboard").remove("lastBoard");
    std::fill_n(ports[0].samples,128,0.f);
}

void testAutoRouting(QApplication &app) {
    auto box=[](Board &board,const QString &label) -> QComboBox* {
        for(auto combo:board.findChildren<QComboBox*>())
            if(combo->accessibleName()==label) return combo;
        qFatal("Missing selector");
    };
    auto waitFor=[&](auto condition) {
        QElapsedTimer timer;
        timer.start();
        while(!condition() && timer.elapsed()<3000) {
            app.processEvents();
            QThread::msleep(10);
        }
        CHECK(condition());
    };
    QSettings settings("Resonance","Pedalboard");
    settings.remove("routing");
    {
        scarlettVisible=false;
        Board board;
        auto input=box(board,"INPUT DEVICE");
        auto output=box(board,"OUTPUT DEVICE");
        auto channel=box(board,"CHANNEL");
        auto midi=box(board,"MIDI FOOTSWITCH");
        auto led=board.findChild<QLabel*>("connection");
        CHECK(!server.active && input->currentIndex()==0 && output->currentIndex()==0);
        CHECK(led && !led->property("online").toBool());
        scarlettVisible=true;
        waitFor([]{return server.active;});
        CHECK(led->property("online").toBool() && server.connections==3);
        CHECK(input->isEnabled() && output->isEnabled() && channel->isEnabled() && midi->isEnabled());
        expectedInput=4;
        channel->setCurrentIndex(3);
        CHECK(server.active && server.input && server.connections==3);
        midi->setCurrentIndex(1);
        CHECK(server.active && server.midi && server.connections==4);
        int count=activations;
        for(auto b:board.findChildren<QPushButton*>()) if(b->text()=="Refresh") b->click();
        CHECK(channel->currentIndex()==3 && activations==count);
        auto mute=board.findChild<QPushButton*>("masterMute");
        mute->click();
        CHECK(activations==count && server.active);
        scarlettVisible=false;
        waitFor([]{return !server.active;});
        CHECK(input->currentIndex()==0 && output->currentIndex()==0 && mute->isChecked());
        CHECK(!led->property("online").toBool());
        scarlettVisible=true;
        midiVisible=false;
        waitFor([]{return server.active;});
        CHECK(channel->currentIndex()==3 && server.connections==3 && !server.midi);
        std::fill_n(ports[0].samples,128,.1f);
        render();
        CHECK(ports[1].samples[0]==0 && ports[2].samples[0]==0);
        mute->click();
        for(int i=0;i<4;++i) render();
        CHECK(ports[1].samples[0]==.1f);
        midiVisible=true;
        waitFor([]{return server.midi;});
        CHECK(server.connections==4);
        server.outL=false;
        waitFor([]{return server.outL;});
        CHECK(server.active && server.connections==4);
    }
    {
        Board board;
        CHECK(server.active && server.connections==4 && box(board,"CHANNEL")->currentIndex()==3);
        serverAvailable=false;
        server.shutdown(server.context);
        waitFor([]{return !server.active;});
        serverAvailable=true;
        waitFor([]{return server.active;});
        CHECK(server.connections==4 && box(board,"CHANNEL")->currentIndex()==3);
        auto output=box(board,"OUTPUT DEVICE");
        auto tune=board.findChild<QPushButton*>("tune");
        output->setCurrentIndex(0);
        CHECK(!server.active);
        tune->click();
        CHECK(tune->isChecked() && server.active && server.connections==1);
        playForTuner(110);
        tune->click();
        CHECK(!server.active);
        output->setCurrentIndex(1);
        CHECK(server.active && server.connections==4);
        QTemporaryDir dir;
        auto path=dir.filePath("demo.wav");
        {
            SndfileHandle f(path.toStdString(),SFM_WRITE,SF_FORMAT_WAV|SF_FORMAT_PCM_16,1,48000);
            float tone=.25f;
            CHECK(f.writef(&tone,1)==1);
        }
        QTimer::singleShot(0,&board,[&]{
            auto dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            CHECK(dialog);
            dialog->selectFile(path);
            static_cast<QDialog*>(dialog)->accept();
        });
        for(auto button:board.findChildren<QPushButton*>()) if(button->text()=="Loop…") button->click();
        CHECK(!server.input && server.active && server.connections==3);
        render();
        CHECK(std::abs(ports[1].samples[0]-.25f)<1e-4f);
        box(board,"INPUT DEVICE")->setCurrentIndex(1);
        CHECK(server.active && server.input && server.connections==4);
        box(board,"INPUT DEVICE")->setCurrentIndex(0);
        CHECK(!server.active);
    }
    {
        Board board;
        CHECK(!server.active); // Explicitly clearing a device survives restart.
        box(board,"INPUT DEVICE")->setCurrentIndex(1);
        CHECK(server.active && server.connections==4 && box(board,"CHANNEL")->currentIndex()==3);
    }
    settings.remove("routing");
    expectedInput=1;

    // Simulate a desktop launch with an initially unavailable mixer. Never
    // invoke the real hardware helper from a test.
    QTemporaryDir dir;
    CHECK(dir.isValid());
    QFile helper(dir.filePath("check-scarlett.py"));
    CHECK(helper.open(QIODevice::WriteOnly));
    helper.write(R"PY(
import pathlib, sys, time
assert sys.argv[1:] == ["--watch"]
print("ROUTE Cannot read USB 3 routing.", flush=True)
while not pathlib.Path(__file__).with_suffix(".ready").exists():
    time.sleep(.02)
print("ROUTE ready", flush=True)
sys.stdin.buffer.read()
)PY");
    helper.close();
    surroundProfile=true;
    {
        Board board(helper.fileName());
        board.show();
        app.processEvents();
        auto setup=board.findChild<QPushButton*>("guitarSetup");
        auto channel=box(board,"CHANNEL");
        CHECK(setup && setup->isVisible() && server.active);
        auto answerPrompt=[&](QMessageBox::StandardButton answer) {
            QTimer::singleShot(0,&board,[answer] {
                auto dialog=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                CHECK(dialog);
                dialog->button(answer)->click();
            });
        };
        answerPrompt(QMessageBox::Cancel);
        setup->click();
        CHECK(server.active && !settings.value("routing/directInput").toBool());

        // Reproduce an eight-second scan with real callbacks but digital
        // silence on all four ports. Accept the suggested fix from the dialog.
        QTimer callbacks;
        QObject::connect(&callbacks,&QTimer::timeout,&board,[&] {
            auto dialog=QApplication::activeModalWidget();
            CHECK(dialog);
            auto fix=dialog->findChild<QPushButton*>("fixScarlett");
            CHECK(fix);
            if(!fix->isVisible()) {
                for(auto &port:probePorts) std::fill_n(port.samples,128,0.f);
                render(probeServer);
                return;
            }
            callbacks.stop();
            answerPrompt(QMessageBox::Yes);
            fix->click();
        });
        callbacks.start(20);
        board.findChild<QPushButton*>("findInput")->click();
        CHECK(!callbacks.isActive());
        waitFor([&]{
            for(auto label:board.findChildren<QLabel*>())
                if(label->text().contains("Cannot read USB 3")) return true;
            return false;
        });
        CHECK(!server.active && channel->currentText()!="Guitar 1");
        expectedInput=3;
        QFile flag(dir.filePath("check-scarlett.ready"));
        CHECK(flag.open(QIODevice::WriteOnly));
        flag.close();
        waitFor([]{return server.active;});
        CHECK(channel->currentText()=="Guitar 1" && !setup->isVisible());
        CHECK(settings.value("routing/directInput").toBool());
    }
    {
        Board board(helper.fileName());
        waitFor([]{return server.active;});
        auto channel=box(board,"CHANNEL");
        CHECK(channel->currentText()=="Guitar 1");
        expectedInput=1;
        board.findChild<QAction*>("directInput")->trigger();
        CHECK(server.active && channel->currentIndex()==0);
        CHECK(!settings.value("routing/directInput").toBool());
    }
    surroundProfile=false;
    settings.remove("routing");
    std::fill_n(ports[0].samples,128,0.f);
}

int main(int argc,char **argv) {
    QTemporaryDir settings;
    CHECK(settings.isValid());
    qputenv("XDG_CONFIG_HOME",settings.path().toUtf8());
    qputenv("XDG_DATA_HOME",settings.path().toUtf8());
    qputenv("XDG_CACHE_HOME",settings.path().toUtf8());
    // Keep pw-dump from applying real desktop labels to simulated JACK ports.
    qputenv("PIPEWIRE_REMOTE",settings.filePath("test-pipewire").toUtf8());
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc,argv);
    CHECK(QDir().mkpath(Storage::captures()));
    testDevices();
    testProbe();
    testNam();
    testMetal();
    testAmplifier();
    testAmpPicker(app);
    testPitch();
    testTuningTargets();
    testTuningPicker(app);
    testTuneBypass();
    testDelay();
    testMasterLevels();
    testFaders();
    testObsSend(app);
    testChain();
    testEngine();
    testModulation();
    testRack();
    testSongBoards(app);
    testAutoRouting(app);
    qputenv("RESONANCE_SCARLETT_DIRECT","1");
    {
        expectedInput=3;
        Board direct;
        for(auto box:direct.findChildren<QComboBox*>())
            if(box->accessibleName()=="CHANNEL") CHECK(box->currentText()=="Guitar 1");
        CHECK(server.active && server.connections==3);
    }
    qunsetenv("RESONANCE_SCARLETT_DIRECT");
    expectedInput=1;
    Board b;
    b.resize(1050,750);
    b.show(); app.processEvents();
    testKnobDrag(b);
    testImport(b);
    testSavedCapture(b);
    auto boxes=b.findChildren<QComboBox*>();
    CHECK(boxes.size()==7);
    for(auto box:boxes) {
        if(box->accessibleName()=="MIDI FOOTSWITCH") box->setCurrentIndex(1);
        else if(box->accessibleName()=="MIDI TARGET") CHECK(box->currentIndex()==0);
        else if(box->accessibleName()=="Saved boards" || box->accessibleName()=="Tuning") continue;
        else if(box->accessibleName()=="CHANNEL") {
            CHECK(box->count()==4);
            expectedInput=2;
            box->setCurrentIndex(1);
        } else {
            CHECK(box->count()==2 && box->currentText()=="Scarlett 2i2 4th Gen");
        }
    }
    for(auto button:b.findChildren<QPushButton*>())
        if(button->text()=="Refresh") button->click();
    auto mute=b.findChild<QPushButton*>("masterMute");
    auto boardSize=b.size();
    auto tune=b.findChild<QPushButton*>("tune");
    tune->click();
    CHECK(tune->isChecked() && server.active && server.connections==4);
    auto hear=b.findChild<QPushButton*>("hearGuitar");
    CHECK(hear && hear->isVisible() && !hear->isChecked());
    std::fill_n(ports[0].samples,128,.1f);
    for(int i=0;i<2;++i) {
        hear->click();
        CHECK(hear->isChecked() && server.connections==4);
        for(int j=0;j<3;++j) render();
        CHECK(ports[1].samples[0]==.1f && ports[2].samples[0]==.1f);
        hear->click();
        for(int j=0;j<3;++j) render();
        CHECK(ports[1].samples[0]==0 && ports[2].samples[0]==0);
    }
    hear->click();
    tune->click();
    CHECK(server.active && !tune->isChecked() && server.connections==4);
    for(int i=0;i<128;++i) ports[0].samples[i]=0.024f*std::cos(6.2831853f*i/128);
    b.findChild<QPushButton*>("stomp")->click();
    b.findChild<QPushButton*>("delayStomp")->click();
    for(int i=0;i<10;++i) render();
    CHECK(std::abs(ports[1].samples[0])<0.022f);
    auto learn=b.findChild<QPushButton*>("learn");
    CHECK(learn->isEnabled());
    learn->click();
    unsigned char cc[]={0xb0,20,127};
    messages={{32,3,cc}};
    render();
    CHECK(std::abs(ports[1].samples[127])<0.022f);
    QEventLoop wait;
    QTimer::singleShot(45,&wait,&QEventLoop::quit); wait.exec();
    CHECK(b.grab().save("preview.png"));
    messages={{0,3,cc}};
    for(int i=0;i<20;++i) render();
    CHECK(ports[1].samples[0]==0.024f);
    tune->click();
    playForTuner(108.9);
    QTimer::singleShot(60,&wait,&QEventLoop::quit); wait.exec();
    CHECK(b.size()==boardSize);
    CHECK(b.grab().save("tuner-preview.png"));
    CHECK(!hear->isChecked());
    hear->click();
    CHECK(server.connections==4);
    for(int i=0;i<4;++i) render();
    CHECK(ports[1].samples[64]==ports[0].samples[64]);
    CHECK(b.grab().save("tuner-monitor-preview.png"));
    tune->click();
    CHECK(!hear->isVisible());
    tune->click();
    CHECK(!hear->isChecked());
    playForTuner(110);
    tune->click();
    CHECK(server.active && !tune->isChecked());
    mute->click();
    CHECK(server.active && learn->isEnabled() && boxes[0]->isEnabled());
    for(int i=0;i<4;++i) render();
    CHECK(ports[1].samples[0]==0 && ports[2].samples[0]==0);
}
