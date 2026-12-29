#include "mainwindow.h"
#include "configmanager.h"
#include "qtlocalization.h"
#include <QApplication>
#include <QCursor>
#ifdef Q_OS_WIN
#include <qt_windows.h>

// Qt appends the display name to native Windows captions.
class DialogCaptions final : public QObject {
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::Show || event->type() == QEvent::WindowTitleChange) {
            auto *w = qobject_cast<QWidget *>(object);
            if (w && w->isWindow() && w->windowType() == Qt::Dialog && w->internalWinId())
                SetWindowTextW(reinterpret_cast<HWND>(w->internalWinId()),
                               reinterpret_cast<LPCWSTR>(w->windowTitle().utf16()));
        }
        return false;
    }
};
#endif
#include <QScreen>
#include <QTranslator>
#include "fluentui.h"

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    a.setWindowIcon(QIcon(QStringLiteral(":/widetemp.ico")));
#ifdef Q_OS_WIN
    DialogCaptions captions;
    a.installEventFilter(&captions);
#endif
    QTranslator qtTranslator;
    WidetempLocalization::installQtChineseTranslations(
        a, qtTranslator,
        WidetempLocalization::qtTranslationSearchPaths(QCoreApplication::applicationDirPath()));
    // Keep per-user settings stable.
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
