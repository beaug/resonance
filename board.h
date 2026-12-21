#pragma once
#include "engine.h"
#include "obssend.h"
#include <QWidget>
#include <QJsonObject>
class QMenu;
class QAction;
class QLabel;
class QPushButton;
class QComboBox;
class QCheckBox;
class Canvas;
class TunerView;
class QStackedLayout;

class Board : public QWidget {
public:
    explicit Board(QString directHelper={});
    ~Board() override;
    void closeEvent(QCloseEvent *event) override;
private:
    Engine engine;
    QProcess scarlett;
    bool directInput=qEnvironmentVariableIsSet("RESONANCE_SCARLETT_DIRECT");
    bool directReady=directInput;
    QString directNotice;
    QAction *directAction=nullptr;
    QPushButton *guitarSetup;
    int guitarChannel() const;
    void setupDirectInput(QMenu *menu,QString script);
    void stopDirectInput();
    ObsSend obs{engine};
    QComboBox *source,*channel,*output,*midi,*target,*boards;
#ifdef _WIN32
    QComboBox *audioBackend=nullptr;
    QPushButton *asioPanel=nullptr;
    void updateAsioNames();
#endif
    QCheckBox *apps;
    QLabel *status,*indicator,*mapping;
    QPushButton *mute,*learn,*file,*scan,*findInput,*library,*ember;
    QPushButton *ampButton,*create,*save,*saveAs,*add,*clear,*more;
    QJsonObject saved;
    QString currentName;
    bool draft=false;
    bool install(Chain next,int focus);
    void pickCapture(bool append);
    void chooseAmp(AmpVoice voice);
    void listBoards();
    bool saveBoard(bool copy);
    bool canLeave();
    void openBoard(const QString &name);
    Canvas *canvas;
    QPushButton *tune;
    TunerView *tunerView;
    QStackedLayout *views;
    bool tuneOnly=false, wantTuner=false, checking=false, ready=false;
    struct Route {
        QString input,left,right,midi,file;
        bool operator==(const Route &) const = default;
    } activeRoute;
    QStringList inputs,outputs,midiPorts;
    QString routeError;
    void scanDevices(bool force);
    void applyRoute();
    void rememberDevice(QComboBox *box);
    void rememberChannel();
    void toggleTuner();
    QString clip, error;
    Footswitch *midiTarget();
    void refresh();
    void checkInputs();
    void updateChannels();
    void updateState();
};
