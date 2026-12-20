#pragma once
#include <QString>

namespace Storage {
QString captures();
QString diagnostics();
// Copy regular .nam files without replacing any existing capture.
struct ImportResult { int copied=0, existing=0, skipped=0; };
ImportResult importFolder(const QString &source);
}
