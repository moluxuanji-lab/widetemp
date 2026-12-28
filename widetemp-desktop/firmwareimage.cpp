// SPDX-License-Identifier: GPL-3.0-or-later
#include "firmwareimage.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QObject>
#include <QVector>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <limits>

namespace FirmwareImage {

namespace {

constexpr std::array<quint32, 256> makeCrc32Table()
{
    std::array<quint32, 256> table{};
    for (quint32 i = 0; i < 256; ++i) {
        quint32 c = i;
        for (int bit = 0; bit < 8; ++bit)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        table[i] = c;
    }
    return table;
}

constexpr auto kCrc32Table = makeCrc32Table();

QString slotHintForAddress(quint32 addr)
{
    if (addr >= BootBase && addr < BootBase + BootPartitionSize)
        return QObject::tr("（地址属于 Bootloader 分区 0x08000000）");
    if (addr >= AppBase && addr < AppBase + AppPartitionSize)
        return QObject::tr("（地址属于应用固件分区 0x08020000）");
    return {};
}

bool parseHexByte(QByteArrayView view, int offset, quint8 *out)
{
    if (offset < 0 || offset + 2 > view.size())
        return false;
    const auto nibble = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
        if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
        return -1;
    };
    const int hi = nibble(view[offset]);
    const int lo = nibble(view[offset + 1]);
    if (hi < 0 || lo < 0)
        return false;
    *out = static_cast<quint8>((hi << 4) | lo);
    return true;
}

QByteArrayView trimAsciiWhitespace(QByteArrayView view)
{
    auto isSpace = [](char ch) {
        return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\v' || ch == '\f';
    };
    qsizetype begin = 0;
    qsizetype end = view.size();
    while (begin < end && isSpace(view[begin]))
        ++begin;
    while (end > begin && isSpace(view[end - 1]))
        --end;
    return view.sliced(begin, end - begin);
}

bool parseIntelHex(QByteArrayView bytes, const SlotSpec &spec, QByteArray *out, QString *error)
{
    constexpr int kMaxHexRecords = 200000;
    struct Chunk {
        quint32 addr = 0;
        QByteArray data;
    };
    QVector<Chunk> chunks;
    quint32 upper = 0;
    bool seenEof = false;
    quint32 minAddr = std::numeric_limits<quint32>::max();
    quint32 maxEnd = 0;

    qsizetype pos = 0;
    int lineNo = 0;
    int recordCount = 0;
    while (pos <= bytes.size()) {
        const qsizetype nl = bytes.indexOf('\n', pos);
        const QByteArrayView rawLine = (nl < 0)
            ? bytes.sliced(pos)
            : bytes.sliced(pos, nl - pos);
        pos = (nl < 0) ? (bytes.size() + 1) : (nl + 1);
        ++lineNo;

        const QByteArrayView line = trimAsciiWhitespace(rawLine);
        if (line.isEmpty())
            continue;
        if (++recordCount > kMaxHexRecords) {
            *error = QObject::tr("Intel HEX 记录数超出上限（%1 条）。").arg(kMaxHexRecords);
            return false;
        }
        if (seenEof) {
            *error = QObject::tr("Intel HEX 第 %1 行位于 EOF 记录之后。").arg(lineNo);
            return false;
        }
        if (!line.startsWith(':')) {
            *error = QObject::tr("Intel HEX 第 %1 行格式无效（缺少 ':' 前缀）。").arg(lineNo);
            return false;
        }
        const QByteArrayView hex = line.sliced(1);
        if (hex.size() < 10 || (hex.size() % 2) != 0) {
            *error = QObject::tr("Intel HEX 第 %1 行长度无效。").arg(lineNo);
            return false;
        }
        quint8 count = 0;
        if (!parseHexByte(hex, 0, &count) || hex.size() != (5 + count) * 2) {
            *error = QObject::tr("Intel HEX 第 %1 行字节计数不匹配或含非法字符。").arg(lineNo);
            return false;
        }
        QByteArray rec(5 + count, '\0');
        quint8 sum = 0;
        for (int i = 0; i < rec.size(); ++i) {
            quint8 b = 0;
            if (!parseHexByte(hex, i * 2, &b)) {
                *error = QObject::tr("Intel HEX 第 %1 行包含非法十六进制字符。").arg(lineNo);
                return false;
            }
            rec[i] = static_cast<char>(b);
            sum = static_cast<quint8>(sum + b);
        }
        if (sum != 0) {
            *error = QObject::tr("Intel HEX 第 %1 行校验和错误。").arg(lineNo);
            return false;
        }
        const quint32 addr16 = (static_cast<quint8>(rec[1]) << 8) | static_cast<quint8>(rec[2]);
        const quint8 type = static_cast<quint8>(rec[3]);
        if (type == 0x00) {
            if (count == 0)
                continue;
            const quint64 absStart64 = quint64(upper) + quint64(addr16);
            const quint64 absEnd64 = absStart64 + quint64(count);
            const quint64 slotStart64 = spec.base;
            const quint64 slotEnd64 = quint64(spec.base) + quint64(spec.maxSize);
            if (absStart64 < slotStart64 || absEnd64 > slotEnd64) {
                const quint32 absAddr = static_cast<quint32>(absStart64);
                const quint32 absEnd = static_cast<quint32>(absEnd64 - 1);
                *error = QObject::tr("HEX 地址越界：%1–%2 不在 %3 分区范围 %4–%5 内%6。")
                             .arg(formatHexAddress(absAddr),
                                  formatHexAddress(absEnd),
                                  spec.label,
                                  formatHexAddress(spec.base),
                                  formatHexAddress(spec.base + spec.maxSize - 1),
                                  slotHintForAddress(absAddr));
                return false;
            }
            const quint32 absAddr = static_cast<quint32>(absStart64);
            const quint32 absEnd = static_cast<quint32>(absEnd64);
            chunks.push_back({absAddr, rec.mid(4, count)});
            minAddr = qMin(minAddr, absAddr);
            maxEnd = qMax(maxEnd, absEnd);
        } else if (type == 0x01) {
            if (count != 0 || addr16 != 0) {
                *error = QObject::tr("Intel HEX 第 %1 行 EOF 记录元数据无效。").arg(lineNo);
                return false;
            }
            seenEof = true;
        } else if (type == 0x02) {
            if (count != 2) {
                *error = QObject::tr("Intel HEX 第 %1 行扩展段地址长度错误。").arg(lineNo);
                return false;
            }
            const quint32 seg = (static_cast<quint8>(rec[4]) << 8) | static_cast<quint8>(rec[5]);
            upper = seg << 4;
        } else if (type == 0x04) {
            if (count != 2) {
                *error = QObject::tr("Intel HEX 第 %1 行扩展线性地址长度错误。").arg(lineNo);
                return false;
            }
            const quint32 hi = (static_cast<quint8>(rec[4]) << 8) | static_cast<quint8>(rec[5]);
            upper = hi << 16;
        } else if (type == 0x03 || type == 0x05) {
            // Start segment/linear address metadata; ignored for Flash payload.
        } else {
            *error = QObject::tr("Intel HEX 第 %1 行包含不支持的记录类型 0x%2。")
                         .arg(lineNo)
                         .arg(type, 2, 16, QLatin1Char('0'));
            return false;
        }
    }

    if (chunks.isEmpty()) {
        *error = QObject::tr("Intel HEX 文件不包含任何 Flash 数据记录。");
        return false;
    }
    if (!seenEof) {
        *error = QObject::tr("Intel HEX 文件缺少 EOF (:00000001FF) 结束记录。");
        return false;
    }
    if (minAddr != spec.base) {
        *error = QObject::tr("HEX 起始地址为 %1，与 %2 槽起点 %3 不一致。")
                     .arg(formatHexAddress(minAddr), spec.label, formatHexAddress(spec.base));
        return false;
    }

    QByteArray image(static_cast<qsizetype>(maxEnd - spec.base), '\xFF');
    for (const auto &chunk : chunks) {
        const qsizetype off = static_cast<qsizetype>(chunk.addr - spec.base);
        image.replace(off, chunk.data.size(), chunk.data);
    }
    *out = std::move(image);
    return true;
}

bool parseElf32(QByteArrayView bytes, const SlotSpec &spec, QByteArray *out, QString *error)
{
    if (bytes.size() < 52) {
        *error = QObject::tr("ELF 文件过短，不是有效的 ELF32 可执行文件。");
        return false;
    }
    const auto *u = reinterpret_cast<const uchar *>(bytes.data());
    if (u[0] != 0x7Fu || u[1] != 'E' || u[2] != 'L' || u[3] != 'F') {
        *error = QObject::tr("缺少 ELF 魔数 (\\x7FELF)。");
        return false;
    }
    if (u[4] != 1 || u[5] != 1 || u[6] != 1) {
        *error = QObject::tr("仅支持 32 位小端 ARM ELF32 格式。");
        return false;
    }
    const quint16 eType = qFromLittleEndian<quint16>(u + 16);
    const quint16 eMachine = qFromLittleEndian<quint16>(u + 18);
    const quint32 eVersion = qFromLittleEndian<quint32>(u + 20);
    const quint32 ePhoff = qFromLittleEndian<quint32>(u + 28);
    const quint16 eEhsize = qFromLittleEndian<quint16>(u + 40);
    const quint16 ePhentsize = qFromLittleEndian<quint16>(u + 42);
    const quint16 ePhnum = qFromLittleEndian<quint16>(u + 44);
    if (eType != 2 || eMachine != 40 || eVersion != 1 || eEhsize != 52 || ePhentsize != 32) {
        *error = QObject::tr("期望 ARM ELF32 可执行文件（ET_EXEC / EM_ARM）。");
        return false;
    }
    const quint64 phEnd = quint64(ePhoff) + quint64(ePhnum) * quint64(ePhentsize);
    if (phEnd > static_cast<quint64>(bytes.size())) {
        *error = QObject::tr("ELF 程序头表越界或文件不完整。");
        return false;
    }

    struct Segment {
        quint32 paddr = 0;
        quint32 offset = 0;
        quint32 filesz = 0;
    };
    QVector<Segment> segments;
    const quint64 slotStart64 = spec.base;
    const quint64 slotEnd64 = quint64(spec.base) + quint64(spec.maxSize);

    for (quint16 i = 0; i < ePhnum; ++i) {
        const uchar *ph = u + ePhoff + static_cast<quint32>(i) * ePhentsize;
        const quint32 pType = qFromLittleEndian<quint32>(ph + 0);
        const quint32 pOffset = qFromLittleEndian<quint32>(ph + 4);
        const quint32 pPaddr = qFromLittleEndian<quint32>(ph + 12);
        const quint32 pFilesz = qFromLittleEndian<quint32>(ph + 16);
        const quint32 pMemsz = qFromLittleEndian<quint32>(ph + 20);
        if (pType != 1 || pFilesz == 0)
            continue;
        if (pFilesz > pMemsz
            || quint64(pOffset) + quint64(pFilesz) > static_cast<quint64>(bytes.size())) {
            *error = QObject::tr("ELF PT_LOAD 段 #%1 文件偏移或长度非法。").arg(i);
            return false;
        }
        const quint64 segStart = pPaddr;
        const quint64 segEnd = quint64(pPaddr) + quint64(pFilesz);
        if (segStart < slotStart64 || segEnd > slotEnd64) {
            *error = QObject::tr("ELF 加载段 %1–%2 不在 %3 分区范围 %4–%5 内%6。")
                         .arg(formatHexAddress(pPaddr),
                              formatHexAddress(static_cast<quint32>(segEnd - 1)),
                              spec.label,
                              formatHexAddress(spec.base),
                              formatHexAddress(spec.base + spec.maxSize - 1),
                              slotHintForAddress(pPaddr));
            return false;
        }
        segments.push_back({pPaddr, pOffset, pFilesz});
    }

    if (segments.isEmpty()) {
        *error = QObject::tr("ELF 文件不包含可加载的 Flash 段（PT_LOAD）。");
        return false;
    }
    std::sort(segments.begin(), segments.end(), [](const Segment &a, const Segment &b) {
        return a.paddr < b.paddr;
    });
    if (segments.first().paddr != spec.base || segments.first().filesz < 8) {
        *error = QObject::tr("ELF 首段地址为 %1，与 %2 槽起点 %3 不一致。")
                     .arg(formatHexAddress(segments.first().paddr),
                          spec.label,
                          formatHexAddress(spec.base));
        return false;
    }

    const quint32 endAddr = segments.last().paddr + segments.last().filesz;
    QByteArray image(static_cast<qsizetype>(endAddr - spec.base), '\xFF');
    quint32 cursor = spec.base;
    for (const auto &seg : segments) {
        if (seg.paddr < cursor) {
            *error = QObject::tr("ELF PT_LOAD 加载段存在地址重叠。");
            return false;
        }
        const qsizetype dst = static_cast<qsizetype>(seg.paddr - spec.base);
        image.replace(dst, static_cast<qsizetype>(seg.filesz),
                      bytes.data() + seg.offset, static_cast<qsizetype>(seg.filesz));
        cursor = seg.paddr + seg.filesz;
    }
    *out = std::move(image);
    return true;
}

} // namespace

SlotSpec slotSpec(Slot slot)
{
    if (slot == Slot::Bootloader) {
        return {
            Slot::Bootloader,
            QObject::tr("Bootloader"),
            QStringLiteral("bl"),
            QStringLiteral("S0–S4"),
            BootBase,
            BootPartitionSize,
            BootMaxSize,
        };
    }
    return {
        Slot::Application,
        QObject::tr("应用固件"),
        QStringLiteral("app"),
        QStringLiteral("S5–S7"),
        AppBase,
        AppPartitionSize,
        AppMaxRawSize,
    };
}

quint32 ieeeCrc32(QByteArrayView data)
{
    quint32 crc = 0xFFFFFFFFu;
    const auto *p = reinterpret_cast<const uchar *>(data.data());
    for (qsizetype i = 0; i < data.size(); ++i)
        crc = kCrc32Table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

QString formatCrc32(quint32 crc)
{
    return QStringLiteral("%1").arg(crc, 8, 16, QLatin1Char('0')).toUpper();
}

QString sha256Hex(QByteArrayView data)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QString formatHexAddress(quint32 addr, int width)
{
    return QStringLiteral("0x%1").arg(QString::number(addr, 16).toUpper().rightJustified(width, QLatin1Char('0')));
}

QString formatByteSize(quint64 bytes)
{
    const QString exact = QLocale::c().toString(bytes);
    const double kib = static_cast<double>(bytes) / 1024.0;
    return QStringLiteral("%1 B (%2 KiB)").arg(exact, QString::number(kib, 'f', 2));
}

bool isRblPackage(const QString &fileName, QByteArrayView bytes)
{
    if (fileName.endsWith(QStringLiteral(".rbl"), Qt::CaseInsensitive))
        return true;
    return bytes.size() >= 4
        && bytes[0] == 'R' && bytes[1] == 'B' && bytes[2] == 'L' && bytes[3] == '\0';
}

ValidationResult validateStm32Image(QByteArrayView image, Slot slot)
{
    const SlotSpec spec = slotSpec(slot);
    ValidationResult res;
    if (image.isEmpty()) {
        res.issues.append(QObject::tr("镜像内容为空（0 B）。"));
        return res;
    }
    const quint64 size = static_cast<quint64>(image.size());
    if (size > spec.maxSize) {
        QString msg = QObject::tr("镜像大小 %1 超出 %2 分区上限 %3")
                          .arg(formatByteSize(size), spec.label, formatByteSize(spec.maxSize));
        if (slot == Slot::Application)
            msg += QObject::tr("（尾 96 B 保留给 QBoot fw_info）");
        msg += QObject::tr("。");
        res.issues.append(msg);
    }
    if (size < VectorTableMinSize) {
        res.issues.append(QObject::tr("镜像长度 %1 B 短于 STM32F407 向量表最小要求（0x188 / 392 B）。")
                              .arg(size));
        return res;
    }

    const auto *u = reinterpret_cast<const uchar *>(image.data());
    res.hasVectors = true;
    res.sp = qFromLittleEndian<quint32>(u + 0);
    res.resetHandler = qFromLittleEndian<quint32>(u + 4);

    if (!(res.sp > SramStart && res.sp <= SramEnd && (res.sp & 0x3u) == 0u)) {
        res.issues.append(
            QObject::tr("初始栈指针 SP 无效：%1（需在 0x20000004–0x20020000 且 4 字节对齐）。")
                .arg(formatHexAddress(res.sp)));
    }
    const quint32 resetAddr = res.resetHandler & ~1u;
    const quint64 resetLimit = quint64(spec.base) + size;
    if ((res.resetHandler & 1u) == 0u
        || resetAddr < spec.base + VectorTableMinSize
        || quint64(resetAddr) >= resetLimit) {
        res.issues.append(
            QObject::tr("复位向量 Reset_Handler 无效：%1（Thumb 最低位需为 1，且位于 %2–%3）。")
                .arg(formatHexAddress(res.resetHandler),
                     formatHexAddress(spec.base + VectorTableMinSize),
                     formatHexAddress(static_cast<quint32>(resetLimit - 1))));
    }
    res.ok = res.issues.isEmpty();
    return res;
}

ParsedImage parseBytes(const QString &fileName, QByteArrayView bytes, Slot slot,
                       const QString &filePath)
{
    const SlotSpec spec = slotSpec(slot);
    ParsedImage out;
    out.filePath = filePath;
    out.fileName = fileName;
    out.slot = slot;
    out.base = spec.base;

    if (isRblPackage(fileName, bytes)) {
        out.error = QObject::tr("检测到 RBL 压缩升级包（用于 TFTP / U 盘 OTA）；J-Link 烧录请使用原始 .bin / .hex / .elf 文件。");
        return out;
    }

    const QString lower = fileName.toLower();
    QByteArray image;
    QString error;
    if (lower.endsWith(QStringLiteral(".hex")) || lower.endsWith(QStringLiteral(".ihex"))) {
        out.format = QStringLiteral("HEX");
        if (!parseIntelHex(bytes, spec, &image, &error)) {
            out.error = error;
            return out;
        }
    } else if (lower.endsWith(QStringLiteral(".elf"))
               || lower.endsWith(QStringLiteral(".axf"))
               || (bytes.size() >= 4
                   && static_cast<uchar>(bytes[0]) == 0x7Fu
                   && bytes[1] == 'E' && bytes[2] == 'L' && bytes[3] == 'F')) {
        out.format = QStringLiteral("ELF");
        if (!parseElf32(bytes, spec, &image, &error)) {
            out.error = error;
            return out;
        }
    } else {
        out.format = QStringLiteral("BIN");
        image = QByteArray(bytes.data(), bytes.size());
    }

    out.data = std::move(image);
    out.crc32 = ieeeCrc32(out.data);
    out.crc32Hex = formatCrc32(out.crc32);
    out.sha256Hex = sha256Hex(out.data);
    out.validation = validateStm32Image(out.data, slot);
    out.ok = true;
    return out;
}

ParsedImage parseFile(const QString &filePath, Slot slot)
{
    const QFileInfo info(filePath);
    ParsedImage out;
    out.filePath = filePath;
    out.fileName = info.fileName();
    out.slot = slot;
    out.base = slotSpec(slot).base;

    if (!info.exists() || !info.isFile()) {
        out.error = QObject::tr("文件不存在或无法访问：%1").arg(filePath);
        return out;
    }
    const QString lower = info.fileName().toLower();
    const bool isElfExt = lower.endsWith(QStringLiteral(".elf"))
                       || lower.endsWith(QStringLiteral(".axf"));
    const qint64 limit = isElfExt ? MaxElfFileBytes : MaxBinaryFileBytes;
    if (info.size() > limit) {
        out.error = QObject::tr("文件过大（%1），超出读取上限 %2。")
                        .arg(formatByteSize(static_cast<quint64>(info.size())),
                             formatByteSize(static_cast<quint64>(limit)));
        return out;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        out.error = QObject::tr("无法打开文件：%1（%2）").arg(filePath, file.errorString());
        return out;
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        out.error = QObject::tr("读取文件失败：%1（%2）").arg(filePath, file.errorString());
        return out;
    }
    return parseBytes(info.fileName(), bytes, slot, filePath);
}

} // namespace FirmwareImage
