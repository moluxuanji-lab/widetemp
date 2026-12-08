#include "mainwindow.h"
#include "configmanager.h"
#include <QApplication>
#include <QDebug>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    // Keep the existing history database and per-user data location.
    QCoreApplication::setApplicationName(QStringLiteral("20260201_czxmhxt"));
    QApplication::setApplicationDisplayName(QStringLiteral("\u5bbd\u6e29\u706d\u706b\u4e0a\u4f4d\u673a"));
    QCoreApplication::setApplicationVersion(QStringLiteral(WIDETEMP_DESKTOP_VERSION));
    ConfigManager::instance()->loadConfig();  //初始化配置加载
    MainWindow w;
    w.show();
    return a.exec();
}
