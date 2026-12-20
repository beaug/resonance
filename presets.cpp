#include "storage.h"
#include "presets.h"
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

namespace {
QDir directory() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)+"/Resonance/boards");
}
QString path(QString name) {
    return directory().filePath(QString::fromLatin1(QUrl::toPercentEncoding(name))+".json");
}
const QStringList types={"ember","delay","flanger","phaser","nam","amp"};
const QStringList voices={"clean","crunch","highGain","nam"};
}

QStringList Presets::names() {
    QStringList result;
    const auto entries=directory().entryList({"*.json"},QDir::Files|QDir::NoSymLinks|QDir::Hidden);
    for(auto &file:entries) result<<QUrl::fromPercentEncoding(file.chopped(5).toLatin1());
    result.sort(Qt::CaseInsensitive);
    return result;
}

QJsonObject Presets::snapshot(const Engine &engine) {
    QJsonArray pedals;
    for(auto &unit:engine.chain()) {
        QJsonArray values;
        for(auto control:unit->controls()) values.append(control->load());
        auto &sw=unit->bypass();
        int key=sw.mapping;
        QJsonObject item{{"type",types[int(unit->kind)]},{"enabled",sw.engaged.load()},
                         {"midi",key<0?Footswitch::Unbound:key},{"controls",values}};
        if(unit->kind==Kind::Amp) {
            item["voice"]=voices[int(unit->amp.voice)];
            item["cabinet"]=unit->amp.cabinet.load();
            if(unit->amp.voice==AmpVoice::Nam) item["capture"]=unit->filename;
        }
        if(unit->kind==Kind::Capture) {
            item["capture"]=unit->filename;
            const auto &knobs=unit->emberDefaults;
            item["ember"]=QJsonArray{knobs[0],knobs[1],knobs[2]};
        }
        pedals.append(item);
    }
    return {{"version",1},{"inputDb",engine.inputGain.db.load()},
            {"outputDb",engine.outputGain.db.load()},{"pedals",pedals}};
}

QString Presets::save(QString name,const QJsonObject &data) {
    if(name.trimmed().isEmpty() || QUrl::toPercentEncoding(name).size()>230)
        return "Choose a shorter, non-empty board name.";
    if(!directory().mkpath(".")) return "Cannot create the saved boards folder.";
    QSaveFile f(path(name));
    auto bytes=QJsonDocument(data).toJson();
    if(!f.open(QIODevice::WriteOnly) || f.write(bytes)!=bytes.size() || !f.commit())
        return f.errorString();
    return {};
}

QString Presets::remove(QString name) {
    QFile f(path(name));
    return f.remove()?QString():f.errorString();
}

QString Presets::load(QString name,Chain &chain,int &input,int &output) {
    QFile file(path(name));
    if(!file.open(QIODevice::ReadOnly)) return file.errorString();
    auto data=QJsonDocument::fromJson(file.read(1024*1024)).object();
    const QString invalid="Invalid board file. The current board is unchanged.";
    int in=data["inputDb"].toInt(100),out=data["outputDb"].toInt(100);
    if(data["version"].toInt()!=1 || !data["pedals"].isArray() ||
       in<Gain::mute || in>24 || out<Gain::mute || out>12) return invalid;
    Chain next;
    bool hasAmp=false;
    const auto pedals=data["pedals"].toArray();
    if(pedals.size()>64) return invalid;
    for(const QJsonValue item:pedals) {
        int type=types.indexOf(item["type"].toString());
        auto values=item["controls"].toArray();
        int key=item["midi"].toInt(-99);
        if(type<0 || !item["enabled"].isBool() ||
           (key!=Footswitch::Unbound && (key<0 || key>65535))) return invalid;
        auto unit=std::make_shared<Unit>(Kind(type));
        auto controls=unit->controls();
        if(values.size()!=int(controls.size())) return invalid;
        for(int j=0;j<values.size();++j) {
            int v=values.at(j).toInt(-1);
            if(v<0 || v>100) return invalid;
            *controls[j]=v;
        }
        unit->bypass().engaged=item["enabled"].toBool();
        unit->bypass().mapping=key;
        if(unit->kind==Kind::Amp) {
            int voice=voices.indexOf(item["voice"].toString());
            if(hasAmp || voice<0 || !item["cabinet"].isBool()) return invalid;
            hasAmp=true;
            unit->amp.voice=AmpVoice(voice);
            unit->amp.cabinet=item["cabinet"].toBool();
        }
        if(unit->kind==Kind::Capture || unit->amp.voice==AmpVoice::Nam) {
            auto filename=item["capture"].toString();
            if(!filename.endsWith(".nam",Qt::CaseInsensitive) || filename.contains('/') ||
               filename.contains(QChar::Null)) return invalid;
            QFile capture(Storage::captures()+"/"+filename);
            if(QFileInfo(capture).isSymLink() || !capture.open(QIODevice::ReadOnly))
                return "Missing "+filename+". Choose ••• → Import NAM folder…";
            QString error;
            auto &model=unit->kind==Kind::Amp?unit->amp.capture:unit->drive.model;
            model=Nam::load(capture.read(Nam::maxBytes+1),error);
            if(!model) return filename+" — "+error;
            unit->filename=filename;
            if(item["ember"].isArray()) {
                auto ember=item["ember"].toArray();
                if(ember.size()!=3) return invalid;
                for(int i=0;i<3;++i) {
                    int v=ember.at(i).toInt(-1);
                    if(v<0 || v>100) return invalid;
                    unit->emberDefaults[i]=v;
                }
            }
        }
        next.push_back(std::move(unit));
    }
    if(requiredRate(next)<0) return "Saved NAM captures have different sample rates.";
    chain=std::move(next);
    input=in;
    output=out;
    return {};
}
