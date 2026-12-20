#include "storage.h"
#include "nam.h"
#include <QDir>
#include <QFile>
#include <QStandardPaths>

namespace Storage {
QString captures() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)+"/Resonance/pedals";
}
QString diagnostics() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)+"/Resonance";
}

ImportResult importFolder(const QString &source) {
    ImportResult result;
    QDir dest(captures());
    dest.mkpath(".");
    const auto entries=QDir(source).entryInfoList({"*.nam","*.NAM"},QDir::Files|QDir::NoSymLinks);
    for(const auto &entry:entries) {
        QFile file(entry.filePath());
        const auto target=dest.filePath(entry.fileName());
        if(QFileInfo::exists(target)) {
            ++result.existing;
            continue;
        }
        QString error;
        if(!file.open(QIODevice::ReadOnly) || !Nam::load(file.read(Nam::maxBytes+1),error) ||
           !QFile::copy(entry.filePath(),target)) ++result.skipped;
        else ++result.copied;
    }
    return result;
}
}
