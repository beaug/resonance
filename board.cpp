#include "storage.h"
#include "board.h"
#include "library.h"
#include "presets.h"
#include "probe.h"
#ifdef _WIN32
#include "audio_win.h"
#endif
#include <QtWidgets>
#include <algorithm>
#include <cmath>
#include <functional>

namespace {
const QStringList ampNames={"Clean","Crunch","High Gain","NAM amp…"};
const QColor mint("#7ee6bc"), ink("#251f1a"), white("#f5f3eb");

QFont face(int size,bool bold=true) {
#ifdef _WIN32
    QFont f("Segoe UI");
#else
    QFont f("Ubuntu");
#endif
    f.setPixelSize(size);
    f.setWeight(bold ? QFont::Bold : QFont::Normal);
    return f;
}
void label(QPainter &p,QRect rect,QString s,int pixels,QColor color) {
    p.setFont(face(pixels)); p.setPen(color);
    p.drawText(rect,Qt::AlignCenter,s);
}
void circle(QPainter &p,int r,QBrush brush,QColor edge=Qt::transparent) {
    p.setBrush(brush); p.setPen(edge);
    p.drawEllipse(QPoint(0,0),r,r);
}
class GainFader : public QSlider {
public:
    GainFader(QWidget *parent,Gain &gain,bool input):QSlider(Qt::Vertical,parent) {
        const QString key=input?"inputDb":"outputDb";
        setObjectName(key);
        setAccessibleName(input?"Global input gain":"Global output volume");
        setToolTip((input?accessibleName():QString("Output volume for playback and OBS"))+" • Double-click for 0 dB");
        setRange(Gain::mute,input?24:12);
        setPageStep(3);
        setCursor(Qt::SizeVerCursor);
        setFixedSize(34,208);
        setStyleSheet(R"(
            QSlider::groove:vertical { width:5px; background:#0d1011; border-radius:2px; }
            QSlider::add-page:vertical { background:#529980; border-radius:2px; }
            QSlider::handle:vertical { background:#dce6e2; border:1px solid #111617;
                height:16px; margin:0 -12px; border-radius:4px; }
            QSlider::handle:vertical:hover,QSlider::handle:vertical:focus { background:#7ee6bc; }
        )");
        setValue(QSettings("Resonance","Pedalboard").value(key,0).toInt());
        gain.db=value();
        connect(this,&QSlider::valueChanged,this,[&gain,key,parent](int db) {
            gain.db=db;
            QSettings("Resonance","Pedalboard").setValue(key,db);
            parent->update();
        });
    }
    QString display() const {
        if(value()==Gain::mute) return "MUTE";
        return QString(value()>0?"+%1 dB":"%1 dB").arg(value());
    }
private:
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        if(e->button()==Qt::LeftButton) setValue(0);
    }
};

class Knob : public QDial {
public:
    Knob(QWidget *parent,QString title,std::atomic<int> &param):QDial(parent) {
        setAccessibleName(title); setRange(0,100); setValue(param);
        setCursor(Qt::SizeVerCursor); setFixedSize(86,86);
        connect(this,&QDial::valueChanged,this,[&param](int v){ param=v; });
    }
private:
    int origin=0, initial=0;
    void mousePressEvent(QMouseEvent *e) override {
        if(e->button()!=Qt::LeftButton) return;
        origin=qRound(e->globalPosition().y());
        initial=value();
        setFocus();
        setSliderDown(true);
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if(isSliderDown() && e->buttons().testFlag(Qt::LeftButton))
            setValue(initial+origin-qRound(e->globalPosition().y()));
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        // QDial's default release would reinterpret the vertical drag as an angle.
        if(e->button()==Qt::LeftButton) setSliderDown(false);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        p.scale(width()/86.,height()/86.);
        p.translate(43,43);
        for(int i=0;i<=20;++i) {
            p.save(); p.rotate(-140+14*i);
            p.setPen(QPen(i*5<=value()?ink:QColor(75,45,29,100),2));
            p.drawLine(0,-40,0,i%5?-37:-34); p.restore();
        }
        p.translate(0,4); circle(p,31,QColor(65,26,10,130)); p.translate(0,-4);
        circle(p,31,QColor("#171819"));
        QLinearGradient rim(0,-29,0,29);
        rim.setColorAt(0,QColor("#616060")); rim.setColorAt(1,QColor("#151517"));
        circle(p,29,rim,hasFocus()?mint:QColor("#222324"));
        circle(p,24,QColor("#292a2a"),QColor("#171819"));
        p.rotate(-140+2.8*value());
        p.setPen(QPen(white,4,Qt::SolidLine,Qt::RoundCap));
        p.drawLine(0,-15,0,-26);
    }
};
} // namespace

class PedalCard : public QWidget {
    std::shared_ptr<Unit> unit;
    Knob *knobs[5];
    QPushButton *model=nullptr,*cab=nullptr;
    QPushButton *stomp;
    QStringList titles;
    int index;
    int knobX(int i) const { return width()/2+(i-1)*(width()-44)/3; }
public:
    PedalCard(std::shared_ptr<Unit> effect,int position,int count,QWidget *parent,
              std::function<void(int,int)> edit,QMenu *ampMenu):QWidget(parent),unit(effect),
              titles(effect->labels()),index(position) {
        setFixedHeight(408);
        auto params=unit->controls();
        for(int i=0;i<titles.size();++i) knobs[i]=new Knob(this,titles[i],*params[i]);
        stomp=new QPushButton(this);
        stomp->setObjectName(unit->kind==Kind::Delay?"delayStomp":"stomp");
        stomp->setAccessibleName("Toggle "+unit->title());
        stomp->setToolTip("Toggle "+unit->title());
        stomp->setCursor(Qt::PointingHandCursor);
        stomp->setStyleSheet("QPushButton {background:transparent; border:none;}");
        if(unit->kind==Kind::Amp) {
            setMinimumWidth(270);
            auto name=unit->amp.capture?unit->filename.chopped(4):ampNames[int(unit->amp.voice)];
            model=new QPushButton(this);
            model->setObjectName("ampModel");
            model->setAccessibleName("Amplifier model");
            model->setMenu(ampMenu);
            model->setToolTip(name);
            model->setStyleSheet("QPushButton {background:#1b1b19; color:#ffdc9f; font-weight:bold; padding:3px 15px;}");
            const QString style=R"(
                QPushButton {background:#242728; color:#ded9ca; padding:3px; font-size:12px; font-weight:bold;}
                QPushButton:checked {background:#7ee6bc; color:#10291f;}
            )";
            stomp->setText("Power");
            stomp->setObjectName("ampPower");
            stomp->setCheckable(true);
            stomp->setChecked(unit->amp.engaged);
            stomp->setStyleSheet(style);
            cab=new QPushButton("Cab",this);
            cab->setObjectName("ampCab");
            cab->setCheckable(true);
            cab->setChecked(unit->amp.cabinet);
            cab->setToolTip("Speaker cabinet filter. Turn off for captures that already include a cabinet.");
            cab->setStyleSheet(style);
            connect(cab,&QPushButton::toggled,this,[this](bool on){unit->amp.cabinet=on;});
        }
        connect(stomp,&QPushButton::clicked,this,[this]{
            auto &sw=unit->bypass();
            sw.engaged=!sw.engaged;
            update();
        });
        auto tools=new QHBoxLayout;
        tools->setSpacing(5);
        auto action=[&](QString icon,QString name,int direction,bool enabled) {
            auto b=new QPushButton(icon);
            b->setFixedSize(32,27);
            b->setStyleSheet("QPushButton {padding:0;font-size:17px;}");
            b->setToolTip(name);
            b->setAccessibleName(name+" "+unit->title());
            b->setEnabled(enabled);
            b->setCursor(Qt::PointingHandCursor);
            tools->addWidget(b);
            connect(b,&QPushButton::clicked,this,[edit,position,direction]{edit(position,direction);});
        };
        tools->addStretch();
        action("←","Move left",-1,index>0);
        auto number=new QLabel(QString("%1").arg(position+1,2,10,QChar('0')));
        number->setFont(face(12)); number->setAlignment(Qt::AlignCenter);
        number->setFixedWidth(26);
        tools->addWidget(number);
        action("→","Move right",1,index<count-1);
        tools->addSpacing(6);
        action("×","Remove",0,true);
        tools->addStretch();
        auto layout=new QVBoxLayout(this);
        layout->setContentsMargins(0,0,0,2);
        layout->addStretch();
        layout->addLayout(tools);
        if(!unit->filename.isEmpty()) setToolTip(unit->filename);
    }
    void tick() {
        if(model) stomp->setChecked(unit->amp.engaged);
        update();
    }
private:
    void resizeEvent(QResizeEvent*) override {
        if(model) {
            model->setGeometry(36,16,width()-72,34);
            model->setText(model->fontMetrics().elidedText(model->toolTip(),Qt::ElideRight,model->width()-42).replace("&","&&"));
            int spacing=(width()-62)/3;
            for(int i=0;i<5;++i) {
                bool top=i==0 || i==4;
                int x=width()/2+(top?(i==0?-1:1)*spacing*2/3:(i-2)*spacing);
                int d=std::min(spacing-5,top?72:65);
                knobs[i]->setFixedSize(d,d);
                knobs[i]->move(x-d/2,(top?121:232)-d/2);
            }
            stomp->setGeometry(width()/2-91,309,86,32);
            cab->setGeometry(width()/2+5,309,86,32);
            return;
        }
        int d=std::min(86,(width()-52)/3);
        for(int i=0;i<3;++i) {
            knobs[i]->setFixedSize(d,d);
            knobs[i]->move(knobX(i)-d/2,83-d/2);
        }
        stomp->setGeometry(width()/2-65,231,130,124);
    }
    void paintAmp(QPainter &p,int edge) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0,0,0,120));
        p.drawRoundedRect(-edge-3,11,edge*2+6,360,17,17);
        p.setPen(QPen(QColor("#635d53"),2));
        p.setBrush(QColor("#252423"));
        p.drawRoundedRect(-edge,4,edge*2,358,15,15);
        p.setPen(QPen(QColor("#3a3834"),1));
        for(int x=-edge+8;x<edge-6;x+=4) p.drawLine(x,298,x,352);
        QLinearGradient gold(0,58,0,293);
        gold.setColorAt(0,QColor("#f5d795"));
        gold.setColorAt(.55,QColor("#c9a46a"));
        gold.setColorAt(1,QColor("#e6c480"));
        p.setPen(QPen(QColor("#fff0c3"),1));
        p.setBrush(gold);
        p.drawRoundedRect(-edge+9,59,edge*2-18,234,6,6);
        p.setPen(QColor(68,44,22,75));
        p.drawLine(-edge+20,181,edge-20,181);
        for(int i=0;i<5;++i) {
            int x=knobs[i]->x()+knobs[i]->width()/2-width()/2;
            bool top=i==0 || i==4;
            label(p,{x-34,top?64:185,68,19},titles[i].toUpper(),11,ink);
            label(p,{x-34,top?158:267,68,20},QString::number(knobs[i]->value()),13,ink);
        }
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(width()/2,0);
        int edge=width()/2-15;
        auto kind=unit->kind;
        bool echo=kind==Kind::Delay;
        bool mod=kind==Kind::Flanger || kind==Kind::Phaser;
        QColor base;
        QString description;
        switch(kind) {
        case Kind::Ember: base=QColor("#f78140"); description="METAL DISTORTION"; break;
        case Kind::Delay: base=QColor("#69bafa"); description="DIGITAL DELAY"; break;
        case Kind::Phaser: base=QColor("#f4cc54"); description="SIX-STAGE PHASE"; break;
        case Kind::Flanger: base=QColor("#ba96ff"); description="JET FLANGE"; break;
        case Kind::Capture: base=mint; description=unit->filename.chopped(4); break;
        case Kind::Amp: break;
        }
        QLinearGradient plug(0,174,0,194);
        plug.setColorAt(0,Qt::darkGray); plug.setColorAt(.3,white); plug.setColorAt(1,QColor("#414344"));
        for(int dir:{-1,1}) {
            p.save(); p.scale(dir,1);
            p.fillRect(edge,174,10,20,plug);
            p.fillRect(edge+10,178,6,12,QColor("#101112"));
            p.restore();
        }
        if(kind==Kind::Amp) { paintAmp(p,edge); return; }
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0,0,0,115)); p.drawRoundedRect(-edge-3,12,edge*2+6,359,22,22);
        p.setBrush(base.darker(180)); p.drawRoundedRect(-edge,4,edge*2,360,18,18);
        QLinearGradient body(0,4,0,355);
        body.setColorAt(0,base.lighter(125)); body.setColorAt(.5,base);
        body.setColorAt(1,base.darker(116));
        p.setBrush(body); p.setPen(QPen(base.lighter(138),2));
        p.drawRoundedRect(-edge,4,edge*2,352,18,18);
        for(int x:{-edge+15,edge-15}) for(int y:{19,340}) {
            p.save(); p.translate(x,y); circle(p,5,QColor("#bfb6a6"),ink);
            p.rotate(x+y); p.setPen(QPen(ink,2)); p.drawLine(-3,0,3,0); p.restore();
        }
        for(int i=0;i<3;++i) {
            int x=knobX(i)-width()/2;
            label(p,{x-44,17,88,22},titles[i].toUpper(),width()<280?10:12,ink);
            int value=knobs[i]->value();
            QString display=QString::number(value);
            if(echo) display=i==0?QString::number(Delay::milliseconds(value))+" ms":
                QString::number(i==1?qRound(value*.9):value)+"%";
            if(mod) display=i==0?QString::number(Modulation::hertz(value),'f',2)+" Hz":display+"%";
            label(p,{x-44,127,88,18},display,width()<280?11:14,ink);
        }
        p.save(); p.translate(0,172); p.shear(-.18,0);
        auto font=face(std::min(47,edge*2/5)); font.setLetterSpacing(QFont::AbsoluteSpacing,-2);
        p.setFont(font); p.setPen(ink);
        p.drawText(QRect(-edge,-30,edge*2,57),Qt::AlignCenter,unit->title());
        p.restore();
        label(p,{-edge,196,edge*2,21},QFontMetrics(face(12)).elidedText(description,Qt::ElideRight,edge*2-19),12,ink);
        bool on=unit->bypass().engaged;
        p.save(); p.translate(0,231);
        if(on) {
            QRadialGradient glow(0,0,26);
            glow.setColorAt(0,QColor("#ffff94")); glow.setColorAt(1,QColor(255,255,30,0));
            circle(p,26,glow);
        }
        circle(p,9,ink); circle(p,6,on?mint:QColor("#524137"));
        p.translate(0,57);
        circle(p,36,QColor(66,23,2,115)); p.translate(0,-4);
        QConicalGradient metal(0,0,45);
        for(int i=0;i<=8;++i) metal.setColorAt(i/8.,i%2?QColor("#747575"):white);
        circle(p,35,metal,stomp->hasFocus()?mint:ink);
        circle(p,28,ink); circle(p,25,metal);
        p.translate(0,stomp->isDown()?0:-4);
        circle(p,21,QColor("#dedbd1"),QColor("#85847d"));
        circle(p,17,metal);
        p.restore();
        label(p,{-85,323,170,24},on?"ENGAGED":"BYPASSED",13,ink);
    }
};

class Canvas : public QWidget {
    Engine &engine;
    float peaks[2]={};
    GainFader *faders[2];
    QScrollArea *area;
    QWidget *strip=nullptr;
    QList<PedalCard*> cards;
    void arrange() {
        if(!strip) return;
        int available=area->viewport()->width();
        int extra=0;
        for(auto card:cards) extra+=std::max(0,card->minimumWidth()-202);
        int cardWidth=std::clamp((available-extra)/std::max(1,int(cards.size())),202,388);
        int total=cardWidth*cards.size()+extra;
        strip->setFixedSize(std::max(available,total),408);
        int x=(strip->width()-total)/2;
        for(auto card:cards) {
            int w=cardWidth+std::max(0,card->minimumWidth()-202);
            card->setGeometry(x,0,w,408);
            x+=w;
        }
    }
public:
    QMenu *ampMenu=nullptr;
    std::function<void(int,int)> edit;
    explicit Canvas(Engine &e):engine(e) {
        faders[0]=new GainFader(this,engine.inputGain,true);
        faders[1]=new GainFader(this,engine.outputGain,false);
        setMinimumSize(990,430);
        area=new QScrollArea(this);
        area->setFrameShape(QFrame::NoFrame);
        area->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setAlignment(Qt::AlignCenter);
        area->setStyleSheet("QScrollArea {background:transparent;} QScrollBar:horizontal{height:11px;}");
        area->viewport()->setAutoFillBackground(false);
        auto bind=[this](Qt::Key key,Kind kind) {
            auto shortcut=new QShortcut(QKeySequence(key),this);
            shortcut->setAutoRepeat(false);
            connect(shortcut,&QShortcut::activated,this,[this,kind]{
                for(auto &u:engine.chain()) {
                    if(u->kind!=kind && !(kind==Kind::Ember && u->kind==Kind::Capture)) continue;
                    auto &s=u->bypass();
                    s.engaged=!s.engaged;
                    break;
                }
            });
        };
        bind(Qt::Key_Space,Kind::Ember); bind(Qt::Key_D,Kind::Delay);
        bind(Qt::Key_F,Kind::Flanger); bind(Qt::Key_P,Kind::Phaser);
    }
    void rebuild(int focus=-1) {
        if(auto old=area->takeWidget()) old->deleteLater();
        cards.clear();
        strip=new QWidget;
        const auto &chain=engine.chain();
        for(size_t i=0;i<chain.size();++i)
            cards<<new PedalCard(chain[i],i,chain.size(),strip,edit,ampMenu);
        if(cards.isEmpty()) {
            auto layout=new QVBoxLayout(strip);
            auto message=new QLabel("Your board is empty. Choose + Pedal to add an effect.");
            message->setAlignment(Qt::AlignCenter);
            message->setStyleSheet("background:#151819; padding:24px;");
            layout->addWidget(message,0,Qt::AlignCenter);
        }
        area->setWidget(strip);
        strip->setAutoFillBackground(false);
        arrange();
        if(focus>=0 && focus<cards.size()) area->ensureWidgetVisible(cards[focus],0,0);
        update();
    }
    void gains(int in,int out) {
        faders[0]->setValue(in); faders[1]->setValue(out);
    }
    void tick(float a,float b) {
        peaks[0]=std::max(a,peaks[0]*0.89f); peaks[1]=std::max(b,peaks[1]*0.89f);
        for(auto card:cards) card->tick();
        update();
    }
private:
    void resizeEvent(QResizeEvent*) override {
        area->setGeometry(110,0,width()-220,height());
        for(int i=0;i<2;++i)
            faders[i]->move((i?width()-55:55)+2,height()/2-107);
        arrange();
    }
    void meter(QPainter &p,int x,int side) {
        p.save(); p.translate(x,0);
        p.setBrush(QColor("#202426")); p.setPen(QColor("#414648"));
        p.drawRoundedRect(-47,-171,94,342,13,13);
        label(p,{-47,-159,94,20},side?"OUTPUT":"INPUT",13,white);
        label(p,{-47,-139,94,22},faders[side]->display(),15,mint);
        float db=20*std::log10(std::max(peaks[side],1e-5f));
        for(int i=0;i<30;++i) {
            QColor c=i<24?mint:i<29?QColor("#ffc46c"):QColor("#ff6754");
            p.fillRect(-33,96-i*7,25,5,db>=-58+i*2?c:QColor("#373d3f"));
        }
        label(p,{-47,112,94,18},"PEAK",10,QColor("#abb5b4"));
        label(p,{-47,132,94,22},db<-58?"−∞ dB":QString::number(db,'f',1)+" dB",12,
              db>=0?QColor("#ff6754"):QColor("#abb5b4"));
        p.restore();
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(),QColor("#151819"));
        p.translate(width()/2,height()/2);
        p.setPen(QPen(QColor("#2a2e30"),2));
        for(int y=-height()/40;y<=height()/40;++y)
            for(int x=-width()/40;x<=width()/40;++x) p.drawPoint(x*20,y*20);
        p.setRenderHint(QPainter::Antialiasing);
        int mx=width()/2-55;
        p.fillRect(-mx,-6,2*mx,12,QColor("#080a0a"));
        p.fillRect(-mx,-4,2*mx,2,QColor("#343636"));
        meter(p,-mx,0); meter(p,mx,1);
    }
};

class TunerView : public QWidget {
    Pitch pitch;
    TuningTarget target;
    QComboBox *selector;
    const GuitarTuning *preset=nullptr;
    std::array<QPushButton*,6> strings{};
    int locked=-1;

    void selectTuning() {
        int index=selector->currentIndex();
        preset=index>=0 && index<int(std::size(guitarTunings))?&guitarTunings[index]:nullptr;
        locked=-1;
        for(int i=0;i<int(strings.size());++i) {
            strings[i]->setVisible(preset!=nullptr);
            if(!preset) continue;
            QString name=Pitch{0,preset->notes[i]}.name(preset->flats);
            strings[i]->setText(name);
            strings[i]->setAccessibleName(QString("String %1, %2").arg(6-i).arg(name));
        }
        showPitch(pitch);
    }
public:
    QPushButton *monitor;
    TunerView() {
        setMinimumSize(990,430);
        setAccessibleName("Guitar tuner");
        auto layout=new QHBoxLayout(this);
        layout->setContentsMargins(24,14,24,14);
        selector=new QComboBox;
        selector->setObjectName("tuningPreset");
        selector->setAccessibleName("Tuning");
        selector->setToolTip("Choose a tuning");
        selector->setMinimumWidth(150);
        for(const auto &tuning:guitarTunings) selector->addItem(tuning.name);
        selector->addItem("Chromatic");
        selector->setCurrentText(QSettings("Resonance","Pedalboard").value("tuningPreset").toString());
        layout->addWidget(selector,0,Qt::AlignTop);
        layout->addStretch();
        monitor=new QPushButton("Hear guitar");
        monitor->setObjectName("hearGuitar");
        monitor->setCheckable(true);
        monitor->setStyleSheet("QPushButton:checked {background:#7ee6bc; color:#10291f;}");
        layout->addWidget(monitor,0,Qt::AlignTop);
        for(int i=0;i<int(strings.size());++i) {
            auto button=new QPushButton(this);
            strings[i]=button;
            button->setObjectName(QString("tunerString%1").arg(6-i));
            button->setFont(face(18));
            button->setCheckable(true);
            button->setToolTip("Click to lock this string. Click again for automatic detection.");
            connect(button,&QPushButton::clicked,this,[this,i](bool checked) {
                locked=checked?i:-1;
                showPitch(pitch);
            });
        }
        connect(selector,&QComboBox::currentTextChanged,this,[this](const QString &name) {
            QSettings("Resonance","Pedalboard").setValue("tuningPreset",name);
            selectTuning();
        });
        selectTuning();
    }
    void showPitch(Pitch value) {
        pitch=value;
        target=preset?preset->target(value,locked):TuningTarget{-1,value.note,value.cents};
        for(int i=0;i<int(strings.size());++i) {
            auto button=strings[i];
            button->setChecked(i==locked);
            QString style;
            if(i==target.stringIndex) {
                if(value.note<0) style="border:2px solid #7ee6bc;";
                else style=std::abs(target.cents)<=3?"background:#7ee6bc; color:#251f1a;"
                                                      :"background:#ffad65; color:#251f1a;";
            }
            if(button->styleSheet()!=style) button->setStyleSheet(style);
        }
        update();
    }
private:
    void hideEvent(QHideEvent*) override {
        locked=-1;
        showPitch({});
    }
    void resizeEvent(QResizeEvent*) override {
        for(int i=0;i<int(strings.size());++i)
            strings[i]->setGeometry(width()/2+(i-3)*94+6,height()/2+155,82,39);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(),QColor("#151819"));
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(width()/2,height()/2);
        const QColor subtle("#a7b3b2");
        bool playing=pitch.note>=0;
        bool choose=playing && target.note<0;
        bool centered=playing && !choose && std::abs(target.cents)<=3;
        QColor accent=!playing?subtle:centered?mint:QColor("#ffad65");
        const bool listening=monitor->isChecked();
        label(p,{-400,-202,800,22},listening
              ?"TUNER    •    A4 = 440 Hz    •    CLEAN GUITAR"
              :"TUNER    •    A4 = 440 Hz    •    OUTPUT MUTED",14,listening?mint:subtle);
        bool flats=preset && preset->flats;
        QString note=choose?pitch.name(flats):Pitch{0,target.note}.name(flats);
        label(p,{-300,-179,600,110},note,94,centered?mint:white);
        QString detail=playing?QString("%1 Hz     /     %2%3 cents")
            .arg(pitch.hz,0,'f',2).arg(target.cents>=0?"+":"").arg(target.cents,0,'f',1)
            :"Pluck one string and let it ring";
        if(choose) detail=QString("Detected pitch    /    %1 Hz").arg(pitch.hz,0,'f',2);
        else if(playing && target.note!=pitch.note)
            detail="Playing "+pitch.name(flats)+"     /     "+detail;
        label(p,{-410,-64,820,28},detail,20,white);
        constexpr int unit=8;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#23463e"));
        p.drawRoundedRect(-3*unit,-21,6*unit,68,6,6);
        for(int i=-50;i<=50;i+=2) {
            int x=i*unit;
            bool major=i%10==0;
            p.setPen(QPen(std::abs(i)<=3?mint:major?subtle:QColor("#505d60"),major?3:2));
            p.drawLine(x,31,x,major?-9:12);
            if(major) label(p,{x-26,49,52,22},(i>0?"+":"")+QString::number(i),13,i==0?mint:subtle);
        }
        if(playing && !choose) {
            int pos=qRound(std::clamp(target.cents,-50.,50.)*unit);
            p.setPen(QPen(accent,5,Qt::SolidLine,Qt::RoundCap));
            p.drawLine(pos,-14,pos,38);
            p.setBrush(accent);
            p.drawEllipse(QPoint(pos,-14),5,5);
            if(std::abs(target.cents)>50) {
                int sign=pos<0?-1:1;
                p.setPen(Qt::NoPen);
                p.drawPolygon(QPolygon{{pos+10*sign,2},{pos+21*sign,12},{pos+10*sign,22}});
            }
        }
        QString guide=!playing?"Listening…":choose?"Click the string you’re tuning":centered?"In tune":
            target.cents<0?"Flat   •   Tune up ↑":"Sharp   •   Tune down ↓";
        label(p,{-400,80,800,35},guide,24,accent);
        if(preset) {
            QString hint=locked<0?"LOW TO HIGH    •    CLICK A NOTE TO LOCK"
                :QString("STRING %1 LOCKED    •    CLICK AGAIN FOR AUTO").arg(6-locked);
            label(p,{-300,124,600,20},hint,12,subtle);
        }
    }
};

Board::Board(QString directHelper) {
    setWindowTitle("Resonance • Pedalboard");
    resize(1120,760);
    setFont(face(14,false));
    setStyleSheet(R"(
      Board,QWidget#shell { background:#202426; }
      QWidget { color:#f5f3eb; }
      QLabel { background:transparent; }
      QMenu,QMessageBox,QInputDialog {background:#222729; color:#f5f3eb;}
      QMenu::item {padding:8px 20px;}
      QMenu::item:selected {background:#386352;}
      QInputDialog QLineEdit {background:#151819; padding:8px; color:#f5f3eb;}
      QPushButton,QComboBox { background:#303638; padding:8px 12px; border:1px solid #464d50; border-radius:6px; }
      QPushButton:hover,QComboBox:hover { border-color:#7ee6bc; }
      QPushButton:disabled,QComboBox:disabled {color:#899193;}
      QComboBox QAbstractItemView {background:#272d2f;selection-background-color:#386352;}
      QPushButton#tune {color:#7ee6bc; border-color:#53977e; font-weight:bold;}
      QPushButton#tune:checked {background:#7ee6bc; color:#10291f;}
      QPushButton#tune:disabled {color:#899193; border-color:#464d50;}
      QPushButton#masterMute {background:#7ee6bc;color:#10291f;font-weight:bold;}
      QPushButton#masterMute:disabled {background:#505857;color:#b0b9b7;}
      QPushButton#masterMute:checked {background:#ffad83;color:#27160c;}
    )");
    setObjectName("shell");
    auto layout=new QVBoxLayout(this);
    layout->setContentsMargins(0,0,0,0); layout->setSpacing(0);
    auto row=[&](int margin) {
        auto r=new QHBoxLayout;
        r->setContentsMargins(24,margin,24,margin); r->setSpacing(12);
        layout->addLayout(r); return r;
    };
    auto combo=[&](QHBoxLayout *r,QString name) {
        auto group=new QVBoxLayout; group->setSpacing(5);
        auto title=new QLabel(name); title->setFont(face(11));
        title->setStyleSheet("color:#aeb8b6");
        auto box=new QComboBox;
        box->setAccessibleName(name);
        box->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        box->setMinimumWidth(110);
        connect(box,&QComboBox::currentTextChanged,box,&QWidget::setToolTip);
        group->addWidget(title); group->addWidget(box);
        r->addLayout(group,1);
        return box;
    };
    auto top=row(9);
    auto logo=new QLabel("▂▅█▆▃"); logo->setStyleSheet("color:#7ee6bc");
    top->addWidget(logo);
    auto name=new QLabel("Resonance"); name->setFont(face(23)); top->addWidget(name);
    ampButton=new QPushButton("+ Amp");
    ampButton->setObjectName("ampPicker");
    ampButton->setStyleSheet("QPushButton {color:#ffdc9f; font-weight:bold;}");
    ampButton->setToolTip("Select a built-in amplifier or load a NAM amp capture");
    auto ampMenu=new QMenu(ampButton);
    ampButton->setMenu(ampMenu);
    for(int i=0;i<ampNames.size();++i) {
        if(i==int(AmpVoice::Nam)) ampMenu->addSeparator();
        auto action=ampMenu->addAction(ampNames[i]);
        connect(action,&QAction::triggered,this,[this,i]{chooseAmp(AmpVoice(i));});
    }
    top->addWidget(ampButton);
    top->addStretch();
    status=new QLabel; status->setWordWrap(true); status->setTextFormat(Qt::PlainText);
    status->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    status->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
    top->addWidget(status,4);
    indicator=new QLabel("●");
    indicator->setObjectName("connection");
    top->addWidget(indicator);
    guitarSetup=new QPushButton("Set up Guitar 1");
    guitarSetup->setObjectName("guitarSetup");
    guitarSetup->setStyleSheet("QPushButton {color:#7ee6bc; border-color:#53977e;}");
    guitarSetup->setToolTip("Use front input 1 on the Scarlett 2i2 Gen 4");
    guitarSetup->hide();
    top->addWidget(guitarSetup);
    findInput=new QPushButton("Find input");
    findInput->setObjectName("findInput");
    top->addWidget(findInput);
    connect(findInput,&QPushButton::clicked,this,&Board::checkInputs);
    mute=new QPushButton("Master Mute");
    mute->setObjectName("masterMute");
    mute->setCheckable(true);
    mute->setToolTip("Silence playback and OBS. Keep the tuner, input and MIDI running.");
    top->addWidget(mute);
    mute->setMinimumWidth(mute->sizeHint().width());
    auto routing=row(6);
#ifdef _WIN32
    audioBackend=combo(routing,"AUDIO");
    audioBackend->setObjectName("audioBackend");
    audioBackend->setFixedWidth(155);
    audioBackend->addItem("WASAPI (Shared)","wasapi-shared");
    audioBackend->addItem("WASAPI (Exclusive)","wasapi-exclusive");
    audioBackend->addItem("ASIO","asio");
    {
        auto &win=engine.windowsAudio();
        const QString cur=win.mode()==WinAudioMode::Asio?"asio"
            :(win.wasapiExclusive()?"wasapi-exclusive":"wasapi-shared");
        audioBackend->setCurrentIndex(std::max(0,audioBackend->findData(cur)));
    }
    asioPanel=new QPushButton("ASIO panel");
    asioPanel->setObjectName("asioPanel");
    asioPanel->setToolTip("Open the selected ASIO driver's control panel");
    asioPanel->setVisible(engine.windowsAudio().mode()==WinAudioMode::Asio);
    routing->addWidget(asioPanel,0,Qt::AlignBottom);
    connect(asioPanel,&QPushButton::clicked,this,[this] {
        const auto ports=source->currentData().toStringList();
        const QString drv=ports.value(0).section(':',0,0);
        if(!engine.windowsAudio().openAsioControlPanel(drv))
            error="Could not open an ASIO control panel. Select an ASIO driver first.";
        updateState();
    });
    connect(audioBackend,&QComboBox::currentIndexChanged,this,[this] {
        const QString sel=audioBackend->currentData().toString();
        auto &win=engine.windowsAudio();
        engine.stop();
        if(sel=="asio") {
            win.setMode(WinAudioMode::Asio);
        } else {
            win.setMode(WinAudioMode::Wasapi);
            win.setWasapiExclusive(sel=="wasapi-exclusive");
        }
        if(asioPanel) asioPanel->setVisible(sel=="asio");
        refresh();
    });
#endif
    source=combo(routing,"INPUT DEVICE");
    channel=combo(routing,"CHANNEL");
    channel->setFixedWidth(110);

    file=new QPushButton("Loop…"); file->setToolTip("Use a WAV or FLAC clip as input");
    routing->addWidget(file,0,Qt::AlignBottom);
    output=combo(routing,"OUTPUT DEVICE");
    apps=new QCheckBox("Show apps");
    apps->setToolTip("Include JACK applications for external effects");
    routing->addWidget(apps,0,Qt::AlignBottom);
    apps->setFixedHeight(36);
    apps->setChecked(QSettings("Resonance","Pedalboard").value("routing/showApps",false).toBool());
#ifdef _WIN32
    apps->setChecked(false);
    apps->hide();
#endif
    connect(apps,&QCheckBox::toggled,this,[this](bool show) {
        QSettings("Resonance","Pedalboard").setValue("routing/showApps",show);
        refresh();
    });
    scan=new QPushButton("Refresh"); routing->addWidget(scan,0,Qt::AlignBottom);
    canvas=new Canvas(engine);
    canvas->ampMenu=ampMenu;
    auto slotRow=row(6);
    slotRow->setSpacing(7);
    auto boardTitle=new QLabel("BOARD");
    boardTitle->setFont(face(11));
    boardTitle->setStyleSheet("color:#aeb8b6");
    slotRow->addWidget(boardTitle);
    boards=new QComboBox;
    boards->setAccessibleName("Saved boards");
    boards->setObjectName("boards");
    boards->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    boards->setMinimumWidth(130);
    slotRow->addWidget(boards,1);
    auto button=[&](QString title,QString id) {
        auto b=new QPushButton(title);
        b->setObjectName(id);
        slotRow->addWidget(b);
        return b;
    };
    create=button("New","newBoard");
    save=button("Save","saveBoard");
    save->setFixedWidth(82);
    save->setShortcut(QKeySequence::Save);
    save->setToolTip("Save board (Ctrl+S)");
    saveAs=button("Save as…","saveAs");
    saveAs->setShortcut(QKeySequence::SaveAs);
    more=button("•••","boardOptions");
    more->setToolTip("Board options");
    auto options=new QMenu(more);
    more->setMenu(options);
    setupDirectInput(options,directHelper);
    auto importFolder=options->addAction("Import NAM folder…");
    connect(importFolder,&QAction::triggered,this,[this]{
        auto folder=QFileDialog::getExistingDirectory(this,"Choose your old pedals folder",
                      QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
        if(folder.isEmpty()) return;
        auto result=Storage::importFolder(folder);
        QMessageBox::information(this,"NAM library",
            QString("Imported %1 captures. %2 already saved. %3 skipped.\n\n"
                    "Select a saved board to load its captures.").arg(result.copied).arg(result.existing).arg(result.skipped));
    });
    options->addSeparator();
    auto erase=options->addAction("Delete saved board…");
    connect(options,&QMenu::aboutToShow,this,[this,erase]{erase->setEnabled(!currentName.isEmpty());});
    connect(erase,&QAction::triggered,this,[this]{
        if(QMessageBox::question(this,"Delete board","Delete “"+currentName+"”? The pedals will stay open as a draft.",
                QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes) return;
        error=Presets::remove(currentName);
        if(error.isEmpty()) {
            currentName.clear();
            draft=true;
            saved={};
            listBoards();
        }
    });
    slotRow->addSpacing(8);
    add=button("+ Pedal","addPedal");
    add->setStyleSheet("QPushButton {color:#7ee6bc; font-weight:bold;}");
    auto choices=new QMenu(add);
    add->setMenu(choices);
    auto offer=[this,choices](QString text,Kind kind) {
        auto action=choices->addAction(text);
        connect(action,&QAction::triggered,this,[this,kind]{
            if(kind==Kind::Capture) { pickCapture(true); return; }
            Chain next=engine.chain();
            next.push_back(std::make_shared<Unit>(kind));
            install(std::move(next),int(engine.chain().size()));
        });
    };
    offer("Ember  ·  Distortion",Kind::Ember);
    offer("Drift  ·  Delay",Kind::Delay);
    offer("Flanger",Kind::Flanger);
    offer("Phaser",Kind::Phaser);
    offer("NAM capture…",Kind::Capture);
    library=button("NAM library…","library");
    library->setToolTip("Replace the first Ember or NAM pedal. Use + Pedal to add a separate capture.");
    ember=button("Use Ember","ember");
    tune=button("TUNE - BYPASS","tune");
    tune->setCheckable(true);
    tune->setToolTip("Tune silently or choose Hear guitar for clean playback. Press again to return.");
    connect(tune,&QPushButton::clicked,this,&Board::toggleTuner);
    connect(library,&QPushButton::clicked,this,[this]{pickCapture(false);});
    connect(ember,&QPushButton::clicked,this,[this]{
        Chain next=engine.chain();
        for(int i=0;i<int(next.size());++i) if(next[i]->kind==Kind::Capture) {
            auto replacement=std::make_shared<Unit>(Kind::Ember);
            replacement->drive.engaged=next[i]->drive.engaged.load();
            replacement->drive.mapping=next[i]->drive.mapping.load();
            for(int j=0;j<3;++j) *replacement->controls()[j]=next[i]->emberDefaults[j];
            next[i]=replacement;
            install(std::move(next),i);
            break;
        }
    });
    canvas->edit=[this](int index,int direction) {
        Chain next=engine.chain();
        if(direction) std::swap(next[index],next[index+direction]);
        else next.erase(next.begin()+index);
        install(std::move(next),index+direction);
    };
    connect(save,&QPushButton::clicked,this,[this]{saveBoard(false);});
    connect(saveAs,&QPushButton::clicked,this,[this]{saveBoard(true);});
    connect(create,&QPushButton::clicked,this,[this]{
        if(!canLeave()) return;
        install({},-1);
        currentName.clear();
        draft=true;
        saved=Presets::snapshot(engine);
        listBoards();
    });
    connect(boards,&QComboBox::activated,this,[this](int index){
        QString name=boards->itemData(index).toString();
        if(draft && index==0) return;
        if(canLeave()) openBoard(name);
        listBoards();
    });
    views=new QStackedLayout;
    views->addWidget(canvas);
    tunerView=new TunerView;
    connect(tunerView->monitor,&QPushButton::clicked,this,[this](bool on) {
        if(!engine.tuning) return;
        if(on && tuneOnly) {
            const auto ports=output->currentData().toStringList();
            if(!engine.connectPlayback(ports.value(0),ports.value(1))) {
                error="Couldn’t connect the output. Exit tuning and refresh devices.";
                tunerView->monitor->setChecked(false);
                updateState();
                return;
            }
            error.clear();
        }
        engine.hearGuitar=on;
        tunerView->update();
    });
    views->addWidget(tunerView);
    layout->addLayout(views,1);
    layout->addWidget(&obs);
    auto bottom=row(9);
    midi=combo(bottom,"MIDI FOOTSWITCH");
    target=combo(bottom,"MIDI TARGET");

    target->setFixedWidth(165);
    connect(target,&QComboBox::currentIndexChanged,this,[this]{
        for(auto &unit:engine.chain()) {
            int learning=Footswitch::Learn;
            unit->bypass().mapping.compare_exchange_strong(learning,Footswitch::Unbound);
        }
        updateState();
    });
    mapping=new QLabel; mapping->setMinimumWidth(160);
    bottom->addWidget(mapping,0,Qt::AlignBottom);
    mapping->setFixedHeight(36);
    learn=new QPushButton("Learn"); learn->setObjectName("learn"); bottom->addWidget(learn,0,Qt::AlignBottom);
    clear=new QPushButton("Clear"); bottom->addWidget(clear,0,Qt::AlignBottom);
    auto hint=new QLabel("Space / Drive    D / Delay    F / Flanger    P / Phaser");
    hint->setFont(face(12,false));
    hint->setStyleSheet("color:#abb6b6"); bottom->addWidget(hint,0,Qt::AlignBottom);
    hint->setFixedHeight(36);
    connect(mute,&QPushButton::toggled,this,[this](bool on) {
        engine.muted=on;
        mute->setText(on?"Unmute":"Master Mute");
        obs.route();
        updateState();
    });
    connect(source,&QComboBox::currentIndexChanged,this,[this] {
        rememberDevice(source);
        updateChannels();
        applyRoute();
    });
    connect(output,&QComboBox::currentIndexChanged,this,[this] {
        rememberDevice(output);
        applyRoute();
    });
    connect(channel,&QComboBox::currentIndexChanged,this,[this] {
        rememberChannel();
        applyRoute();
    });
    connect(midi,&QComboBox::currentIndexChanged,this,[this] {
        QSettings("Resonance","Pedalboard").setValue("routing/midi",midi->currentData().toString());
        applyRoute();
    });
    connect(scan,&QPushButton::clicked,this,&Board::refresh);
    connect(file,&QPushButton::clicked,this,[this] {
        auto path=QFileDialog::getOpenFileName(this,"Choose a loop",{},"Audio (*.wav *.flac *.WAV *.FLAC)");
        if(path.isEmpty()) return;
        clip=path;
        int index=source->findData("loop");
        QString label="Loop • "+QFileInfo(clip).fileName();
        if(index<0) source->addItem(label,"loop");
        else source->setItemText(index,label);
        if(source->currentData().toString()=="loop") applyRoute();
        else source->setCurrentIndex(source->findData("loop"));
    });
    connect(learn,&QPushButton::clicked,this,[this] {
        if(auto f=midiTarget()) f->mapping=f->mapping==Footswitch::Learn?Footswitch::Unbound:Footswitch::Learn;
    });
    connect(clear,&QPushButton::clicked,this,[this]{ if(auto f=midiTarget()) f->mapping=Footswitch::Unbound; });
    auto timer=new QTimer(this);
    connect(timer,&QTimer::timeout,this,&Board::updateState);
    timer->start(33);
    openBoard({});
    auto last=QSettings("Resonance","Pedalboard").value("lastBoard").toString();
    if(!last.isEmpty()) openBoard(last);
    listBoards();
    // Restore the board and its gain settings before making any audio links.
    ready=true;
    refresh();
    auto devices=new QTimer(this);
    connect(devices,&QTimer::timeout,this,[this]{scanDevices(false);});
    devices->start(900);
}

void Board::toggleTuner() {
    engine.hearGuitar=false;
    tunerView->monitor->setChecked(false);
    wantTuner=!wantTuner;
    if(!wantTuner && tuneOnly) {
        engine.stop();
        tuneOnly=false;
    } else if(engine.running()) {
        engine.tuner.clear();
        engine.tuning=wantTuner;
    }
    applyRoute();
    obs.route();
}

void Board::listBoards() {
    QSignalBlocker blocker(boards);
    boards->clear();
    if(draft) boards->addItem("Untitled");
    boards->addItem("Starter  ·  Ember + Drift",QString());
    const auto names=Presets::names();
    for(auto &name:names) boards->addItem(name,name);
    boards->setCurrentIndex(currentName.isEmpty()?0:boards->findData(currentName));
    boards->setToolTip(boards->currentText());
    QSettings("Resonance","Pedalboard").setValue("lastBoard",currentName);
}

bool Board::saveBoard(bool copy) {
    QString name=currentName;
    if(copy || name.isEmpty()) {
        bool ok=false;
        name=QInputDialog::getText(this,"Save board","Board or song name",QLineEdit::Normal,
                                   name.isEmpty()?QString():name+" copy",&ok).trimmed();
        if(!ok || name.isEmpty()) return false;
        if(Presets::names().contains(name) && QMessageBox::question(this,"Replace board",
            "Overwrite “"+name+"”?",QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes)
            return false;
    }
    auto snapshot=Presets::snapshot(engine);
    error=Presets::save(name,snapshot);
    if(!error.isEmpty()) { QMessageBox::warning(this,"Save failed",error); return false; }
    saved=snapshot;
    draft=false;
    currentName=name;
    listBoards();
    updateState();
    return true;
}

bool Board::canLeave() {
    if(Presets::snapshot(engine)==saved) return true;
    auto answer=QMessageBox::question(this,"Unsaved changes","Save changes to this board?",
        QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Save);
    return answer==QMessageBox::Discard || (answer==QMessageBox::Save && saveBoard(false));
}

void Board::closeEvent(QCloseEvent *event) {
    if(canLeave()) event->accept();
    else event->ignore();
}

void Board::openBoard(const QString &name) {
    Chain next;
    int in=engine.inputGain.db, out=engine.outputGain.db;
    if(name.isEmpty()) next=starterChain();
    else {
        error=Presets::load(name,next,in,out);
        if(!error.isEmpty()) return;
    }
    if(!install(std::move(next),0)) return;
    canvas->gains(in,out);
    currentName=name;
    draft=false;
    saved=Presets::snapshot(engine);
}

bool Board::install(Chain next,int focus) {
    if(next.size()>64) { error="A board can contain up to 64 pedals."; return false; }
    error=engine.replace(std::move(next));
    if(!error.isEmpty()) return false;
    if(ready && !engine.running()) applyRoute();
    bool hasAmp=std::any_of(engine.chain().begin(),engine.chain().end(),
                            [](const auto &u){return u->kind==Kind::Amp;});
    ampButton->setText(hasAmp?"Change amp":"+ Amp");
    canvas->rebuild(focus);
    QSignalBlocker blocker(target);
    target->clear();
    int number=0;
    for(auto &u:engine.chain()) {
        int learnKey=Footswitch::Learn;
        u->bypass().mapping.compare_exchange_strong(learnKey,Footswitch::Unbound);
        target->addItem(QString("%1  ·  %2").arg(++number).arg(u->title()));
    }
    target->setCurrentIndex(std::min(std::max(0,focus),target->count()-1));
    target->setToolTip(target->currentText());
    updateState();
    return true;
}

void Board::chooseAmp(AmpVoice voice) {
    auto unit=std::make_shared<Unit>(Kind::Amp);
    unit->amp.voice=voice;
    if(voice==AmpVoice::Nam) {
        Library picker(this,true);
        if(picker.exec()!=QDialog::Accepted || !picker.model) return;
        unit->filename=picker.filename;
        unit->amp.capture=std::move(picker.model);
        unit->amp.cabinet=false;
    }
    Chain next=engine.chain();
    auto it=std::find_if(next.begin(),next.end(),[](const auto &u){return u->kind==Kind::Amp;});
    if(it==next.end()) {
        auto delay=std::find_if(next.begin(),next.end(),[](const auto &u){return u->kind==Kind::Delay;});
        it=next.insert(delay,unit);
    } else {
        auto &previous=(*it)->amp;
        auto old=(*it)->controls(),params=unit->controls();
        for(size_t i=0;i<old.size();++i) *params[i]=old[i]->load();
        unit->amp.engaged=previous.engaged.load();
        unit->amp.mapping=previous.mapping.load();
        if(voice==previous.voice || (voice!=AmpVoice::Nam && previous.voice!=AmpVoice::Nam))
            unit->amp.cabinet=previous.cabinet.load();
        *it=unit;
    }
    int index=int(it-next.begin());
    install(std::move(next),index);
}

void Board::pickCapture(bool append) {
    Library picker(this);
    if(picker.exec()!=QDialog::Accepted || !picker.model) return;
    auto replacement=std::make_shared<Unit>(Kind::Capture);
    replacement->filename=picker.filename;
    replacement->drive.model=std::move(picker.model);
    Chain next=engine.chain();
    int index=int(next.size());
    if(!append) for(int i=0;i<int(next.size());++i) {
        if(next[i]->kind!=Kind::Ember && next[i]->kind!=Kind::Capture) continue;
        auto &previous=*next[i];
        replacement->drive.engaged=previous.drive.engaged.load();
        replacement->drive.mapping=previous.drive.mapping.load();
        replacement->emberDefaults=previous.emberDefaults;
        if(previous.kind==Kind::Ember)
            for(int j=0;j<3;++j) replacement->emberDefaults[j]=previous.controls()[j]->load();
        index=i;
        break;
    }
    if(index==int(next.size())) next.push_back(replacement);
    else next[index]=replacement;
    install(std::move(next),index);
}

Footswitch *Board::midiTarget() {
    int i=target->currentIndex();
    if(i<0 || i>=int(engine.chain().size())) return nullptr;
    return &engine.chain()[i]->bypass();
}
void Board::updateState() {
    int required=requiredRate(engine.chain());
    if(engine.running() && !tuneOnly && required && Frames(required)!=engine.rate) {
        engine.stop();
        routeError="Waiting for the NAM sample rate.";
    }
    bool live=engine.running();
    if(!live) tuneOnly=false;
    bool tuning=wantTuner;
    tune->setChecked(tuning);
    tune->setEnabled(tuning || (!engine.lost && channel->currentIndex()>=0));
    views->setCurrentIndex(tuning?1:0);
    if(tuning) {
        const bool available=live && output->currentIndex()>0;
        tunerView->monitor->setEnabled(available);
        tunerView->monitor->setChecked(engine.hearGuitar);
        tunerView->monitor->setToolTip(available
            ?"Play clean guitar through Output. Pedals are bypassed and the OBS send stays muted."
            :"Choose an output device to hear your guitar.");
        tunerView->showPitch(live?engine.tuner.read(engine.rate):Pitch{});
    }
    guitarSetup->setEnabled(!checking && !tuning);
    findInput->setEnabled(!checking && !tuning && !engine.lost && channel->count()>0);
    channel->setEnabled(channel->count()>1 || (channel->count() && channel->currentIndex()<0));
    source->setEnabled(!tuning);
#ifdef _WIN32
    if(audioBackend) audioBackend->setEnabled(!tuning);
    if(asioPanel) asioPanel->setEnabled(!tuning);
#endif
    midi->setEnabled(!tuning);
    apps->setEnabled(!tuning);
    bool hasNam=false;
    for(auto &u:engine.chain()) hasNam|=u->kind==Kind::Capture;
    ember->setVisible(hasNam);
    for(auto b:{ampButton,library,ember,add,create,saveAs,more}) b->setEnabled(!tuning);
    boards->setEnabled(!tuning);
    bool dirty=Presets::snapshot(engine)!=saved;
    save->setText(dirty?"Save *":"Save");
    save->setEnabled(!tuning && (dirty || currentName.isEmpty()));
    file->setEnabled(!tuning);
    bool connected=live && !tuning && !midi->currentData().toString().isEmpty();
    auto sw=midiTarget();
    learn->setEnabled(connected && sw);
    clear->setEnabled(sw && !tuning);
    int key=sw?sw->mapping.load():Footswitch::Unbound;
    if(sw && !connected && key==Footswitch::Learn) {
        sw->mapping=Pedal::Unbound;
        key=Pedal::Unbound;
    }
    learn->setText(key==Pedal::Learn?"Cancel":"Learn");
    if(key<0) mapping->setText(key==Pedal::Learn?"Press a switch…":"Unassigned");
    else {
        int type=key>>12;
        mapping->setText(QString("Ch %1   /   %2 %3").arg(1+((key>>8)&15))
             .arg(type==11?"CC":type==9?"Note":"PC").arg(key&127));
    }
    QString message=engine.lost?"Reconnecting to audio…":!routeError.isEmpty()?routeError:error;
    if(directInput && !directReady && guitarChannel()>=0) message=directNotice;
    if(checking) message="Checking inputs…";
    bool warning=!message.isEmpty();
    if(message.isEmpty()) message=QString("%1   •   %2 Hz   •   %3 frames")
        .arg(engine.muted?"Muted":tuning?"Tuning":live?"Live":"Waiting").arg(engine.rate.load()).arg(engine.bufferSize());
    if(indicator->property("online").isNull() || indicator->property("online").toBool()!=live) {
        indicator->setProperty("online",live);
        indicator->setStyleSheet(live?"color:#7ee6bc":"color:#929b9a");
        indicator->setAccessibleName(live?"Audio connected":"Audio waiting");
        indicator->setToolTip(indicator->accessibleName());
    }
    if(status->text()!=message) {
        status->setStyleSheet(warning || engine.muted?"color:#ffb18a":"color:#7ee6bc");
        status->setText(message);
    }
    if(!tuning) canvas->tick(engine.inPeak.exchange(0),engine.outPeak.exchange(0));
}

static QString decibels(float peak) {
    return peak>0 ? QString::number(20*std::log10(peak),'f',1)+" dBFS" : "silent";
}

void Board::checkInputs() {
    const auto ports=source->currentData().toStringList();
    checking=true;
    engine.stop();
    obs.route();
    updateState();
    auto resume=qScopeGuard([this]{checking=false; refresh();});
    auto probe=std::make_unique<InputProbe>();
    QDir().mkpath(Storage::diagnostics());
    QFile log(Storage::diagnostics()+"/input-check.txt");
    if(!log.open(QIODevice::WriteOnly|QIODevice::Truncate|QIODevice::Text))
        qWarning()<<log.errorString();
    auto report=[&](const QString &line) {
        if(log.isOpen()) { log.write(line.toUtf8()+"\n"); log.flush(); }
        qInfo().noquote()<<line;
    };
    report(QDateTime::currentDateTime().toString(Qt::ISODate)+"  "+source->currentText());
#ifdef _WIN32
    report(audioBackend->currentText()+"  /  "+channel->currentText()+"  /  "+output->currentText());
#endif
    for(int i=0;i<ports.size();++i) report(QString("Input %1 = %2").arg(i+1).arg(ports[i]));
    auto failure=probe->start(ports);
    if(!failure.isEmpty()) {
        report(failure);
        QMessageBox::warning(this,"Find input",failure);
        return;
    }
#ifdef _WIN32
    updateAsioNames();
#endif
    QDialog dialog(this);
    dialog.setWindowTitle("Find input");
    dialog.setStyleSheet("QDialog {background:#202426;}");
    dialog.setMinimumWidth(500);
    auto layout=new QVBoxLayout(&dialog);
    layout->setContentsMargins(24,24,24,24);
    layout->setSpacing(14);
    auto instruction=new QLabel("Mute the strings for 2 seconds…");
    instruction->setFont(face(19));
    instruction->setWordWrap(true);
    layout->addWidget(instruction);
    layout->addWidget(new QLabel("Input check only  •  No audio playback or recording"));
    auto streamStatus=new QLabel("Waiting for audio…");
    layout->addWidget(streamStatus);
    auto grid=new QGridLayout;
    layout->addLayout(grid);
    QList<QProgressBar*> bars;
    QList<QLabel*> values;
    std::vector<Reading> readings(ports.size());
    for(int i=0;i<ports.size();++i) {
        auto name=new QLabel(channel->itemText(i));
        name->setTextFormat(Qt::PlainText);
        report(QString("Channel %1  %2").arg(i+1).arg(channel->itemText(i)));
        name->setToolTip(ports[i]);
        grid->addWidget(name,i,0);
        auto meter=new QProgressBar;
        meter->setRange(0,72); meter->setTextVisible(false);
        meter->setStyleSheet("QProgressBar {background:#393e40; border:0; height:14px;}"
                             "QProgressBar::chunk {background:#7ee6bc;}");
        bars<<meter;
        grid->addWidget(meter,i,1);
        auto value=new QLabel("silent"); value->setMinimumWidth(110);
        values<<value;
        grid->addWidget(value,i,2);
    }
    grid->setColumnStretch(1,1);
    auto fix=new QPushButton("Set up Guitar 1…");
    fix->setObjectName("fixScarlett");
    fix->hide();
    layout->addWidget(fix);
    connect(fix,&QPushButton::clicked,&dialog,&QDialog::accept);
    auto done=new QPushButton("Cancel");
    layout->addWidget(done);
    connect(done,&QPushButton::clicked,&dialog,&QDialog::reject);
    QTimer timer;
    int tick=0;
    unsigned beforePlay=0;
    connect(&timer,&QTimer::timeout,&dialog,[&]{
        const bool play=tick>=20;
        ++tick;
        QStringList levels;
        for(int i=0;i<ports.size();++i) {
            float peak=probe->takePeak(i);
            readings[i].add(peak,play);
            bars[i]->setValue(std::clamp(int(72+20*std::log10(std::max(peak,1e-6f))),0,72));
            values[i]->setText(decibels(peak));
            levels<<decibels(peak);
        }
        if(tick%5==0) {
            const auto blocks=probe->callbacks();
            streamStatus->setText(blocks ? QString("%1 audio blocks received").arg(blocks)
                                         : "Waiting for audio buffers…");
            report(QString("%1 s  %2  %3  (%4 blocks)").arg(tick/10.0,0,'f',1)
                   .arg(play?"play":"quiet",levels.join(" | ")).arg(blocks));
        }
        if(tick==20) beforePlay=probe->callbacks();
        if(tick>=20) instruction->setText(QString("Play repeated notes now  •  %1 s").arg((89-tick)/10));
        if(tick<80 && !probe->disconnected()) return;
        timer.stop();
        int best=strongestInput(readings);
        QString result;
        if(probe->disconnected()) result="Input stream stopped. Refresh and retry.";
        else if(probe->callbacks()==beforePlay) result="No audio buffers arrived while playing. Check the device and driver.";
#ifdef _WIN32
        else if(best>=0 && AsioBackend::inputName(ports[best]).contains("loopback",Qt::CaseInsensitive))
            result="Loopback was strongest. Select the guitar jack manually to avoid feedback.";
#endif
        else if(std::all_of(readings.begin(),readings.end(),[](const Reading &r){
            return r.playing==0 && r.quiet==0;
        })) {
            result="Audio buffers arrived, but every channel was silent. Check input mute and routing.";
            if(guitarChannel()>=0 && directAction && !directInput) {
                result="All inputs were silent. Plugged into the Scarlett’s front input 1?\n"
                       "Set up Guitar 1 to route that jack directly to Resonance.";
                fix->show();
            } else if(guitarChannel()>=0 && directInput) {
                result+=directReady?"\nGuitar 1 is routed. Check front input 1, gain and the desktop input mute."
                    :"\n"+directNotice;
            }
        }
        else if(best<0) result="No clear input. Check gain and try again.";
        else {
            channel->setCurrentIndex(best);
            result=QString("%1 selected. Close to resume audio.").arg(channel->itemText(best));
        }
        report(QString("Audio blocks: %1").arg(probe->callbacks()));
        probe.reset();
        for(int i=0;i<ports.size();++i) {
            auto &r=readings[i];
            report(QString("Input %1 quiet %2, playing %3, active intervals %4")
                   .arg(i+1).arg(decibels(r.quiet),decibels(r.playing)).arg(r.hits));
            bars[i]->setValue(std::clamp(int(72+20*std::log10(std::max(r.playing,1e-6f))),0,72));
            values[i]->setText(decibels(r.playing));
        }
        instruction->setText(result);
        report(result);
        done->setText("Close");
    });
    timer.start(100);
    int answer=dialog.exec();
    timer.stop();
    if(probe) report("Check cancelled.");
    if(answer==QDialog::Accepted && directAction && !directInput) directAction->trigger();
}
