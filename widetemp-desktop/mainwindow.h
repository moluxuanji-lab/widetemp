#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include "maincontroller.h"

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

private:
    Ui::MainWindow *ui;
    MainController *m_controller;
};

#endif // MAINWINDOW_H
