#pragma once
#include "nam.h"
#include <QDialog>
class QListWidget;
class QLineEdit;
class QLabel;
class QPushButton;
class QNetworkAccessManager;

class Library : public QDialog {
public:
    explicit Library(QWidget *parent,bool amplifier=false);
    QString selected, filename;
    std::unique_ptr<Nam> model;
private:
    QListWidget *list;
    QLineEdit *search;
    QLabel *status;
    QPushButton *use,*import,*browse;
    QNetworkAccessManager *network;
    QStringList online;
    bool ampLibrary;
    void refresh();
    void choose();
    void read(const QString &path,bool save);
    void validate(QByteArray data,QString name,bool save);
    void fetch(QString name);
    void busy(bool loading);
};
