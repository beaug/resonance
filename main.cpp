#include "board.h"
#include <QApplication>
#include "storage.h"
#include <QDir>
#include <QIcon>
#include <QSettings>

int main(int argc,char **argv) {
    QApplication app(argc,argv);
    app.setApplicationDisplayName("Resonance");
    app.setDesktopFileName("resonance-pedalboard");
    app.setWindowIcon(QIcon(":/resonance-pedalboard.svg"));
    // Check the packaged Qt platform and SVG plugins without opening audio devices.
    if(app.arguments().contains("--check-install"))
        return app.windowIcon().pixmap(32,32).isNull() ? 1 : 0;
    // A source build can migrate its old project-local library on first run.
    // Installed builds can use the folder picker without knowing the source path.
    QDir project(app.applicationDirPath()+"/..");
    QSettings settings("Resonance","Pedalboard");
    if(project.exists("CMakeLists.txt") && project.exists("pedals") &&
       !settings.value("projectLibraryImported",false).toBool()) {
        auto result=Storage::importFolder(project.filePath("pedals"));
        if(!result.skipped) settings.setValue("projectLibraryImported",true);
    }
    Board board;
    board.show();
    return app.exec();
}
