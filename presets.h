#pragma once
#include "engine.h"
#include <QJsonObject>

namespace Presets {
QStringList names();
QJsonObject snapshot(const Engine &engine);
QString save(QString name,const QJsonObject &data);
QString load(QString name,Chain &chain,int &input,int &output);
QString remove(QString name);
}
