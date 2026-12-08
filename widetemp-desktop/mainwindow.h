#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include "maincontroller.h"
#include "devicemodel.h"

class MainController;

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; }
QT_END_NAMESPACE

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

private slots:
    void on_btnStart_clicked();
    void on_btnStop_clicked();
    void updateStatus(const QString &msg);

private:
    Ui::MainWindow *ui;
    MainController *m_controller;
    void updateDeviceStatus(const DeviceStatus &st);
    void initStatusLabels();
    int m_heartbeatCounter = 0;
    int m_totalHeartbeat = 0;
    QTimer m_heartbeatTimer;
    void resetDeviceStatusUi();

};

#endif // MAINWINDOW_H
