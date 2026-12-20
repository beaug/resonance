#pragma once
#include <QHash>
#include <QStringList>

struct AudioDevice {
    QString label;
    QStringList ports;
};

// PipeWire descriptions indexed by JACK client name or complete port alias.
struct DeviceNames {
    QHash<QString,QString> inputs, outputs;
    static DeviceNames parse(const QByteArray &json);
    static DeviceNames read();
};

QList<AudioDevice> audioDevices(const QStringList &ports, const QStringList &physical,
                                const QHash<QString,QString> &names, bool includeApps);
