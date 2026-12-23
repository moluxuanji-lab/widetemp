#ifndef QT_LOCALIZATION_H
#define QT_LOCALIZATION_H

#include <QApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QStringList>
#include <QTranslator>

namespace WidetempLocalization {

inline QStringList qtTranslationSearchPaths(const QString &applicationDirectory)
{
    return {QDir(applicationDirectory).filePath(QStringLiteral("translations")),
            QLibraryInfo::path(QLibraryInfo::TranslationsPath)};
}

inline bool installQtChineseTranslations(QApplication &app, QTranslator &translator,
                                         const QStringList &searchPaths)
{
    for (const QString &path : searchPaths) {
        if (translator.load(QStringLiteral("qtbase_zh_CN"), path)
            || translator.load(QStringLiteral("qt_zh_CN"), path)) {
            app.installTranslator(&translator);
            return true;
        }
    }
    return false;
}

} // namespace WidetempLocalization

#endif
