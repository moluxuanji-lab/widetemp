#include "mainwindow.h"
#include "configmanager.h"
#include <QApplication>
#include <QCursor>
#include <QLibraryInfo>
#include <QScreen>
#include <QTranslator>
#include "fluentui.h"

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    QTranslator qtTranslator;
    QStringList translationDirs;
    translationDirs << QCoreApplication::applicationDirPath() + QStringLiteral("/translations");
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    translationDirs << QLibraryInfo::path(QLibraryInfo::TranslationsPath);
#else
    translationDirs << QLibraryInfo::location(QLibraryInfo::TranslationsPath);
#endif
    for (const QString &translationsPath : translationDirs) {
        if (qtTranslator.load(QStringLiteral("qtbase_zh_CN"), translationsPath)
            || qtTranslator.load(QStringLiteral("qt_zh_CN"), translationsPath)) {
            a.installTranslator(&qtTranslator);
            break;
        }
    }
    // Keep per-user settings stable. Local history now lives beside the executable.
    QCoreApplication::setApplicationName(QStringLiteral("20260201_czxmhxt"));
    QApplication::setApplicationDisplayName(QStringLiteral("\u5bbd\u6e29\u706d\u706b\u4e0a\u4f4d\u673a"));
    QCoreApplication::setApplicationVersion(QStringLiteral(WIDETEMP_DESKTOP_VERSION));
    ConfigManager::instance()->loadSettings();
    a.setStyle(new FluentUI::WidgetStyle);
    // Use the desktop font, including its user-configured text size.
    const auto themeChoice=FluentUI::choice();
    FluentUI::requestNativeScheme(themeChoice);
    FluentUI::applyTheme(FluentUI::useDark(themeChoice));
    MainWindow w;
    QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QRect available = screen ? screen->availableGeometry() : QRect(0,0,960,640);
    const int margin=24;
    w.resize(qMin(1200,qMax(1,available.width()-2*margin)),
             qMin(780,qMax(1,available.height()-2*margin)));
    w.move(available.center()-QPoint(w.width()/2,w.height()/2));
    w.show();
    FluentUI::applyNativeTitleBar(w, FluentUI::useDark(FluentUI::choice()));
    return a.exec();
}
