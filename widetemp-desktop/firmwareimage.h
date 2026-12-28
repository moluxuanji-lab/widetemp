// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringList>
#include <QtGlobal>

namespace FirmwareImage {

enum class Slot {
    Bootloader,
    Application,
};

inline constexpr quint32 FlashBase = 0x08000000u;
inline constexpr quint32 FlashTotalSize = 512u * 1024u;
inline constexpr quint32 BootBase = 0x08000000u;
inline constexpr quint32 BootPartitionSize = 128u * 1024u;
inline constexpr quint32 BootMaxSize = 128u * 1024u;
inline constexpr quint32 AppBase = 0x08020000u;
inline constexpr quint32 AppPartitionSize = 384u * 1024u;
inline constexpr quint32 RblHeaderSize = 96u;
inline constexpr quint32 AppMaxRawSize = AppPartitionSize - RblHeaderSize;
inline constexpr quint32 SramStart = 0x20000000u;
inline constexpr quint32 SramEnd = 0x20020000u;
inline constexpr quint32 VectorTableMinSize = 0x188u;

inline constexpr qint64 MaxBinaryFileBytes = 16LL * 1024 * 1024;
inline constexpr qint64 MaxElfFileBytes = 64LL * 1024 * 1024;

struct SlotSpec {
    Slot slot = Slot::Application;
    QString label;
    QString shortId;
    QString sectors;
    quint32 base = 0;
    quint32 partitionSize = 0;
    quint32 maxSize = 0;
};

SlotSpec slotSpec(Slot slot);

struct ValidationResult {
    bool ok = false;
    QStringList issues;
    bool hasVectors = false;
    quint32 sp = 0;
    quint32 resetHandler = 0;
};

struct ParsedImage {
    bool ok = false;
    QString error;
    QString filePath;
    QString fileName;
    QString format;
    Slot slot = Slot::Application;
    quint32 base = 0;
    QByteArray data;
    quint32 crc32 = 0;
    QString crc32Hex;
    QString sha256Hex;
    ValidationResult validation;
};

quint32 ieeeCrc32(QByteArrayView data);
QString formatCrc32(quint32 crc);
QString sha256Hex(QByteArrayView data);
QString formatHexAddress(quint32 addr, int width = 8);
QString formatByteSize(quint64 bytes);
bool isRblPackage(const QString &fileName, QByteArrayView bytes);
ValidationResult validateStm32Image(QByteArrayView image, Slot slot);
ParsedImage parseBytes(const QString &fileName, QByteArrayView bytes, Slot slot,
                       const QString &filePath = {});
ParsedImage parseFile(const QString &filePath, Slot slot);

} // namespace FirmwareImage
