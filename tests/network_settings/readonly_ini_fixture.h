// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QFile>
#include <QFileInfo>

class ReadOnlyIni
{
public:
    explicit ReadOnlyIni(const QString &fileName)
        : file(fileName), directory(QFileInfo(file).absolutePath()),
          filePerm(QFile::permissions(file)), dirPerm(QFile::permissions(directory)) {}
    bool lock()
    {
        const auto mask=~(QFile::WriteOwner|QFile::WriteUser|QFile::WriteGroup|QFile::WriteOther);
        changed=true;
        return QFile::setPermissions(file,filePerm&mask) &&
               QFile::setPermissions(directory,dirPerm&mask);
    }
    bool effective() const
    {
        return !QFileInfo(file).isWritable() && !QFileInfo(directory).isWritable();
    }
    void restore()
    {
        if (changed) {
            QFile::setPermissions(directory,dirPerm);
            QFile::setPermissions(file,filePerm);
            changed=false;
        }
    }
    ~ReadOnlyIni(){ restore(); }
private:
    QString file,directory;
    QFile::Permissions filePerm,dirPerm;
    bool changed=false;
};
