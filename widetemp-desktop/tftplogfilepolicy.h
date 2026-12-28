#ifndef TFTPLOGFILEPOLICY_H
#define TFTPLOGFILEPOLICY_H

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace TftpLogFilePolicy {

inline bool isSafeName(const QString &name)
{
    static const QRegularExpression allowed(
        QStringLiteral("^[A-Za-z0-9_-]+\\.(?:log|txt)$"),
        QRegularExpression::CaseInsensitiveOption);
    if (name != name.trimmed() || !allowed.match(name).hasMatch())
        return false;
    const QString base = name.section(QLatin1Char('.'), 0, 0).toUpper();
    static const QStringList reserved{
        QStringLiteral("CON"), QStringLiteral("PRN"), QStringLiteral("AUX"),
        QStringLiteral("NUL"), QStringLiteral("CLOCK$")};
    if (reserved.contains(base))
        return false;
    static const QRegularExpression serial(QStringLiteral("^(?:COM|LPT)[1-9]$"));
    return !serial.match(base).hasMatch();
}

inline QString directChildPath(const QString &directory, const QString &name)
{
    if (!isSafeName(name) || !QDir(directory).exists())
        return {};
    const QFileInfo directoryInfo(directory);
    const QString absoluteDirectory = QDir::cleanPath(directoryInfo.absoluteFilePath());
    const QString target = QDir::cleanPath(QDir(absoluteDirectory).absoluteFilePath(name));
    const QFileInfo targetInfo(target);
    if (QDir::cleanPath(targetInfo.absolutePath()) != absoluteDirectory)
        return {};
    if (targetInfo.isSymLink() || targetInfo.isJunction())
        return {};
    if (targetInfo.exists()) {
        if (!targetInfo.isFile())
            return {};
        const QString canonicalDirectory = directoryInfo.canonicalFilePath();
        const QString canonicalTarget = targetInfo.canonicalFilePath();
        if (canonicalDirectory.isEmpty() || canonicalTarget.isEmpty() ||
            QDir::cleanPath(QFileInfo(canonicalTarget).absolutePath()) !=
                QDir::cleanPath(canonicalDirectory))
            return {};
    }
    return target;
}

} // namespace TftpLogFilePolicy

#endif
