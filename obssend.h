#pragma once
#include <QProcess>
#include <QTimer>
#include <QWidget>

class Engine;
class QLabel;
class QProgressBar;
class QPushButton;
class QSlider;

class ObsSend : public QWidget {
public:
    explicit ObsSend(Engine &engine);
    ~ObsSend() override;
    void route();
private:
    Engine &engine;
    QProcess bridge;
    QTimer reconnect;
    QString feed;
    QPushButton *toggle;
    QLabel *status;
    QSlider *level;
    QProgressBar *meter;
    int attempts=0;
    void setSending(bool on);
    void stopBridge();
    void fail(const QString &message);
};
