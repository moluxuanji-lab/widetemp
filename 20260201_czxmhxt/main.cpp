#include "mainwindow.h"
#include "configmanager.h"
#include <QApplication>
#include <QDebug>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    QCoreApplication::setApplicationVersion(QStringLiteral(WIDETEMP_DESKTOP_VERSION));
    ConfigManager::instance()->loadConfig();  //初始化配置加载
    MainWindow w;
    w.show();
    return a.exec();
}
