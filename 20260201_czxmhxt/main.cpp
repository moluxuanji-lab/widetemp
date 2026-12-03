#include "mainwindow.h"
#include "configmanager.h"
#include <QApplication>
#include <QDebug>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    ConfigManager::instance()->loadConfig();  //初始化配置加载
    MainWindow w;
    w.show();
    return a.exec();
}
