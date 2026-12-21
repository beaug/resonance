#include "devices.h"
#ifdef _WIN32
#include "audio_win.h"
#endif
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <algorithm>
#include <climits>

DeviceNames DeviceNames::read() {
#ifdef _WIN32
    return WinAudioBackend::deviceNames();
#else
    QProcess dump;
    dump.start("pw-dump", {"--no-colors"});
    if (!dump.waitForFinished(1200) || dump.exitCode()!=0) return {};
    return parse(dump.readAllStandardOutput());
#endif
}

DeviceNames DeviceNames::parse(const QByteArray &json) {
    DeviceNames result;
    const auto objects=QJsonDocument::fromJson(json).array();
    QHash<int,QHash<QString,QString>*> tables;
    QHash<int,QString> descriptions;
    for (const QJsonValue obj:objects) {
        if (obj["type"]!="PipeWire:Interface:Node") continue;
        auto props=obj["info"]["props"];
        auto type=props["media.class"].toString();
        if (type!="Audio/Source" && type!="Audio/Sink") continue;
        auto &table=type=="Audio/Source" ? result.inputs : result.outputs;
        auto label=props["node.description"].toString();
        if (label.isEmpty()) label=props["node.nick"].toString();
        if (label.isEmpty()) continue;
        int id=obj["id"].toInt();
        tables[id]=&table;
        descriptions[id]=label;
        for (auto key:{"node.name","node.nick","node.description"}) {
            auto name=props[key].toString();
            if (!name.isEmpty()) table[name]=label;
        }
    }
    for (const QJsonValue obj:objects) {
        if (obj["type"]!="PipeWire:Interface:Port") continue;
        auto props=obj["info"]["props"];
        int id=props["node.id"].toInt(-1);
        auto alias=props["port.alias"].toString();
        if (tables.contains(id) && !alias.isEmpty()) (*tables[id])[alias]=descriptions[id];
    }
    return result;
}

static int channelOrder(const QString &port) {
    auto suffix=port.section(':',-1).section('_',-1).toUpper();
    if (suffix=="FL" || suffix=="L" || suffix=="LEFT") return -2;
    if (suffix=="FR" || suffix=="R" || suffix=="RIGHT") return -1;
    static const QRegularExpression number("(\\d+)$");
    auto match=number.match(suffix);
    return match.hasMatch() ? match.captured(1).toInt() : INT_MAX;
}

QList<AudioDevice> audioDevices(const QStringList &ports, const QStringList &physical,
                                const QHash<QString,QString> &names, bool includeApps) {
    QList<AudioDevice> devices;
    QHash<QString,int> clients;
    for (const auto &port:ports) {
        auto client=port.section(':',0,0);
        auto channel=port.section(':',1);
        if (channel.startsWith("monitor",Qt::CaseInsensitive)) continue;
        auto description=names.value(port,names.value(client));
        // Never offer our recording path as an input or playback destination.
        auto node=client.section('/',-1);
        if(node.startsWith("ResonanceFeed_") || node=="resonance_guitar" ||
           node=="Resonance Guitar" || description=="Resonance Guitar") continue;
        if (description.isEmpty() && !physical.contains(port) && !includeApps) continue;
        if (!clients.contains(client)) {
            clients[client]=devices.size();
            devices.append(AudioDevice{description.isEmpty()?client:description,{}});
        }
        devices[clients[client]].ports.append(port);
    }
    QHash<QString,int> counts;
    for (auto &device:devices) {
        int n=++counts[device.label];
        if (n>1) device.label+=QString(" (%1)").arg(n);
        // Prefer front L/R; AUX and numbered ports are sorted numerically.
        std::stable_sort(device.ports.begin(),device.ports.end(),[](const auto &a,const auto &b){
            return channelOrder(a)<channelOrder(b);
        });
    }
    return devices;
}
