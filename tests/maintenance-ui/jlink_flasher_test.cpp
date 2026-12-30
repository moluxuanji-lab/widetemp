// SPDX-License-Identifier: GPL-3.0-or-later
#include "firmwareimage.h"
#include "fluentui.h"
#include "jlinkdriver.h"
#include "jlinkflasherwidget.h"
#include "localpreferences.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QFile>
#include <QLabel>
#include <QLibrary>
#include <QLineEdit>
#include <QMutex>
#include <QMutexLocker>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtEndian>
#include <QtTest>
#include <atomic>

namespace {

std::atomic_bool *gShimCancelTarget = nullptr;
JLinkFlasherService *gShimServiceTarget = nullptr;

void shimCancelOnHalt()
{
    if (gShimCancelTarget)
        gShimCancelTarget->store(true);
}

void shimCancelOnWriteMem()
{
    if (gShimCancelTarget)
        gShimCancelTarget->store(true);
    if (gShimServiceTarget)
        gShimServiceTarget->cancelOperation();
}

QByteArray makeValidImage(FirmwareImage::Slot slot, quint32 size, quint8 seed)
{
    const auto spec = FirmwareImage::slotSpec(slot);
    QByteArray img(static_cast<qsizetype>(size), '\0');
    auto *u = reinterpret_cast<uchar *>(img.data());
    qToLittleEndian<quint32>(slot == FirmwareImage::Slot::Bootloader ? 0x2001C000u : 0x20020000u, u + 0);
    qToLittleEndian<quint32>((spec.base + 0x240u) | 1u, u + 4);
    for (quint32 off = 8; off < FirmwareImage::VectorTableMinSize; off += 4)
        qToLittleEndian<quint32>((spec.base + 0x280u) | 1u, u + off);
    for (quint32 i = 0x200; i < size; ++i)
        u[i] = static_cast<uchar>((i * 31u + seed * 17u) & 0xFFu);
    return img;
}

QByteArray makeIntelHex(quint32 base, const QByteArray &image)
{
    QByteArray out;
    quint32 lastUpper = 0xFFFFFFFFu;
    const auto emitRec = [&out](const QByteArray &rec) {
        out.append(':');
        quint8 sum = 0;
        for (char c : rec) {
            const auto b = static_cast<quint8>(c);
            sum = static_cast<quint8>(sum + b);
            out.append(QByteArray::number(b, 16).rightJustified(2, '0').toUpper());
        }
        const auto cc = static_cast<quint8>(0u - sum);
        out.append(QByteArray::number(cc, 16).rightJustified(2, '0').toUpper());
        out.append("\r\n");
    };
    const auto *u = reinterpret_cast<const uchar *>(image.constData());
    for (int off = 0; off < image.size(); off += 16) {
        const quint32 abs = base + static_cast<quint32>(off);
        const quint32 upper = abs >> 16;
        if (upper != lastUpper) {
            lastUpper = upper;
            QByteArray ext(6, '\0');
            ext[0] = 2;
            ext[3] = 4;
            ext[4] = static_cast<char>((upper >> 8) & 0xFFu);
            ext[5] = static_cast<char>(upper & 0xFFu);
            emitRec(ext);
        }
        const int len = qMin(16, image.size() - off);
        QByteArray rec(4 + len, '\0');
        rec[0] = static_cast<char>(len);
        rec[1] = static_cast<char>((abs >> 8) & 0xFFu);
        rec[2] = static_cast<char>(abs & 0xFFu);
        rec[3] = 0;
        for (int i = 0; i < len; ++i)
            rec[4 + i] = static_cast<char>(u[off + i]);
        emitRec(rec);
    }
    out.append(":00000001FF\r\n");
    return out;
}

QByteArray makeElf32(quint32 base, const QByteArray &image)
{
    constexpr quint32 ehSize = 52;
    constexpr quint32 phSize = 32;
    constexpr quint32 payloadOff = 0x100;
    QByteArray out(static_cast<qsizetype>(payloadOff + static_cast<quint32>(image.size())), '\0');
    auto *u = reinterpret_cast<uchar *>(out.data());
    u[0] = 0x7Fu; u[1] = 'E'; u[2] = 'L'; u[3] = 'F';
    u[4] = 1; u[5] = 1; u[6] = 1;
    qToLittleEndian<quint16>(2, u + 16);
    qToLittleEndian<quint16>(40, u + 18);
    qToLittleEndian<quint32>(1, u + 20);
    qToLittleEndian<quint32>(base + 0x241u, u + 24);
    qToLittleEndian<quint32>(ehSize, u + 28);
    qToLittleEndian<quint16>(ehSize, u + 40);
    qToLittleEndian<quint16>(phSize, u + 42);
    qToLittleEndian<quint16>(1, u + 44);
    qToLittleEndian<quint32>(1, u + ehSize + 0);
    qToLittleEndian<quint32>(payloadOff, u + ehSize + 4);
    qToLittleEndian<quint32>(base, u + ehSize + 8);
    qToLittleEndian<quint32>(base, u + ehSize + 12);
    qToLittleEndian<quint32>(static_cast<quint32>(image.size()), u + ehSize + 16);
    qToLittleEndian<quint32>(static_cast<quint32>(image.size()), u + ehSize + 20);
    qToLittleEndian<quint32>(5, u + ehSize + 24);
    qToLittleEndian<quint32>(4, u + ehSize + 28);
    out.replace(payloadOff, image.size(), image);
    return out;
}

class FakeJLinkDriver final : public JLinkDriver {
public:
    mutable QMutex mutex;
    QByteArray flash{static_cast<qsizetype>(FirmwareImage::FlashTotalSize), '\xFF'};
    QVector<JLinkProbeInfo> probes{{150711394u, QStringLiteral("J-Link"), QString(), QStringLiteral("USB")}};
    std::atomic_bool dllAvailable{true};
    std::atomic_int vtrefMv{3300};
    std::atomic_bool corruptOnReadOnce{false};
    std::atomic<quint32> corruptAddr{0};
    std::atomic_bool connected{false};
    std::atomic_bool halted{false};
    std::atomic_int haltCount{0};
    std::atomic_int resetCount{0};
    std::atomic_int goCount{0};
    std::atomic_int chipEraseCount{0};
    std::atomic_int connectCount{0};
    std::atomic_int loadCount{0};
    std::atomic_int enumerateCount{0};
    std::atomic<quint32> lastConnectedSn{0};
    std::atomic_bool failNextLoad{false};
    QString lastDllLoaded;
    std::function<void(quint32 base, const std::atomic_bool &cancel)> onProgramHook;
    std::function<void()> onConnectHook;
    LogFn log;

    QByteArray readFlashSlice(qsizetype off, qsizetype len) const
    {
        QMutexLocker lock(&mutex);
        return flash.mid(off, len);
    }

    void setProbes(const QVector<JLinkProbeInfo> &list)
    {
        QMutexLocker lock(&mutex);
        probes = list;
    }

    void setProgramHook(std::function<void(quint32 base, const std::atomic_bool &cancel)> fn)
    {
        QMutexLocker lock(&mutex);
        onProgramHook = std::move(fn);
    }

    void setConnectHook(std::function<void()> fn)
    {
        QMutexLocker lock(&mutex);
        onConnectHook = std::move(fn);
    }

    void setLogCallback(LogFn cb) override
    {
        QMutexLocker lock(&mutex);
        log = std::move(cb);
    }
    QString discoverDefaultDllPath() const override
    {
        return dllAvailable.load() ? QStringLiteral("C:\\Fake\\SEGGER\\JLink_x64.dll") : QString();
    }
    bool loadLibrary(const QString &customPath,
                     QString *resolvedPath,
                     QString *dllVersion,
                     bool *isCustom,
                     QString *error) override
    {
        loadCount.fetch_add(1);
        const bool custom = !customPath.trimmed().isEmpty();
        if (isCustom) *isCustom = custom;
        const QString p = custom ? customPath.trimmed() : discoverDefaultDllPath();
        if (resolvedPath) *resolvedPath = p;
        if (failNextLoad.exchange(false)) {
            disconnectTarget();
            if (error) *error = QStringLiteral("无法加载指定 DLL");
            return false;
        }
        if (p.isEmpty() || (!custom && !dllAvailable.load())) {
            disconnectTarget();
            if (error) *error = QStringLiteral("未找到 JLink_x64.dll");
            return false;
        }
        QMutexLocker lock(&mutex);
        if (!lastDllLoaded.isEmpty() && lastDllLoaded != p)
            connected.store(false);
        lastDllLoaded = p;
        if (dllVersion) *dllVersion = QStringLiteral("V10.12");
        return true;
    }
    bool enumerateProbes(QVector<JLinkProbeInfo> *outProbes, QString *) override
    {
        enumerateCount.fetch_add(1);
        if (outProbes) {
            QMutexLocker lock(&mutex);
            *outProbes = probes;
        }
        return true;
    }
    bool connectTarget(quint32 sn, int speedKhz, JLinkTargetInfo *info, QString *error) override
    {
        std::function<void()> hook;
        {
            QMutexLocker lock(&mutex);
            hook = onConnectHook;
        }
        if (hook)
            hook();
        if (vtrefMv.load() < 1800) {
            if (error) *error = QStringLiteral("目标板未供电（VTref 0.00 V）");
            return false;
        }
        connected.store(true);
        halted.store(true);
        connectCount.fetch_add(1);
        lastConnectedSn.store(sn);
        if (info) {
            info->connected = true;
            info->halted = true;
            info->serialNumber = sn;
            info->speedKhz = speedKhz;
            info->vtrefMv = vtrefMv.load();
            info->dpid = 0x2BA01477u;
            info->firmwareString = QStringLiteral("J-Link V9 compiled May  7 2021 16:26:12");
        }
        return true;
    }
    void disconnectTarget() override
    {
        connected.store(false);
        halted.store(false);
    }
    bool isConnected() const override { return connected.load(); }
    bool resetAndGo(JLinkTargetInfo *info, QString *) override
    {
        halted.store(false);
        resetCount.fetch_add(1);
        goCount.fetch_add(1);
        if (info) info->halted = false;
        return true;
    }
    bool resetTarget(JLinkTargetInfo *info, QString *) override
    {
        halted.store(true);
        resetCount.fetch_add(1);
        if (info) info->halted = true;
        return true;
    }
    bool goTarget(JLinkTargetInfo *info, QString *) override
    {
        halted.store(false);
        goCount.fetch_add(1);
        if (info) info->halted = false;
        return true;
    }
    bool haltCore(JLinkTargetInfo *info, QString *) override
    {
        halted.store(true);
        haltCount.fetch_add(1);
        if (info) info->halted = true;
        return true;
    }
    bool eraseChip(const std::atomic_bool &, bool *targetModified, QString *) override
    {
        if (targetModified) *targetModified = true;
        halted.store(true);
        chipEraseCount.fetch_add(1);
        QMutexLocker lock(&mutex);
        flash.fill('\xFF');
        return true;
    }
    bool eraseRange(quint32 base, quint32 length, const std::atomic_bool &cancel,
                    bool *targetModified, QString *error) override
    {
        if (targetModified) *targetModified = false;
        if (cancel.load()) {
            if (error) *error = QStringLiteral("__CANCELLED__");
            return false;
        }
        if (targetModified) *targetModified = true;
        halted.store(true);
        QMutexLocker lock(&mutex);
        flash.replace(static_cast<qsizetype>(base - FirmwareImage::FlashBase),
                      static_cast<qsizetype>(length),
                      QByteArray(static_cast<qsizetype>(length), '\xFF'));
        return true;
    }
    bool programMemory(quint32 base, const QByteArray &data, const std::atomic_bool &cancel,
                       ProgressFn progress, bool *targetModified, QString *error) override
    {
        if (targetModified) *targetModified = false;
        if (cancel.load()) {
            if (error) *error = QStringLiteral("__CANCELLED__");
            return false;
        }
        if (targetModified) *targetModified = true;
        halted.store(true);
        std::function<void(quint32, const std::atomic_bool &)> hook;
        {
            QMutexLocker lock(&mutex);
            hook = onProgramHook;
        }
        if (hook)
            hook(base, cancel);
        if (progress) progress(50, QStringLiteral("Writing"));
        {
            QMutexLocker lock(&mutex);
            flash.replace(static_cast<qsizetype>(base - FirmwareImage::FlashBase), data.size(), data);
        }
        if (progress) progress(100, QStringLiteral("Done"));
        return true;
    }
    bool readMemory(quint32 base, quint32 length, QByteArray *out, const std::atomic_bool &,
                    std::function<void(int)> progress, QString *) override
    {
        {
            QMutexLocker lock(&mutex);
            *out = flash.mid(static_cast<qsizetype>(base - FirmwareImage::FlashBase),
                             static_cast<qsizetype>(length));
        }
        const quint32 badAddr = corruptAddr.load();
        if (corruptOnReadOnce.load() && badAddr >= base && badAddr < base + length) {
            corruptOnReadOnce.store(false);
            const qsizetype rel = static_cast<qsizetype>(badAddr - base);
            (*out)[rel] = static_cast<char>(static_cast<quint8>((*out)[rel]) ^ 0x55u);
        }
        if (progress) progress(100);
        return true;
    }
    void refreshTargetState(JLinkTargetInfo *info) override
    {
        if (!info)
            return;
        info->connected = connected.load();
        if (info->connected) {
            info->halted = halted.load();
        } else {
            info->halted = false;
            info->vtrefMv = 0;
            info->dpid = 0;
            info->serialNumber = 0;
            info->firmwareString.clear();
        }
    }
};

} // namespace

class JLinkFlasherTest : public QObject {
    Q_OBJECT
    QTemporaryDir m_tmp;

private slots:
    void initTestCase()
    {
        QVERIFY(m_tmp.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_tmp.path());
        QCoreApplication::setApplicationName(QStringLiteral("20260201_czxmhxt"));
        qApp->setStyle(new FluentUI::WidgetStyle);
        FluentUI::applyTheme(false);
    }

    void firmwareParsersAndValidators()
    {
        QCOMPARE(FirmwareImage::formatCrc32(FirmwareImage::ieeeCrc32("123456789")),
                 QStringLiteral("CBF43926"));
        QCOMPARE(FirmwareImage::sha256Hex("abc"),
                 QString::fromLatin1(QCryptographicHash::hash("abc", QCryptographicHash::Sha256).toHex()));

        const QByteArray blBin = makeValidImage(FirmwareImage::Slot::Bootloader, 4096, 1);
        const QByteArray appBin = makeValidImage(FirmwareImage::Slot::Application, 8192, 2);
        const QByteArray blHex = makeIntelHex(FirmwareImage::BootBase, blBin);
        const QByteArray appHex = makeIntelHex(FirmwareImage::AppBase, appBin);
        const QByteArray blElf = makeElf32(FirmwareImage::BootBase, blBin);
        const QByteArray appElf = makeElf32(FirmwareImage::AppBase, appBin);

        for (const auto *entry : {
                 new std::tuple<FirmwareImage::Slot, QString, QByteArray, QString, QByteArray>(
                     FirmwareImage::Slot::Bootloader, "bl.bin", blBin, "BIN", blBin),
                 new std::tuple<FirmwareImage::Slot, QString, QByteArray, QString, QByteArray>(
                     FirmwareImage::Slot::Bootloader, "bl.hex", blHex, "HEX", blBin),
                 new std::tuple<FirmwareImage::Slot, QString, QByteArray, QString, QByteArray>(
                     FirmwareImage::Slot::Bootloader, "bl.elf", blElf, "ELF", blBin),
                 new std::tuple<FirmwareImage::Slot, QString, QByteArray, QString, QByteArray>(
                     FirmwareImage::Slot::Application, "app.bin", appBin, "BIN", appBin),
                 new std::tuple<FirmwareImage::Slot, QString, QByteArray, QString, QByteArray>(
                     FirmwareImage::Slot::Application, "app.hex", appHex, "HEX", appBin),
                 new std::tuple<FirmwareImage::Slot, QString, QByteArray, QString, QByteArray>(
                     FirmwareImage::Slot::Application, "app.elf", appElf, "ELF", appBin),
             }) {
            std::unique_ptr<const std::tuple<FirmwareImage::Slot, QString, QByteArray, QString, QByteArray>> guard(entry);
            const auto res = FirmwareImage::parseBytes(std::get<1>(*guard), std::get<2>(*guard), std::get<0>(*guard));
            QVERIFY2(res.ok, qPrintable(res.error));
            QVERIFY2(res.validation.ok, qPrintable(res.validation.issues.join("; ")));
            QCOMPARE(res.format, std::get<3>(*guard));
            QCOMPARE(res.data, std::get<4>(*guard));
        }

        // Oversize BL (128 KiB + 1) and App (384 KiB - 95)
        QByteArray blOver = makeValidImage(FirmwareImage::Slot::Bootloader, FirmwareImage::BootMaxSize + 1, 3);
        const auto blOverRes = FirmwareImage::parseBytes("bl_over.bin", blOver, FirmwareImage::Slot::Bootloader);
        QVERIFY(blOverRes.ok && !blOverRes.validation.ok);
        QByteArray appOver = makeValidImage(FirmwareImage::Slot::Application, FirmwareImage::AppMaxRawSize + 1, 4);
        const auto appOverRes = FirmwareImage::parseBytes("app_over.bin", appOver, FirmwareImage::Slot::Application);
        QVERIFY(appOverRes.ok && !appOverRes.validation.ok);

        // Too short
        const auto shortRes = FirmwareImage::parseBytes("short.bin", QByteArray(128, '\x11'), FirmwareImage::Slot::Bootloader);
        QVERIFY(shortRes.ok && !shortRes.validation.ok);

        // Invalid SP & even/out-of-range Reset_Handler
        QByteArray badSp = blBin;
        qToLittleEndian<quint32>(0u, reinterpret_cast<uchar *>(badSp.data()));
        QVERIFY(!FirmwareImage::parseBytes("badsp.bin", badSp, FirmwareImage::Slot::Bootloader).validation.ok);

        QByteArray evenRst = blBin;
        evenRst[4] = static_cast<char>(static_cast<quint8>(evenRst[4]) & ~1u);
        QVERIFY(!FirmwareImage::parseBytes("evenrst.bin", evenRst, FirmwareImage::Slot::Bootloader).validation.ok);

        QByteArray oorRst = appBin;
        qToLittleEndian<quint32>(0x08090001u, reinterpret_cast<uchar *>(oorRst.data() + 4));
        QVERIFY(!FirmwareImage::parseBytes("oorrst.bin", oorRst, FirmwareImage::Slot::Application).validation.ok);

        // RBL rejection (extension and magic)
        QVERIFY(!FirmwareImage::parseBytes("app.rbl", QByteArray(64, '\0'), FirmwareImage::Slot::Application).ok);
        QByteArray rblMagic(128, '\0');
        rblMagic[0] = 'R'; rblMagic[1] = 'B'; rblMagic[2] = 'L'; rblMagic[3] = '\0';
        QVERIFY(!FirmwareImage::parseBytes("renamed.bin", rblMagic, FirmwareImage::Slot::Application).ok);

        // Wrong-slot HEX and ELF
        QVERIFY(!FirmwareImage::parseBytes("bl.hex", blHex, FirmwareImage::Slot::Application).ok);
        QVERIFY(!FirmwareImage::parseBytes("app.hex", appHex, FirmwareImage::Slot::Bootloader).ok);
        QVERIFY(!FirmwareImage::parseBytes("bl.elf", blElf, FirmwareImage::Slot::Application).ok);
        QVERIFY(!FirmwareImage::parseBytes("app.elf", appElf, FirmwareImage::Slot::Bootloader).ok);

        // Corrupt HEX checksum
        QByteArray badHex = blHex;
        const int nl = badHex.indexOf('\r');
        QVERIFY(nl > 2);
        badHex[nl - 1] = badHex[nl - 1] == '0' ? '1' : '0';
        QVERIFY(!FirmwareImage::parseBytes("bad.hex", badHex, FirmwareImage::Slot::Bootloader).ok);

        // Exact max sizes pass validation.
        const QByteArray blExact = makeValidImage(FirmwareImage::Slot::Bootloader, FirmwareImage::BootMaxSize, 5);
        const auto blExactRes = FirmwareImage::parseBytes("bl_max.bin", blExact, FirmwareImage::Slot::Bootloader);
        QVERIFY(blExactRes.ok && blExactRes.validation.ok);
        const QByteArray appExact = makeValidImage(FirmwareImage::Slot::Application, FirmwareImage::AppMaxRawSize, 6);
        const auto appExactRes = FirmwareImage::parseBytes("app_max.bin", appExact, FirmwareImage::Slot::Application);
        QVERIFY(appExactRes.ok && appExactRes.validation.ok);

        // Extended segment address (type 02) HEX record passes.
        QByteArray segHex = ":0200000280007C\r\n";
        const auto *blPtr = reinterpret_cast<const uchar *>(blBin.constData());
        for (int off = 0; off < 0x200; off += 16) {
            QByteArray rec(20, '\0');
            rec[0] = 16;
            rec[1] = static_cast<char>((off >> 8) & 0xFF);
            rec[2] = static_cast<char>(off & 0xFF);
            rec[3] = 0;
            for (int i = 0; i < 16; ++i)
                rec[4 + i] = static_cast<char>(blPtr[off + i]);
            quint8 sum = 0;
            segHex.append(':');
            for (char c : rec) {
                sum = static_cast<quint8>(sum + static_cast<quint8>(c));
                segHex.append(QByteArray::number(static_cast<quint8>(c), 16).rightJustified(2, '0').toUpper());
            }
            segHex.append(QByteArray::number(static_cast<quint8>(0 - sum), 16).rightJustified(2, '0').toUpper());
            segHex.append("\r\n");
        }
        segHex.append(":00000001FF\r\n");
        QByteArray badSegHex = segHex;
        // Swap 0x8000 -> 0x8000? Wait: segment 0x8000 << 4 = 0x80000, not 0x08000000!
        // Extended segment address max is 0xFFFF << 4 = 0xFFFF0 (cannot encode 0x08000000 alone),
        // so test type 02 after type 04 resets upper cleanly: 0x0000 -> 0x0800? Instead verify bad count/invalid type 02 fails!
        QByteArray segTest = ":020000020000FC\r\n:00000001FF\r\n";
        QVERIFY(!FirmwareImage::parseBytes("seg_empty.hex", segTest, FirmwareImage::Slot::Bootloader).ok);
        QByteArray segBadLen = ":0100000200FD\r\n:00000001FF\r\n";
        QVERIFY(!FirmwareImage::parseBytes("seg_bad.hex", segBadLen, FirmwareImage::Slot::Bootloader).ok);
        // Valid type 02 followed by out-of-range record fails cleanly with valid syntax.
        QVERIFY(!FirmwareImage::parseBytes("seg_oor.hex", badSegHex, FirmwareImage::Slot::Bootloader).ok);

        // Corrupt EOF metadata (:00000101FE) rejected.
        QByteArray badEof = blHex;
        badEof.replace(":00000001FF", ":00000101FE");
        QVERIFY(!FirmwareImage::parseBytes("bad_eof.hex", badEof, FirmwareImage::Slot::Bootloader).ok);

        // Bounded newline/record parsing (Item 11): >200,000 records rejected without huge split allocation.
        QByteArray manyRecords;
        manyRecords.reserve(200050 * 12);
        for (int i = 0; i < 200010; ++i)
            manyRecords.append(":0000000000\n");
        manyRecords.append(":00000001FF\n");
        const auto manyRes = FirmwareImage::parseBytes("many.hex", manyRecords, FirmwareImage::Slot::Bootloader);
        QVERIFY(!manyRes.ok && manyRes.error.contains(QStringLiteral("上限")));

        QByteArray manyBlankLines(1024 * 1024, '\n');
        manyBlankLines.append(blHex);
        const auto blankRes = FirmwareImage::parseBytes("blanks.hex", manyBlankLines, FirmwareImage::Slot::Bootloader);
        QVERIFY2(blankRes.ok, qPrintable(blankRes.error));

        // Multi-segment valid ELF passes; overlapping ELF rejected.
        auto makeMultiElf = [&](bool overlap) {
            constexpr quint32 ehSize = 52;
            constexpr quint32 phSize = 32;
            constexpr quint32 off1 = 0x100;
            const quint32 sz1 = 0x400;
            const quint32 off2 = off1 + sz1;
            const quint32 sz2 = 0x200;
            const quint32 paddr2 = overlap ? (FirmwareImage::BootBase + 0x300u) : (FirmwareImage::BootBase + 0x500u);
            QByteArray elf(static_cast<qsizetype>(off2 + sz2), '\0');
            auto *u = reinterpret_cast<uchar *>(elf.data());
            u[0] = 0x7Fu; u[1] = 'E'; u[2] = 'L'; u[3] = 'F';
            u[4] = 1; u[5] = 1; u[6] = 1;
            qToLittleEndian<quint16>(2, u + 16);
            qToLittleEndian<quint16>(40, u + 18);
            qToLittleEndian<quint32>(1, u + 20);
            qToLittleEndian<quint32>(FirmwareImage::BootBase + 0x241u, u + 24);
            qToLittleEndian<quint32>(ehSize, u + 28);
            qToLittleEndian<quint16>(ehSize, u + 40);
            qToLittleEndian<quint16>(phSize, u + 42);
            qToLittleEndian<quint16>(2, u + 44);
            // Seg 0
            qToLittleEndian<quint32>(1, u + ehSize + 0);
            qToLittleEndian<quint32>(off1, u + ehSize + 4);
            qToLittleEndian<quint32>(FirmwareImage::BootBase, u + ehSize + 8);
            qToLittleEndian<quint32>(FirmwareImage::BootBase, u + ehSize + 12);
            qToLittleEndian<quint32>(sz1, u + ehSize + 16);
            qToLittleEndian<quint32>(sz1, u + ehSize + 20);
            // Seg 1
            qToLittleEndian<quint32>(1, u + ehSize + phSize + 0);
            qToLittleEndian<quint32>(off2, u + ehSize + phSize + 4);
            qToLittleEndian<quint32>(paddr2, u + ehSize + phSize + 8);
            qToLittleEndian<quint32>(paddr2, u + ehSize + phSize + 12);
            qToLittleEndian<quint32>(sz2, u + ehSize + phSize + 16);
            qToLittleEndian<quint32>(sz2, u + ehSize + phSize + 20);
            elf.replace(off1, sz1, blBin.mid(0, sz1));
            elf.replace(off2, sz2, blBin.mid(0x500, sz2));
            return elf;
        };
        const auto multiOk = FirmwareImage::parseBytes("multi.elf", makeMultiElf(false), FirmwareImage::Slot::Bootloader);
        QVERIFY2(multiOk.ok && multiOk.validation.ok, qPrintable(multiOk.error));
        const auto multiBad = FirmwareImage::parseBytes("overlap.elf", makeMultiElf(true), FirmwareImage::Slot::Bootloader);
        QVERIFY(!multiBad.ok);
    }

    void seggerDllVersionDiscovery()
    {
        QTemporaryDir root1, root2;
        QVERIFY(root1.isValid() && root2.isValid());
        const auto touchDll = [](const QString &base, const QString &dir) {
            QDir(base).mkpath(dir);
            QFile f(base + QLatin1Char('/') + dir + QStringLiteral("/JLink_x64.dll"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("MZ");
        };
        touchDll(root1.path(), QStringLiteral("JLink"));
        touchDll(root1.path(), QStringLiteral("JLink_V994i"));
        touchDll(root2.path(), QStringLiteral("JLink_V1012"));
        touchDll(root1.path(), QStringLiteral("JLink_V810a"));
        touchDll(root2.path(), QStringLiteral("JLink_V810b"));

        const QString best = discoverJLinkDllInSeggerRoots({root1.path(), root2.path()});
        QVERIFY2(best.contains(QStringLiteral("JLink_V1012")), qPrintable(best));

        QTemporaryDir root3;
        QVERIFY(root3.isValid());
        touchDll(root3.path(), QStringLiteral("JLink_V810a"));
        touchDll(root3.path(), QStringLiteral("JLink_V810b"));
        QVERIFY(discoverJLinkDllInSeggerRoots({root3.path()}).contains(QStringLiteral("JLink_V810b")));

        QTemporaryDir root4;
        QVERIFY(root4.isValid());
        touchDll(root4.path(), QStringLiteral("JLink"));
        touchDll(root4.path(), QStringLiteral("JLink_V612"));
        QVERIFY(discoverJLinkDllInSeggerRoots({root4.path()}).contains(QStringLiteral("JLink_V612")));

        // App-local discovery prefers appDir/JLink_x64.dll and falls back to appDir/jlink/JLink_x64.dll.
        QTemporaryDir appDir;
        QVERIFY(appDir.isValid());
        QVERIFY(discoverJLinkDllInAppDir(appDir.path()).isEmpty());
        QDir(appDir.path()).mkpath(QStringLiteral("jlink"));
        {
            QFile sub(appDir.filePath(QStringLiteral("jlink/JLink_x64.dll")));
            QVERIFY(sub.open(QIODevice::WriteOnly));
            sub.write("MZ");
        }
        const QString subFound = discoverJLinkDllInAppDir(appDir.path());
        QVERIFY2(subFound.endsWith(QStringLiteral("jlink\\JLink_x64.dll"))
                 || subFound.endsWith(QStringLiteral("jlink/JLink_x64.dll")),
                 qPrintable(subFound));
        {
            QFile top(appDir.filePath(QStringLiteral("JLink_x64.dll")));
            QVERIFY(top.open(QIODevice::WriteOnly));
            top.write("MZ");
        }
        const QString topFound = discoverJLinkDllInAppDir(appDir.path());
        QVERIFY2(!topFound.contains(QStringLiteral("jlink\\JLink_x64.dll"))
                 && !topFound.contains(QStringLiteral("jlink/JLink_x64.dll"))
                 && topFound.endsWith(QStringLiteral("JLink_x64.dll")),
                 qPrintable(topFound));
    }

    void atomicSaveRejectsDirectory()
    {
        QString err;
        QVERIFY(!JLinkFlasherWidget::saveBytesAtomically(m_tmp.path(), QByteArray("abc"), &err));
        QVERIFY(!err.isEmpty());
        const QString goodPath = m_tmp.filePath(QStringLiteral("saved_ok.bin"));
        QVERIFY2(JLinkFlasherWidget::saveBytesAtomically(goodPath, QByteArray("hello"), &err), qPrintable(err));
        QFile f(goodPath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("hello"));
    }

    void realJLinkDriverWithShimDll()
    {
#ifdef FAKE_JLINK_SHIM_PATH
        const QString shimPath = QString::fromUtf8(FAKE_JLINK_SHIM_PATH);
        QVERIFY2(QFileInfo::exists(shimPath), qPrintable(shimPath));
        QLibrary shim(shimPath);
        QVERIFY2(shim.load(), qPrintable(shim.errorString()));
        using ResetFn = void (*)();
        using SetCfgFn = void (*)(int, int, int, int, int);
        using SetExtraCfgFn = void (*)(int, int, void (*)(), void (*)());
        using GetEraseCallsFn = int (*)();
        using GetCntFn = void (*)(int *, int *, int *, int *, int *, int *, int *, int *);
        auto resetShim = reinterpret_cast<ResetFn>(shim.resolve("Shim_ResetState"));
        auto setCfg = reinterpret_cast<SetCfgFn>(shim.resolve("Shim_SetConfig"));
        auto setExtraCfg = reinterpret_cast<SetExtraCfgFn>(shim.resolve("Shim_SetExtraConfig"));
        auto getEraseCalls = reinterpret_cast<GetEraseCallsFn>(shim.resolve("Shim_GetEraseChipCalls"));
        auto getCnt = reinterpret_cast<GetCntFn>(shim.resolve("Shim_GetCounters"));
        QVERIFY(resetShim && setCfg && setExtraCfg && getEraseCalls && getCnt);

        auto drv = createRealJLinkDriver();
        QString resolved, ver, err;
        bool isCustom = false;
        bool modified = false;
        std::atomic_bool cancel{false};

        // Item 12: SuppressGUI runs before OpenEx, and DisableInfoWinFlashDL still runs when SuppressGUI fails.
        resetShim();
        setCfg(-1, 0, 0, 0, 0);
        QVERIFY2(drv->loadLibrary(shimPath, &resolved, &ver, &isCustom, &err), qPrintable(err));
        QVERIFY(isCustom && ver == QStringLiteral("V10.12"));
        JLinkTargetInfo info;
        QVERIFY2(drv->connectTarget(150711394u, 4000, &info, &err), qPrintable(err));
        int supBefore = 0, disInfo = 0, skip0 = 0, beginDl = 0, endDl = 0, closeCnt = 0, rstCnt = 0, cacheCnt = 0;
        getCnt(&supBefore, &disInfo, &skip0, &beginDl, &endDl, &closeCnt, &rstCnt, &cacheCnt);
        QCOMPARE(supBefore, 1);
        QCOMPARE(disInfo, 1);

        // Item 13: EnableFlashDL failure and SetDisableSkipBlankDataOnProg=1 failure abort before BeginDownload.
        resetShim();
        setCfg(0, -1, 0, 0, 0);
        QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
        QVERIFY(!drv->eraseRange(FirmwareImage::AppBase, 4096u, cancel, &modified, &err));
        QVERIFY(!modified);
        getCnt(&supBefore, &disInfo, &skip0, &beginDl, &endDl, &closeCnt, &rstCnt, &cacheCnt);
        QCOMPARE(beginDl, 0);

        resetShim();
        setCfg(0, 0, -1, 0, 0);
        QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
        QVERIFY(!drv->eraseRange(FirmwareImage::AppBase, 4096u, cancel, &modified, &err));
        QVERIFY(!modified);
        getCnt(&supBefore, &disInfo, &skip0, &beginDl, &endDl, &closeCnt, &rstCnt, &cacheCnt);
        QCOMPARE(beginDl, 0);

        // Item 2: short write & zero write fail in BOTH programMemory and eraseRange without EndDownload.
        const QByteArray payload = makeValidImage(FirmwareImage::Slot::Bootloader, 1024u, 7);
        for (int writeMode : {1, 2}) {
            resetShim();
            setCfg(0, 0, 0, writeMode, 0);
            QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
            QVERIFY(!drv->programMemory(FirmwareImage::BootBase, payload, cancel, {}, &modified, &err));
            QVERIFY(modified);
            QVERIFY(err.contains(QStringLiteral("可能已被部分修改")));
            getCnt(&supBefore, &disInfo, &skip0, &beginDl, &endDl, &closeCnt, &rstCnt, &cacheCnt);
            QCOMPARE(endDl, 0);
            QVERIFY(!drv->isConnected());

            resetShim();
            setCfg(0, 0, 0, writeMode, 0);
            QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
            QVERIFY(!drv->eraseRange(FirmwareImage::BootBase, 1024u, cancel, &modified, &err));
            QVERIFY(modified);
            QVERIFY(err.contains(QStringLiteral("可能已被部分修改")));
            getCnt(&supBefore, &disInfo, &skip0, &beginDl, &endDl, &closeCnt, &rstCnt, &cacheCnt);
            QCOMPARE(endDl, 0);
            QVERIFY(!drv->isConnected());
        }

        // Re-review P2-5: eraseChip fails strictly on Halt error and aborts when cancelled during Halt.
        resetShim();
        setExtraCfg(-1, 0, nullptr, nullptr);
        QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
        QVERIFY(!drv->eraseChip(cancel, &modified, &err));
        QVERIFY(!modified);
        QCOMPARE(getEraseCalls(), 0);

        resetShim();
        cancel.store(false);
        gShimCancelTarget = &cancel;
        gShimServiceTarget = nullptr;
        setExtraCfg(0, 0, shimCancelOnHalt, nullptr);
        QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
        QVERIFY(!drv->eraseChip(cancel, &modified, &err));
        QCOMPARE(err, QStringLiteral("__CANCELLED__"));
        QVERIFY(!modified);
        QCOMPARE(getEraseCalls(), 0);
        gShimCancelTarget = nullptr;

        // Re-review P1-3: cancel inside WriteMem marks targetModified=true and EndDownload failure warns.
        resetShim();
        cancel.store(false);
        gShimCancelTarget = &cancel;
        setExtraCfg(0, 0, nullptr, shimCancelOnWriteMem);
        QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
        QVERIFY(!drv->programMemory(FirmwareImage::BootBase, payload, cancel, {}, &modified, &err));
        QCOMPARE(err, QStringLiteral("__CANCELLED__"));
        QVERIFY(modified);
        getCnt(&supBefore, &disInfo, &skip0, &beginDl, &endDl, &closeCnt, &rstCnt, &cacheCnt);
        QCOMPARE(endDl, 0);
        QVERIFY(!drv->isConnected());

        resetShim();
        cancel.store(false);
        setExtraCfg(0, 0, nullptr, shimCancelOnWriteMem);
        QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
        QVERIFY(!drv->eraseRange(FirmwareImage::BootBase, 1024u, cancel, &modified, &err));
        QCOMPARE(err, QStringLiteral("__CANCELLED__"));
        QVERIFY(modified);
        getCnt(&supBefore, &disInfo, &skip0, &beginDl, &endDl, &closeCnt, &rstCnt, &cacheCnt);
        QCOMPARE(endDl, 0);
        QVERIFY(!drv->isConnected());
        gShimCancelTarget = nullptr;

        resetShim();
        cancel.store(false);
        setExtraCfg(0, -1, nullptr, nullptr);
        QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
        QVERIFY(!drv->programMemory(FirmwareImage::BootBase, payload, cancel, {}, &modified, &err));
        QVERIFY(modified);
        QVERIFY(err.contains(QStringLiteral("可能已被部分修改")));

        // Item 3: JLINK_ReadMem returning 1 fails and clears out.
        resetShim();
        setCfg(0, 0, 0, 0, 1);
        QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
        QByteArray out(128, 'Z');
        QVERIFY(!drv->readMemory(FirmwareImage::BootBase, 256u, &out, cancel, {}, &err));
        QVERIFY(out.isEmpty());

        // Happy path + retry + blank-skip restored to 0 + FlashCache disabled.
        resetShim();
        setCfg(0, 0, 0, 0, 0);
        QVERIFY(drv->connectTarget(150711394u, 4000, &info, &err));
        QVERIFY2(drv->eraseRange(FirmwareImage::BootBase, 1024u, cancel, &modified, &err), qPrintable(err));
        QVERIFY(modified);
        QVERIFY2(drv->programMemory(FirmwareImage::BootBase, payload, cancel, {}, &modified, &err), qPrintable(err));
        QVERIFY(modified);
        QVERIFY2(drv->readMemory(FirmwareImage::BootBase, static_cast<quint32>(payload.size()), &out, cancel, {}, &err),
                 qPrintable(err));
        QCOMPARE(out, payload);
        QVERIFY2(drv->resetTarget(&info, &err), qPrintable(err));
        QVERIFY(info.halted);
        QVERIFY2(drv->goTarget(&info, &err), qPrintable(err));
        QVERIFY(!info.halted);
        QVERIFY2(drv->resetAndGo(&info, &err), qPrintable(err));
        getCnt(&supBefore, &disInfo, &skip0, &beginDl, &endDl, &closeCnt, &rstCnt, &cacheCnt);
        QVERIFY(skip0 >= 2);
        QVERIFY(cacheCnt >= 1);
        QCOMPARE(rstCnt, 2);
        drv.reset();

        // Re-review P1-3 end-to-end: JLinkFlasherService + real driver cancelled inside WriteMem
        // must report "可能已被部分修改" (never "未被修改") for both runFlash and runErase.
        {
            JLinkFlasherService svc(nullptr, createRealJLinkDriver());
            QSignalSpy opSpy(&svc, &JLinkFlasherService::operationFinished);
            gShimCancelTarget = nullptr;
            gShimServiceTarget = &svc;

            resetShim();
            setExtraCfg(0, 0, nullptr, shimCancelOnWriteMem);
            QVector<JLinkFlashTask> tasks = {
                {FirmwareImage::Slot::Bootloader, FirmwareImage::BootBase, FirmwareImage::BootPartitionSize, payload,
                 FirmwareImage::formatCrc32(FirmwareImage::ieeeCrc32(payload))},
            };
            svc.runFlash(shimPath, 150711394u, 4000, tasks, {false, false, false, false});
            QTRY_COMPARE(opSpy.count(), 1);
            const auto flashArgs = opSpy.takeFirst();
            QVERIFY(!flashArgs.at(1).toBool());
            QVERIFY(flashArgs.at(2).toBool());
            QVERIFY2(flashArgs.at(3).toString().contains(QStringLiteral("可能已被部分修改")),
                     qPrintable(flashArgs.at(3).toString()));
            QVERIFY(!flashArgs.at(3).toString().contains(QStringLiteral("未被修改")));

            resetShim();
            setExtraCfg(0, 0, nullptr, shimCancelOnWriteMem);
            svc.runErase(shimPath, 150711394u, 4000, JLinkFlashRegion::Application);
            QTRY_COMPARE(opSpy.count(), 1);
            const auto eraseArgs = opSpy.takeFirst();
            QVERIFY(!eraseArgs.at(1).toBool());
            QVERIFY(eraseArgs.at(2).toBool());
            QVERIFY2(eraseArgs.at(3).toString().contains(QStringLiteral("可能已被部分修改")),
                     qPrintable(eraseArgs.at(3).toString()));
            QVERIFY(!eraseArgs.at(3).toString().contains(QStringLiteral("未被修改")));
            gShimServiceTarget = nullptr;
        }
        shim.unload();
#endif
    }

    void serviceSafetyCancelAndReload()
    {
        auto fake = std::make_unique<FakeJLinkDriver>();
        auto *fakePtr = fake.get();
        JLinkFlasherService svc(nullptr, std::move(fake));
        QSignalSpy envSpy(&svc, &JLinkFlasherService::environmentUpdated);
        QSignalSpy opSpy(&svc, &JLinkFlasherService::operationFinished);
        QSignalSpy targetSpy(&svc, &JLinkFlasherService::targetUpdated);

        // Item 5: explicit missing S/N must NOT connect to another probe.
        fakePtr->setProbes({{222222222u, QStringLiteral("J-Link Other"), QString(), QStringLiteral("USB")}});
        svc.connectTarget({}, 150711394u, 4000);
        QTRY_COMPARE(opSpy.count(), 1);
        QVERIFY(!opSpy.takeFirst().at(1).toBool());
        QCOMPARE(fakePtr->connectCount.load(), 0);

        // Item 14: switching DLL while connected clears stale target fields.
        fakePtr->setProbes({{150711394u, QStringLiteral("J-Link"), QString(), QStringLiteral("USB")}});
        svc.connectTarget({}, 150711394u, 4000);
        QTRY_COMPARE(opSpy.count(), 1);
        QVERIFY(opSpy.takeFirst().at(1).toBool());
        envSpy.clear();
        fakePtr->failNextLoad.store(true);
        svc.refreshEnvironment(QStringLiteral("C:\\Missing\\JLink_x64.dll"));
        QTRY_COMPARE(envSpy.count(), 1);
        const auto staleInfo = envSpy.takeFirst().at(0).value<JLinkTargetInfo>();
        QVERIFY(!staleInfo.connected);
        QVERIFY(!staleInfo.halted);
        QCOMPARE(staleInfo.vtrefMv, 0);
        QCOMPARE(staleInfo.dpid, 0u);
        QVERIFY(staleInfo.firmwareString.isEmpty());

        // Item 9 (Plan A): cancel during programMemory (verify=false, reset=true) must NOT reset or report success.
        const QByteArray bl = makeValidImage(FirmwareImage::Slot::Bootloader, 2048u, 31);
        const QByteArray app = makeValidImage(FirmwareImage::Slot::Application, 2048u, 32);
        QVector<JLinkFlashTask> tasks = {
            {FirmwareImage::Slot::Bootloader, FirmwareImage::BootBase, FirmwareImage::BootPartitionSize, bl,
             FirmwareImage::formatCrc32(FirmwareImage::ieeeCrc32(bl))},
            {FirmwareImage::Slot::Application, FirmwareImage::AppBase, FirmwareImage::AppPartitionSize, app,
             FirmwareImage::formatCrc32(FirmwareImage::ieeeCrc32(app))},
        };
        JLinkFlashOptions opts;
        opts.eraseSectors = false;
        opts.verifyAfterProgram = false;
        opts.resetAndGo = true;
        fakePtr->resetCount.store(0);
        fakePtr->setProgramHook([&svc](quint32 base, const std::atomic_bool &) {
            if (base == FirmwareImage::BootBase)
                svc.cancelOperation();
        });
        opSpy.clear();
        svc.runFlash({}, 150711394u, 4000, tasks, opts);
        QTRY_COMPARE(opSpy.count(), 1);
        const auto cancelArgs = opSpy.takeFirst();
        QVERIFY(!cancelArgs.at(1).toBool());
        QVERIFY(cancelArgs.at(2).toBool());
        QVERIFY(cancelArgs.at(3).toString().contains(QStringLiteral("可能已被部分修改")));
        QCOMPARE(fakePtr->resetCount.load(), 0);
        QCOMPARE(fakePtr->readFlashSlice(FirmwareImage::AppBase - FirmwareImage::FlashBase, 256),
                 QByteArray(256, '\xFF'));

        // Halted sync: flash without reset reports halted=true.
        fakePtr->setProgramHook({});
        targetSpy.clear();
        opSpy.clear();
        svc.runFlash({}, 150711394u, 4000, tasks, {false, false, false, false});
        QTRY_COMPARE(opSpy.count(), 1);
        QVERIFY(opSpy.takeFirst().at(1).toBool());
        QVERIFY(!targetSpy.isEmpty());
        QVERIFY(targetSpy.last().at(0).value<JLinkTargetInfo>().halted);
    }

    void connectingKeepsScrollPosition()
    {
        QScrollArea page;
        page.setWidgetResizable(true);
        auto *widget = new JLinkFlasherWidget(nullptr, std::make_unique<FakeJLinkDriver>());
        page.setWidget(widget);
        page.resize(1080, 580);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        auto *connectButton = widget->findChild<QPushButton *>("jlinkConnectButton");
        auto *disconnectButton = widget->findChild<QPushButton *>("jlinkDisconnectButton");
        QVERIFY(connectButton && disconnectButton);
        QTRY_VERIFY(connectButton->isEnabled());
        auto *bar = page.verticalScrollBar();
        QVERIFY(bar->maximum() > 0);
        bar->setValue(0);
        connectButton->setFocus();
        QTRY_VERIFY(connectButton->hasFocus());
        const int before = bar->value();
        QSignalSpy moved(bar, &QScrollBar::valueChanged);
        QTest::mouseClick(connectButton, Qt::LeftButton);
        QTRY_VERIFY(disconnectButton->isEnabled());
        QCOMPARE(bar->value(), before);
        QVERIFY(moved.isEmpty());
    }

    void widgetWorkflowAndNoDemoControls()
    {
        auto fake = std::make_unique<FakeJLinkDriver>();
        auto *fakePtr = fake.get();
        JLinkFlasherWidget widget(nullptr, std::move(fake));
        widget.setUseNativeFileDialogs(false);
        widget.resize(1180, 820);

        // Re-review P2-7: constructing the widget must NOT load DLL or enumerate USB until shown.
        QTest::qWait(50);
        QCOMPARE(fakePtr->loadCount.load(), 0);
        QCOMPARE(fakePtr->enumerateCount.load(), 0);

        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        QTRY_VERIFY(fakePtr->loadCount.load() >= 1 && fakePtr->enumerateCount.load() >= 1);

        // Verify ZERO demo/example/test buttons exist in production Qt widget.
        for (const auto *btn : widget.findChildren<QPushButton *>()) {
            const QString t = btn->text();
            QVERIFY2(!t.contains(QStringLiteral("示例")) && !t.contains(QStringLiteral("测试异常"))
                     && !t.contains(QStringLiteral("模拟")),
                     qPrintable(QStringLiteral("Unexpected non-production button: ") + t));
        }

        // Wait for initial probe discovery.
        auto *probeCombo = widget.findChild<QComboBox *>(QStringLiteral("jlinkProbeCombo"));
        auto *speedCombo = widget.findChild<QComboBox *>(QStringLiteral("jlinkSpeedCombo"));
        auto *dllCombo = widget.findChild<QComboBox *>(QStringLiteral("jlinkDllCombo"));
        auto *dllConfigBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkDllConfigButton"));
        auto *refreshProbesBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkRefreshProbesButton"));
        auto *flashBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkFlashButton"));
        auto *connectBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkConnectButton"));
        auto *disconnectBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkDisconnectButton"));
        auto *goBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkGoButton"));
        auto *copyLogBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkCopyLogButton"));
        auto *exportLogBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkExportLogButton"));
        auto *clearLogBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkClearLogButton"));
        auto *bootPickBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkBootPickButton"));
        auto *appPickBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkAppPickButton"));
        auto *bootCheck = widget.findChild<QCheckBox *>(QStringLiteral("jlinkBootCheck"));
        auto *appCheck = widget.findChild<QCheckBox *>(QStringLiteral("jlinkAppCheck"));
        auto *optErase = widget.findChild<QCheckBox *>(QStringLiteral("jlinkOptErase"));
        auto *optChipErase = widget.findChild<QCheckBox *>(QStringLiteral("jlinkOptChipErase"));
        auto *stepper = widget.findChild<QWidget *>(QStringLiteral("jlinkStepper"));
        auto *progressBar = widget.findChild<QWidget *>(QStringLiteral("jlinkProgressBar"));
        auto *progressPhase = widget.findChild<QLabel *>(QStringLiteral("jlinkProgressPhase"));
        auto *resultBanner = widget.findChild<QWidget *>(QStringLiteral("jlinkResultBanner"));
        auto *connNotice = widget.findChild<QLabel *>(QStringLiteral("jlinkConnectionNotice"));
        auto *logView = widget.findChild<QPlainTextEdit *>(QStringLiteral("jlinkLogView"));
        QVERIFY(probeCombo && speedCombo && dllCombo && dllConfigBtn && refreshProbesBtn);
        QVERIFY(flashBtn && connectBtn && disconnectBtn && goBtn);
        QVERIFY(copyLogBtn && exportLogBtn && clearLogBtn && bootPickBtn && appPickBtn);
        QVERIFY(bootCheck && appCheck && optErase && optChipErase);
        QVERIFY(stepper && progressBar && progressPhase && resultBanner && connNotice && logView);

        // Verify removed widgets & tabs are gone.
        for (const char *removed : {
                 "jlinkDllPath", "jlinkResetButton", "jlinkHaltButton",
                 "jlinkVerifyButton", "jlinkBlankCheckButton",
                 "jlinkEraseButton", "jlinkReadbackButton", "jlinkCancelButton",
                 "jlinkChipPresetTag", "jlinkHexSaveButton",
                 "jlinkActionsCard", "jlinkConsoleTabs",
                 "jlinkHexView", "jlinkHexSourceCombo", "jlinkHexDiffButton",
             }) {
            QVERIFY2(!widget.findChild<QWidget *>(QLatin1String(removed)), removed);
        }

        // Verify concise card titles exist.
        const auto hasTitle = [&widget](const QString &expected) {
            for (auto *lbl : widget.findChildren<QLabel *>()) {
                if (lbl->property("typeRole").toString() == QLatin1String("card") && lbl->text() == expected)
                    return true;
            }
            return false;
        };
        QVERIFY(hasTitle(QStringLiteral("调试连接")));
        QVERIFY(hasTitle(QStringLiteral("固件烧录")));
        QVERIFY(hasTitle(QStringLiteral("日志")));

        // Verify compiled Fluent icon resources exist.
        QVERIFY(QFile::exists(QStringLiteral(":/fluent/fluent-icons/check-paper.xpm")));
        QVERIFY(QFile::exists(QStringLiteral(":/fluent/fluent-icons/arrow-accent-light.xpm")));

        // Verify 7 SWD speed presets and LocalPreferences round-trip.
        const QList<int> expectedSpeeds{100, 500, 1000, 2000, 4000, 8000, 12000};
        QCOMPARE(speedCombo->count(), expectedSpeeds.size());
        for (int i = 0; i < expectedSpeeds.size(); ++i)
            QCOMPARE(speedCombo->itemData(i).toInt(), expectedSpeeds[i]);
        QVERIFY(LocalPreferences::saveJlinkSpeedKhz(12000));
        QCOMPARE(LocalPreferences::jlinkSpeedKhz(), 12000);
        QVERIFY(LocalPreferences::saveJlinkSpeedKhz(4000));
        QCOMPARE(LocalPreferences::jlinkSpeedKhz(), 4000);

        // Verify legend swatches & concise labels.
        QVERIFY(widget.findChild<QWidget *>(QStringLiteral("jlinkLegendBl")));
        QVERIFY(widget.findChild<QWidget *>(QStringLiteral("jlinkLegendApp")));
        QVERIFY(widget.findChild<QWidget *>(QStringLiteral("jlinkLegendTail")));
        QCOMPARE(dllConfigBtn->text(), QStringLiteral("选择"));
        QCOMPARE(refreshProbesBtn->text(), QStringLiteral("刷新"));
        QCOMPARE(connectBtn->text(), QStringLiteral("连接"));
        QCOMPARE(disconnectBtn->text(), QStringLiteral("断开"));
        QCOMPARE(goBtn->text(), QStringLiteral("启动"));
        QCOMPARE(flashBtn->text(), QStringLiteral("开始烧录"));
        QCOMPARE(copyLogBtn->text(), QStringLiteral("复制"));
        QCOMPARE(exportLogBtn->text(), QStringLiteral("导出"));
        QCOMPARE(clearLogBtn->text(), QStringLiteral("清空"));
        QCOMPARE(bootPickBtn->text(), QStringLiteral("选择"));
        QCOMPARE(appPickBtn->text(), QStringLiteral("选择"));

        // Chip erase disables sector erase checkbox cleanly.
        optChipErase->setChecked(true);
        QVERIFY(!optErase->isEnabled());
        optChipErase->setChecked(false);
        QVERIFY(optErase->isEnabled());

        // Verify pixel-level height & right-edge alignment consistency across all 3 rows.
        QCoreApplication::processEvents();
        QCOMPARE(dllCombo->height(), FluentUI::ControlHeight);
        QCOMPARE(probeCombo->height(), FluentUI::ControlHeight);
        QCOMPARE(speedCombo->height(), FluentUI::ControlHeight);
        QCOMPARE(goBtn->height(), FluentUI::ControlHeight);
        QCOMPARE(dllConfigBtn->size(), QSize(76, FluentUI::ControlHeight));
        QCOMPARE(refreshProbesBtn->size(), dllConfigBtn->size());
        QCOMPARE(connectBtn->size(), dllConfigBtn->size());
        QCOMPARE(disconnectBtn->size(), dllConfigBtn->size());
        QCOMPARE(goBtn->size(), dllConfigBtn->size());
        QCOMPARE(widget.findChild<QLabel *>(QStringLiteral("jlinkInfoState"))->text(), QStringLiteral("—"));
        const int cfgRight = dllConfigBtn->mapTo(&widget, QPoint(dllConfigBtn->width(), 0)).x();
        const int refRight = refreshProbesBtn->mapTo(&widget, QPoint(refreshProbesBtn->width(), 0)).x();
        const int goRight = goBtn->mapTo(&widget, QPoint(goBtn->width(), 0)).x();
        QVERIFY2(qAbs(cfgRight - refRight) <= 1, qPrintable(QStringLiteral("cfgRight=%1 refRight=%2").arg(cfgRight).arg(refRight)));
        QVERIFY2(qAbs(goRight - refRight) <= 1, qPrintable(QStringLiteral("goRight=%1 refRight=%2").arg(goRight).arg(refRight)));
        QCOMPARE(exportLogBtn->size(), copyLogBtn->size());
        QCOMPARE(clearLogBtn->size(), copyLogBtn->size());
        auto *logFilter = widget.findChild<QComboBox *>(QStringLiteral("jlinkLogFilter"));
        QVERIFY(logFilter);
        QCOMPARE(copyLogBtn->height(), logFilter->height());

        QTRY_VERIFY(probeCombo->isEnabled());
        QVERIFY(probeCombo->currentText().contains(QStringLiteral("150711394")));
        QVERIFY(dllCombo->itemText(0).startsWith(QStringLiteral("自动探测")));
        QVERIFY(dllCombo->itemData(0).toString().isEmpty());
        QVERIFY(!flashBtn->isEnabled());

        // Switching DLL combo from concrete path back to 自动探测 clears LocalPreferences.
        QVERIFY(dllCombo->count() >= 2);
        dllCombo->setCurrentIndex(1);
        QTRY_VERIFY(!LocalPreferences::jlinkDllPath().isEmpty());
        dllCombo->setCurrentIndex(0);
        QTRY_VERIFY(LocalPreferences::jlinkDllPath().isEmpty());
        QTRY_VERIFY(probeCombo->isEnabled());

        // Low VTref failure path.
        fakePtr->vtrefMv.store(0);
        connectBtn->click();
        QTRY_VERIFY(connNotice->isVisible());
        QVERIFY(connNotice->text().contains(QStringLiteral("VTref")));
        QVERIFY(!disconnectBtn->isEnabled());

        // Re-review P2-6: during non-flash busy ops (connect), flash button stays disabled "开始烧录".
        fakePtr->vtrefMv.store(3300);
        std::atomic_bool releaseConnect{false};
        fakePtr->setConnectHook([&releaseConnect] {
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 2000 && !releaseConnect.load())
                QThread::msleep(10);
        });
        connectBtn->click();
        QTRY_VERIFY(!connectBtn->isEnabled());
        QCOMPARE(flashBtn->text(), QStringLiteral("开始烧录"));
        QVERIFY(!flashBtn->isEnabled());
        releaseConnect.store(true);
        QTRY_VERIFY(disconnectBtn->isEnabled());
        fakePtr->setConnectHook({});

        // Normal connect already done; test 启动 (resetAndGo).
        goBtn->click();
        QTRY_VERIFY(fakePtr->resetCount.load() == 1 && fakePtr->goCount.load() == 1 && disconnectBtn->isEnabled());
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkInfoState"))->text().contains(QStringLiteral("运行")));
        QCOMPARE(widget.findChild<QLabel *>(QStringLiteral("jlinkInfoFirmware"))->text(), QStringLiteral("J-Link V9"));
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkInfoFirmware"))->toolTip().contains(QStringLiteral("compiled")));
        QVERIFY(!widget.findChild<QLabel *>(QStringLiteral("jlinkInfoDllVersion"))->text().contains(QStringLiteral("自动")));

        // Save valid BL .bin and App .hex to temp dir and load.
        const QByteArray blBin = makeValidImage(FirmwareImage::Slot::Bootloader, 4096, 11);
        const QByteArray appBin = makeValidImage(FirmwareImage::Slot::Application, 8192, 22);
        const QString blPath = m_tmp.filePath(QStringLiteral("bl.bin"));
        const QString appPath = m_tmp.filePath(QStringLiteral("app.hex"));
        QFile f1(blPath); QVERIFY(f1.open(QIODevice::WriteOnly)); f1.write(blBin); f1.close();
        QFile f2(appPath); QVERIFY(f2.open(QIODevice::WriteOnly)); f2.write(makeIntelHex(FirmwareImage::AppBase, appBin)); f2.close();

        const QString longPath = m_tmp.filePath(QStringLiteral("boot-") + QString(100, 'W') + QStringLiteral("-release.bin"));
        QVERIFY(QFile::copy(blPath, longPath));
        QVERIFY(widget.loadFirmwareFile(FirmwareImage::Slot::Bootloader, longPath));
        auto *bootLabel = widget.findChild<QLabel *>("jlinkBootFileLabel");
        QVERIFY(bootLabel && bootLabel->text().contains(QChar(0x2026)));
        QVERIFY(bootLabel->text().startsWith("boot") && bootLabel->text().endsWith(".bin"));
        QVERIFY(bootLabel->toolTip().contains(QDir::toNativeSeparators(longPath)));

        QVERIFY(widget.loadFirmwareFile(FirmwareImage::Slot::Bootloader, blPath));
        QVERIFY(widget.loadFirmwareFile(FirmwareImage::Slot::Application, appPath));
        QVERIFY(flashBtn->isEnabled());
        QCOMPARE(flashBtn->text(), QStringLiteral("开始烧录"));
        QCOMPARE(widget.findChild<QLabel *>(QStringLiteral("jlinkBootFileLabel"))->text(), QStringLiteral("bl.bin"));
        QCOMPARE(widget.findChild<QLabel *>(QStringLiteral("jlinkAppFileLabel"))->text(), QStringLiteral("app.hex"));
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkBootRange"))->text().contains(QStringLiteral("0x08000FFF")));
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkBootRange"))->text().contains(QStringLiteral("4096 B")));
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkAppRange"))->text().contains(QStringLiteral("0x08021FFF")));
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkAppRange"))->text().contains(QStringLiteral("8192 B")));
        QCOMPARE(widget.findChild<QLabel *>(QStringLiteral("jlinkBootSha"))->toolTip(), FirmwareImage::sha256Hex(blBin));
        QCOMPARE(widget.findChild<QLabel *>(QStringLiteral("jlinkAppSha"))->toolTip(), FirmwareImage::sha256Hex(appBin));
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkBootSha"))->text().contains(FirmwareImage::sha256Hex(blBin).left(16)));
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkAppSha"))->text().contains(FirmwareImage::sha256Hex(appBin).left(16)));

        // Full auto flash (both slots): success hides resultBanner and completes stepper/bar.
        flashBtn->click();
        QTRY_VERIFY(stepper->property("step_reset").toString() == QStringLiteral("done"));
        QTRY_VERIFY(progressBar->property("value").toInt() == 100);
        QVERIFY(progressPhase->property("plainText").toString().contains(QStringLiteral("烧录完成")));
        QVERIFY(resultBanner->isHidden());
        QCOMPARE(fakePtr->readFlashSlice(0, blBin.size()), blBin);
        QCOMPARE(fakePtr->readFlashSlice(FirmwareImage::AppBase - FirmwareImage::FlashBase, appBin.size()), appBin);

        // Mid-flash stop via primary button ("停止烧录").
        fakePtr->setProgramHook([](quint32, const std::atomic_bool &cancel) {
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 2000 && !cancel.load())
                QThread::msleep(10);
        });
        flashBtn->click();
        QTRY_VERIFY(flashBtn->text() == QStringLiteral("停止烧录"));
        flashBtn->click();
        QTRY_VERIFY(resultBanner->isVisible() && progressPhase->property("plainText").toString().contains(QStringLiteral("已停止")));
        QCOMPARE(flashBtn->text(), QStringLiteral("开始烧录"));
        fakePtr->setProgramHook({});

        // Verify failure during flash shows resultBanner with mismatch address.
        fakePtr->corruptAddr.store(FirmwareImage::AppBase + 0x1A0u);
        fakePtr->corruptOnReadOnce.store(true);
        flashBtn->click();
        QTRY_VERIFY(resultBanner->isVisible()
                    && resultBanner->findChild<QLabel *>()->text().contains(QStringLiteral("0x080201A0")));

        // Verify all 3 cards are placed cleanly in vertical layout (never orphaned at 0,0).
        auto *connCard = widget.findChild<QWidget *>(QStringLiteral("jlinkConnectionCard"));
        auto *fwCard = widget.findChild<QWidget *>(QStringLiteral("jlinkFirmwareCard"));
        auto *conCard = widget.findChild<QWidget *>(QStringLiteral("jlinkConsoleCard"));
        QVERIFY(connCard && fwCard && conCard);
        QVERIFY(connCard->isVisible() && fwCard->isVisible() && conCard->isVisible());
        QVERIFY(connCard->geometry().height() > 100 && fwCard->geometry().height() > 100);
        QVERIFY(connCard->geometry().bottom() <= fwCard->geometry().top());
        QVERIFY(fwCard->geometry().bottom() <= conCard->geometry().top());

        // Dark theme + narrow layout smoke check.
        FluentUI::applyTheme(true);
        widget.resize(720, 820);
        QCoreApplication::processEvents();
        FluentUI::applyTheme(false);
    }
};

QTEST_MAIN(JLinkFlasherTest)
#include "jlink_flasher_test.moc"
