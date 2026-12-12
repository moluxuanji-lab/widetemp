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

#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6,0,0)
protected:
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;
signals:
    void systemContrastChanged();
private:
    bool m_lastSystemContrast = false;
    bool m_contrastCheckQueued = false;
#endif

private slots:
    void on_btnStart_clicked();
    void on_btnStop_clicked();
    void updateStatus(const QString &msg, bool started);

private:
    Ui::MainWindow *ui;
    MainController *m_controller;
    QString m_displayedDevice;
    void updateDeviceStatus(const DeviceStatus &st);
    void initStatusLabels();
    int m_heartbeatCounter = 0;
    int m_totalHeartbeat = 0;
    QTimer m_heartbeatTimer;
    void resetDeviceStatusUi();

};

#endif // MAINWINDOW_H
