#include "obssend.h"
#include "engine.h"
#include <QtWidgets>
#include <cmath>

ObsSend::ObsSend(Engine &engineRef):engine(engineRef) {
    setObjectName("obsStrip");
    setStyleSheet(R"(
        QWidget#obsStrip { background:#181c1e; }
        QPushButton#sendObs { padding:6px 12px; font-weight:bold; }
        QPushButton#sendObs:checked { background:#7ee6bc; color:#10291f; }
        QSlider { background:transparent; }
        QSlider::groove:horizontal { height:5px; background:#363d40; border-radius:2px; }
        QSlider::sub-page:horizontal { background:#529980; border-radius:2px; }
        QSlider::handle:horizontal { background:#dce6e2; width:12px; margin:-6px 0; border-radius:3px; }
        QSlider::handle:horizontal:disabled { background:#838d8c; }
        QProgressBar { background:#0b0d0e; border:none; border-radius:3px; }
        QProgressBar::chunk { background:#7ee6bc; border-radius:3px; }
        QLabel { color:#bcc9c7; }
    )");
    auto row=new QHBoxLayout(this);
    row->setContentsMargins(24,6,24,6);
    row->setSpacing(12);
    toggle=new QPushButton("Send to OBS");
    toggle->setObjectName("sendObs");
    toggle->setCheckable(true);
    row->addWidget(toggle);
    meter=new QProgressBar;
    meter->setAccessibleName("OBS send peak");
    meter->setTextVisible(false);
    meter->setRange(0,60);
    meter->setValue(0);
    meter->setFixedSize(86,8);
    row->addWidget(meter);
    row->addWidget(new QLabel("Level"));
    level=new QSlider(Qt::Horizontal);
    level->setAccessibleName("OBS recording level");
    level->setObjectName("obsDb");
    level->setRange(Gain::mute,12);
    level->setFixedWidth(130);
    level->setToolTip("Adjust OBS after Output. At 0 dB the recording matches Output.");
    row->addWidget(level);
    auto db=new QLabel;
    db->setFixedWidth(60);
    row->addWidget(db);
    status=new QLabel;
    status->setObjectName("obsStatus");
    status->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
    status->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    row->addWidget(status,1);
    auto help=new QPushButton("?");
    help->setFixedSize(28,28);
    help->setStyleSheet("padding:0; border-radius:14px;");
    help->setAccessibleName("How to record in OBS");
    help->setToolTip(help->accessibleName());
    row->addWidget(help);
    connect(help,&QPushButton::clicked,this,[this] {
        QMessageBox::information(this,"Record your pedalboard in OBS",
            "1. Choose your devices and turn on Send to OBS. Play a few notes "
            "and check the small meter beside the button.\n\n"
            "2. Open OBS normally. Under Sources, click + and choose "
            "Audio Input Capture (PulseAudio). Create a source and select "
            "Resonance Guitar as its device.\n\n"
            "3. Output controls both your speakers and OBS. Leave Level at "
            "0 dB to match Output, or adjust it for OBS only. Switch Send to OBS "
            "off to mute just the recording.\n\n"
            "Hearing the guitar twice? Leave audio monitoring off in OBS "
            "and mute Desktop Audio if it also captures the guitar.");
    });
    QSettings settings("Resonance","Pedalboard");
    level->setValue(settings.value("obsDb",0).toInt());
    auto setLevel=[this,db](int v) {
        engine.obsGain.db=v;
        db->setText(v==Gain::mute?"Mute":QString(v>0?"+%1 dB":"%1 dB").arg(v));
    };
    setLevel(level->value());
    connect(level,&QSlider::valueChanged,this,[setLevel](int v) {
        setLevel(v);
        QSettings("Resonance","Pedalboard").setValue("obsDb",v);
    });
    connect(toggle,&QPushButton::toggled,this,&ObsSend::setSending);
    connect(&bridge,&QProcess::started,this,&ObsSend::route);
    connect(&bridge,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart) fail("Install pipewire-bin to enable the OBS send.");
    });
    connect(&bridge,&QProcess::finished,this,[this]{
        if(toggle->isChecked()) fail("PipeWire stopped the OBS send. Click to retry.");
    });
    connect(&reconnect,&QTimer::timeout,this,&ObsSend::route);
    auto peaks=new QTimer(this);
    connect(peaks,&QTimer::timeout,this,[this] {
        float peak=engine.obsPeak.exchange(0);
        int value=peak>0?std::clamp(60+int(20*std::log10(peak)),0,60):0;
        meter->setValue(engine.running() && toggle->isChecked() && !engine.tuning
                        ?std::max(meter->value()-3,value):0);
    });
    peaks->start(50);
    feed=QString("ResonanceFeed_%1").arg(QCoreApplication::applicationPid());
    if(settings.value("sendObs",false).toBool()) toggle->setChecked(true);
    else setSending(false);
}

ObsSend::~ObsSend() {
    stopBridge();
}

void ObsSend::stopBridge() {
    reconnect.stop();
    engine.muteObs();
    QSignalBlocker block(bridge);
    if(bridge.state()!=QProcess::NotRunning) {
        bridge.terminate();
        if(!bridge.waitForFinished(300)) {
            bridge.kill();
            bridge.waitForFinished(300);
        }
    }
}

void ObsSend::setSending(bool on) {
    level->setEnabled(on);
    QSettings("Resonance","Pedalboard").setValue("sendObs",on);
    if(!on) {
        // OBS can stay attached to a removed source even after a new one
        // appears with the same name. Keep this one alive and feed it zeros.
        reconnect.stop();
        engine.muteObs();
        meter->setValue(0);
        status->setText(bridge.state()==QProcess::NotRunning
                        ?"Send the pedalboard output to OBS"
                        :"OBS send muted");
        return;
    }
    attempts=0;
    reconnect.start(200);
    if(bridge.state()!=QProcess::NotRunning) {
        route();
        return;
    }
    status->setText("Creating Resonance Guitar…");
    // Use a private recording stream, never the desktop's default mic. Configure
    // its stereo ports even before a recording application opens the source.
    const QString capture=QString(
        "media.class=Stream/Input/Audio node.name=%1 node.description=%1 "
        "node.nick=%1 application.name=%1 node.autoconnect=false "
        "adapter.auto-port-config={ mode=dsp position=preserve }").arg(feed);
    const QString source=
        "media.class=Audio/Source node.name=resonance_guitar "
        "node.description=\"Resonance Guitar\" node.nick=\"Resonance Guitar\" "
        "node.virtual=true priority.session=1 node.autoconnect=false";
    auto env=QProcessEnvironment::systemEnvironment();
    env.insert("PIPEWIRE_AUTOCONNECT","false");
    bridge.setProcessEnvironment(env);
    bridge.setProcessChannelMode(QProcess::ForwardedChannels);
    bridge.start("pw-loopback",{"-c","2","-m","[ FL FR ]","-i",capture,"-o",source});
}

void ObsSend::fail(const QString &message) {
    stopBridge();
    toggle->setChecked(false);
    status->setText(message);
}

void ObsSend::route() {
    if(!toggle->isChecked() || bridge.state()!=QProcess::Running) return;
    if(!engine.running() || engine.tuning) {
        engine.muteObs();
        attempts=0;
        status->setText(engine.tuning?"Tuning · OBS send muted":"Waiting for audio devices…");
    } else if(engine.routeObs(feed)) {
        attempts=0;
        if(engine.muted) status->setText("Master Mute · OBS send muted");
        else if(engine.outputGain.db==Gain::mute) status->setText("Output muted · Raise Output to send to OBS");
        else if(engine.obsGain.db==Gain::mute) status->setText("OBS muted · Raise Level to send to OBS");
        else status->setText("OBS  →  Audio Input Capture  →  Resonance Guitar");
    } else {
        status->setText("Connecting to Resonance Guitar…");
        if(++attempts>=25) {
            fail("Couldn’t link to PipeWire. Check audio and retry.");
            return;
        }
    }
    reconnect.setInterval(attempts?200:500);
}
