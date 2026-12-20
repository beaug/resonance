#include "storage.h"
#include "library.h"
#include <QtWidgets>
#include <QtNetwork>

namespace {
bool validName(const QString &name) {
    return name.size()>4 && name.endsWith(".nam",Qt::CaseInsensitive)
        && !name.startsWith('.') && !name.contains('/') && !name.contains('\\')
        && !name.contains(QChar::Null) && name.toUtf8().size()<=240;
}
}

Library::Library(QWidget *parent,bool amplifier):QDialog(parent),ampLibrary(amplifier) {
    setWindowTitle(amplifier?"Resonance • Amp library":"Resonance • Pedal library");
    resize(740,540);
    setStyleSheet(R"(
        QDialog {background:#202426;}
        QLineEdit,QListWidget {background:#151819; border:1px solid #41484a; border-radius:6px; padding:8px;}
        QListWidget::item {padding:9px;}
        QListWidget::item:selected {background:#295747; color:#eafff7;}
        QLabel {color:#b9c6c3;}
        QPushButton#load {background:#7ee6bc; color:#10291f; font-weight:bold;}
    )");
    auto layout=new QVBoxLayout(this);
    layout->setContentsMargins(22,20,22,20);
    layout->setSpacing(12);
    auto header=new QHBoxLayout;
    auto title=new QLabel(amplifier?"NAM amp library":"NAM pedal library");
    title->setStyleSheet("font-size:21px; font-weight:bold; color:#f5f3eb");
    header->addWidget(title);
    header->addStretch();
    browse=new QPushButton("Full catalog");
    import=new QPushButton("Import .nam…");
    import->setObjectName("importNam");
    header->addWidget(browse); header->addWidget(import);
    layout->addLayout(header);
    auto link=new QLabel("Public captures from <a style='color:#7ee6bc' href='https://github.com/pelennor2170/NAM_models'>pelennor2170 / NAM_models</a> on GitHub   •   Saved models work offline");
    link->setOpenExternalLinks(true);
    layout->addWidget(link);
    search=new QLineEdit;
    search->setPlaceholderText("Search saved and public captures…");
    search->setClearButtonEnabled(true);
    layout->addWidget(search);
    list=new QListWidget;
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(list);
    status=new QLabel(amplifier?"Choose an amp capture. Turn on Cab for direct amps. Other saved models may include pedals."
                               :"Choose a pedal for this slot. Classic WaveNet and LSTM models supported.");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);
    auto bottom=new QHBoxLayout;
    auto cancel=new QPushButton("Cancel");
    use=new QPushButton(amplifier?"Load amp":"Load pedal");
    use->setObjectName("load");
    use->setDefault(true);
    bottom->addStretch(); bottom->addWidget(cancel); bottom->addWidget(use);
    layout->addLayout(bottom);
    network=new QNetworkAccessManager(this);
    if(amplifier) online={
        "Phillipe P Bug333-Clean-Cab-ESR0,007.nam",
        "Phillipe P Bug333-Crunch-DT-Cab-ESR0,014.nam",
        "Helga B 5150 BlockLetter - NoBoost.nam",
        "Helga B 5150 BlockLetter - Boosted.nam",
        "Helga B 6505+ Red ch - NoBoost.nam",
        "Helga B 6505+ Green ch - NoBoost.nam",
        "Mikhail K Sovtek MIG50.nam",
        "George B Ceriatone King Kong Channel 1 60s mode.nam"
    };
    else online={
        "Peter N HM-2_SWEDE_Feather_ESR-0.0097.nam",
        "Peter N DirtyTree DT-33_V7_Feather_ESR-0.0001.nam",
        "Phillipe P BOSS-SD1-Feather-ESR0,001.nam",
        "Peter N HM-2_V5_L10_H8_D2_Feather-ESR-0.0025.nam",
        "Peter N DirtyTree DT-TC_V7_L3_H7_Feather-ESR-0.0001.nam",
        "Keith B DS1_g6_t5.nam","Keith B DS1_maxg_t5.nam",
        "Keith B Klone_plus_BB_highGain.nam","Keith B Klone_plus_BB_lowgain.nam",
        "Keith B PlumesClone_maxG_t5_switch1.nam","Keith B klone_g6_t6_o5.nam",
        "Jason Z Boss HM2BTFO heavy distortion meant to be standalone less bass more honk.nam",
        "Jason Z Line 6 UBERMETAL INSANE droom metal at its best.nam",
        "Jason Z Soldano - Super Lead Overdrive pedal nice crunchy rhythm tone.nam"
    };
    connect(cancel,&QPushButton::clicked,this,&QDialog::reject);
    connect(browse,&QPushButton::clicked,this,[this]{fetch({});});
    connect(import,&QPushButton::clicked,this,[this]{
        auto path=QFileDialog::getOpenFileName(this,"Import a NAM capture",{},"Neural Amp Modeler (*.nam *.NAM)");
        if(!path.isEmpty()) read(path,true);
    });
    connect(search,&QLineEdit::textChanged,this,&Library::refresh);
    connect(use,&QPushButton::clicked,this,&Library::choose);
    connect(list,&QListWidget::itemDoubleClicked,this,[this]{choose();});
    connect(list,&QListWidget::currentRowChanged,this,[this,amplifier](int row){
        use->setEnabled(row>=0);
        if(row>=0) use->setText(list->item(row)->data(Qt::UserRole+1).toBool()?(amplifier?"Load amp":"Load pedal"):"Download && load");
    });
    refresh();
}

void Library::refresh() {
    list->clear();
    const auto saved=QDir(Storage::captures()).entryList({"*.nam","*.NAM"},QDir::Files|QDir::NoSymLinks,QDir::Name);
    auto add=[&](const QString &name,bool local,bool other=false) {
        if(!name.contains(search->text().trimmed(),Qt::CaseInsensitive)) return;
        auto item=new QListWidgetItem((other?"Other saved    ":local?"Saved     ":"Online    ")+name.chopped(4),list);
        item->setToolTip(name);
        item->setData(Qt::UserRole,name);
        item->setData(Qt::UserRole+1,local);
        if(local) item->setForeground(QColor("#7ee6bc"));
    };
    QStringList other;
    const auto amps=QSettings("Resonance","Pedalboard").value("ampFiles").toStringList();
    for(auto &name:saved) {
        if(ampLibrary && !online.contains(name) && !amps.contains(name)) other<<name;
        else add(name,true);
    }
    for(auto &name:std::as_const(online)) if(!saved.contains(name)) add(name,false);
    for(auto &name:std::as_const(other)) add(name,true,true);
    if(list->count()) list->setCurrentRow(0);
    else use->setEnabled(false);
}

void Library::choose() {
    auto item=list->currentItem();
    if(!item) return;
    auto name=item->data(Qt::UserRole).toString();
    if(item->data(Qt::UserRole+1).toBool()) read(Storage::captures()+"/"+name,false);
    else fetch(name);
}

void Library::read(const QString &path,bool save) {
    QFile f(path);
    if(!f.open(QIODevice::ReadOnly)) { status->setText(f.errorString()); return; }
    validate(f.read(Nam::maxBytes+1),QFileInfo(f).fileName(),save);
}

void Library::validate(QByteArray data,QString name,bool save) {
    if(!validName(name)) { status->setText("Choose a valid .nam filename."); return; }
    QString error;
    auto parsed=Nam::load(data,error);
    if(!parsed) { status->setText(error); return; }
    if(save) {
        QDir().mkpath(Storage::captures());
        auto path=Storage::captures()+"/"+name;
        QFile existing(path);
        if(existing.exists()) {
            if(!existing.open(QIODevice::ReadOnly) || existing.read(Nam::maxBytes+1)!=data) {
                status->setText("That name is already saved. Rename your file before importing.");
                return;
            }
        } else {
            QSaveFile file(path);
            if(!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size() || !file.commit()) {
                status->setText("Could not write to your NAM library.");
                return;
            }
        }
    }
    if(ampLibrary) {
        QSettings settings("Resonance","Pedalboard");
        auto amps=settings.value("ampFiles").toStringList();
        if(!amps.contains(name)) settings.setValue("ampFiles",amps<<name);
    }
    filename=name;
    selected=name.chopped(4);
    model=std::move(parsed);
    accept();
}

void Library::busy(bool loading) {
    for(QWidget *w:QList<QWidget*>{list,search,import,browse,use}) w->setEnabled(!loading);
    if(!loading) use->setEnabled(list->currentRow()>=0);
}

void Library::fetch(QString name) {
    // Only request a fixed repository. Never follow URLs supplied by model data.
    if(!name.isEmpty() && !validName(name)) return;
    QUrl url("https://api.github.com/repos/pelennor2170/NAM_models/contents/");
    if(!name.isEmpty()) {
        url=QUrl("https://raw.githubusercontent.com");
        url.setPath("/pelennor2170/NAM_models/main/"+name);
    }
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent","Resonance-Pedalboard");
    request.setTransferTimeout(20000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::SameOriginRedirectPolicy);
    busy(true);
    status->setText(name.isEmpty()?"Fetching the public catalog…":"Downloading "+name+"…");
    auto reply=network->get(request);
    reply->setReadBufferSize(Nam::maxBytes+1);
    connect(reply,&QNetworkReply::readyRead,this,[reply]{
        if(reply->bytesAvailable()>Nam::maxBytes) reply->abort();
    });
    connect(reply,&QNetworkReply::finished,this,[this,reply,name]{
        reply->deleteLater();
        busy(false);
        if(reply->error()!=QNetworkReply::NoError) {
            status->setText("Download failed. "+reply->errorString()+" Try a saved capture or Import.");
            return;
        }
        auto data=reply->readAll();
        if(!name.isEmpty()) { validate(data,name,true); return; }
        const auto entries=QJsonDocument::fromJson(data).array();
        QStringList names;
        for(const QJsonValue e:entries) {
            auto filename=e["name"].toString();
            if(e["type"]=="file" && validName(filename)) names<<filename;
        }
        if(names.empty()) { status->setText("No captures returned. Try again later."); return; }
        online=names;
        refresh();
        status->setText(QString("%1 public captures, including amps and pedals. Some older formats may be unsupported.").arg(names.size()));
    });
}
