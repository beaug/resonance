#include "board.h"
#include "devices.h"
#ifdef _WIN32
#include "audio_win.h"
#endif
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileInfo>
#include <QMenu>
#include <QPushButton>
#include <QMessageBox>
#include <QSettings>
#include <QSignalBlocker>

namespace {
QString clientName(const QStringList &ports) {
    return ports.value(0).section(':',0,0);
}
QString channelKey(const QStringList &ports,bool directInput) {
    // Direct Scarlett sessions have a different physical channel map.
    const bool direct=directInput &&
                      clientName(ports).contains("Scarlett",Qt::CaseInsensitive);
    return "routing/channels/"+QString(clientName(ports).toUtf8().toHex())+(direct?"-direct":"");
}
QString deviceKey(bool input) {
#ifdef _WIN32
    if(configuredWinAudioMode()==WinAudioMode::Asio)
        return input?"routing/asio/input":"routing/asio/output";
#endif
    return input?"routing/input":"routing/output";
}
}

Board::~Board() {
    engine.stop();
    stopDirectInput();
}

void Board::stopDirectInput() {
    if(scarlett.state()==QProcess::NotRunning) return;
    QSignalBlocker block(scarlett);
    scarlett.closeWriteChannel();
    // Give amixer time to restore USB 3 before the helper exits.
    if(!scarlett.waitForFinished(15000)) {
        scarlett.kill();
        scarlett.waitForFinished(500);
    }
}

void Board::setupDirectInput(QMenu *menu,QString script) {
#ifdef _WIN32
    Q_UNUSED(menu);
    Q_UNUSED(script);
    return;
#else
    if(script.isEmpty()) script=QCoreApplication::applicationDirPath()+"/check-scarlett.py";
    if(!QFileInfo::exists(script)) return;
    auto action=menu->addAction("Scarlett 2i2 Gen 4 direct input");
    directAction=action;
    connect(guitarSetup,&QPushButton::clicked,action,&QAction::trigger);
    action->setObjectName("directInput");
    action->setCheckable(true);
    if(directInput) {
        // The legacy --scarlett launcher is already managing this route.
        action->setChecked(true);
        action->setEnabled(false);
        return;
    }
    // Starting Python only confirms that the helper exists. Wait for its
    // verified ALSA readback before labelling USB 3 or sending audio from it.
    connect(&scarlett,&QProcess::readyReadStandardOutput,this,[this]{
        while(scarlett.canReadLine()) {
            const QString line=QString::fromUtf8(scarlett.readLine()).trimmed();
            if(!line.startsWith("ROUTE ") || !directInput) continue;
            directReady=line=="ROUTE ready";
            directNotice=directReady?QString():line.mid(6);
            if(ready && !checking) {
                updateChannels();
                applyRoute();
            }
        }
    });
    auto apply=[this,action,script](bool enabled) {
        if(ready) engine.stop();
        directInput=enabled;
        directReady=false;
        directNotice="Connecting Scarlett Guitar 1…";
        if(enabled) {
            scarlett.setProcessChannelMode(QProcess::ForwardedErrorChannel);
            scarlett.start("/usr/bin/python3",{"-I",script,"--watch"});
            if(!scarlett.waitForStarted(2000)) {
                error="Unable to start the Scarlett helper.";
                directInput=false;
            }
        } else stopDirectInput();
        action->setChecked(directInput);
        QSettings("Resonance","Pedalboard").setValue("routing/directInput",directInput);
        if(ready) refresh();
    };
    connect(action,&QAction::triggered,this,[this,action,apply](bool on) {
        if(on && QMessageBox::question(this,"Use Scarlett direct input?",
           "Use the Scarlett’s front input 1 for your guitar? Turn down your speakers or headphones first.\n\n"
           "Resonance will route input 1 to USB channel 3 while open. Other apps using that channel "
           "will also hear input 1. The app remembers this choice and restores the original route "
           "when closed.", QMessageBox::Yes|QMessageBox::Cancel,
           QMessageBox::Cancel)!=QMessageBox::Yes) {
            action->setChecked(false);
            return;
        }
        if(on && guitarChannel()>=0) {
            const auto ports=source->currentData().toStringList();
            QSettings("Resonance","Pedalboard").setValue(channelKey(ports,true),ports[guitarChannel()]);
        }
        apply(on);
    });
    connect(&scarlett,&QProcess::finished,this,[this,apply]{
        error="The Scarlett helper stopped. Check your interface and retry.";
        apply(false);
    });
    if(QSettings("Resonance","Pedalboard").value("routing/directInput",false).toBool()) apply(true);
#endif
}

void Board::rememberDevice(QComboBox *box) {
    if(box->currentData().toString()=="loop") return;
    QSettings settings("Resonance","Pedalboard");
    settings.setValue(deviceKey(box==source),clientName(box->currentData().toStringList()));
}

void Board::rememberChannel() {
    if(channel->currentIndex()<0) return;
    QSettings("Resonance","Pedalboard").setValue(channelKey(source->currentData().toStringList(),directInput),channel->currentData());
}

void Board::refresh() {
    scanDevices(true);
}

void Board::scanDevices(bool force) {
    if(!ready || checking) return;
    if(engine.lost) engine.stop();
    routeError=engine.open();
    auto capture=engine.ports(Audio,Output);
    auto playback=engine.ports(Audio,Input);
    auto controllers=engine.ports(Midi,Output);
    // Enumerate JACK ports cheaply. Only re-read desktop names when something
    // actually changed, and never interrupt playback for unrelated graph edits.
    if(force || inputs!=capture || outputs!=playback || midiPorts!=controllers) {
        inputs=capture;
        outputs=playback;
        midiPorts=controllers;
        const auto names=routeError.isEmpty()?DeviceNames::read():DeviceNames{};
        QSettings settings("Resonance","Pedalboard");
        const bool wasLoop=source->currentData().toString()=="loop";
        QSignalBlocker blockInput(source),blockOutput(output),blockMidi(midi);
        auto fill=[&](QComboBox *box,const QStringList &ports,unsigned dir,const auto &labels,
                      const QString &key,QString placeholder) {
            auto devices=audioDevices(ports,engine.ports(Audio,dir|Physical),labels,apps->isChecked());
            auto wanted=settings.value(key);
            box->clear();
            box->addItem(placeholder);
            int selected=0;
            for(const auto &device:devices) {
                box->addItem(device.label,device.ports);
                // Only preselect the recognised guitar interface on first use.
                // A missing remembered interface must never fall back to another mic.
                if(wanted.isValid()?clientName(device.ports)==wanted.toString():
                   device.label.contains("Scarlett 2i2",Qt::CaseInsensitive)) {
                    if(!selected) selected=box->count()-1;
                }
            }
            if(!selected && !wanted.toString().isEmpty())
                box->setItemText(0,"Waiting for "+wanted.toString());
            box->setCurrentIndex(selected);
            box->setToolTip(box->currentText());
            if(selected && !wanted.isValid()) rememberDevice(box);
        };
        fill(source,inputs,Output,names.inputs,deviceKey(true),"Select input");
        fill(output,outputs,Input,names.outputs,deviceKey(false),"Select output");
        if(!clip.isEmpty()) {
            source->addItem("Loop • "+QFileInfo(clip).fileName(),"loop");
            if(wasLoop) source->setCurrentIndex(source->count()-1);
        }
        updateChannels();
        auto wanted=settings.value("routing/midi").toString();
        midi->clear();
        midi->addItem("Off");
        for(const auto &port:midiPorts) midi->addItem(port,port);
        int index=midi->findData(wanted);
        if(index<0 && !wanted.isEmpty()) {
            midi->addItem("Waiting for "+wanted);
            index=midi->count()-1;
        }
        midi->setCurrentIndex(std::max(0,index));
        midi->setToolTip(midi->currentText());
    }
    if(routeError.isEmpty()) applyRoute();
    else updateState();
}

int Board::guitarChannel() const {
    const auto ports=source->currentData().toStringList();
    const auto name=source->currentText()+" "+clientName(ports);
    if(!name.contains("Scarlett 2i2",Qt::CaseInsensitive) ||
       !(name.contains("4th Gen",Qt::CaseInsensitive) || name.contains("Gen 4",Qt::CaseInsensitive))) return -1;
    for(int i=0;i<ports.size();++i) {
        const auto port=ports[i].section(':',-1).toUpper();
        if(port=="CAPTURE_RL" || port=="CAPTURE_AUX2" || port=="CAPTURE_3") return i;
    }
    return -1;
}

#ifdef _WIN32
void Board::updateAsioNames() {
    if(engine.windowsAudio().mode()!=WinAudioMode::Asio) return;
    for(int i=0;i<channel->count();++i) {
        const auto port=channel->itemData(i).toString();
        const auto label=AsioBackend::inputName(port);
        if(label.isEmpty()) continue;
        channel->setItemText(i,label);
        channel->setItemData(i,label+"  /  "+port,Qt::ToolTipRole);
    }
    channel->setToolTip(channel->currentText());
}
#endif

void Board::updateChannels() {
    QSignalBlocker blocker(channel);
    channel->clear();
    auto ports=source->currentData().toStringList();
    const int guitarIndex=guitarChannel();
    guitarSetup->setVisible(directAction && !directInput && guitarIndex>=0);
    if(ports.isEmpty() || source->currentData().toString()=="loop") return;
    auto wanted=QSettings("Resonance","Pedalboard").value(channelKey(ports,directInput)).toString();
    int preferred=0;
    for(int i=0;i<ports.size();++i) {
        bool guitar=directReady && i==guitarIndex;
        channel->addItem(guitar?"Guitar 1":QString("Input %1").arg(i+1),ports[i]);
        channel->setItemData(i,ports[i],Qt::ToolTipRole);
        if(directInput && i==guitarIndex) preferred=i;
    }
    int selected=wanted.isEmpty()?preferred:channel->findData(wanted);
    if(directInput && guitarIndex>=0 && selected<0) selected=guitarIndex;
    channel->setCurrentIndex(selected);
    channel->setPlaceholderText("Select");
    channel->setToolTip(channel->currentText());
#ifdef _WIN32
    updateAsioNames();
#endif
}

void Board::applyRoute() {
    if(!ready || checking || engine.lost) return;
    const auto pair=output->currentData().toStringList();
    bool useLoop=source->currentData().toString()=="loop";
    Route next{channel->currentData().toString(),pair.value(0),pair.value(1),
               midi->currentData().toString(),useLoop?clip:QString()};
    if(directInput && !directReady && guitarChannel()>=0 && channel->currentIndex()==guitarChannel()) {
        if(engine.running()) engine.stop();
        obs.route();
        updateState();
        return;
    }
    // An input-only tuner may stay open even without a playback device.
    bool inputOnly=wantTuner && (tuneOnly || !engine.running() || next!=activeRoute);
    if(!engine.running() || next!=activeRoute ||
       !engine.linked(next.input,inputOnly?QString():next.left,inputOnly?QString():next.right,
                      inputOnly?QString():next.midi)) {
        if(engine.running()) engine.stop();
        tuneOnly=false;
        if(next.input.isEmpty() && !useLoop) {
            routeError=source->currentIndex()>0?"Select a guitar channel":"Waiting for input";
        } else if(next.left.isEmpty() && !wantTuner) {
            routeError="Waiting for output";
        } else if(wantTuner) {
            routeError=engine.start(next.input,{},{},{},{},true);
            tuneOnly=routeError.isEmpty();
        } else {
            routeError=engine.start(next.input,next.left,next.right,next.midi,next.file);
        }
        activeRoute=next;
#ifdef _WIN32
        updateAsioNames();
#endif
        obs.route();
    }
    updateState();
}
