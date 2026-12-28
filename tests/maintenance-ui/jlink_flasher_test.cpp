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
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtEndian>
#include <QtTest>

namespace {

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
    QByteArray flash{static_cast<qsizetype>(FirmwareImage::FlashTotalSize), '\xFF'};
    bool dllAvailable = true;
    int vtrefMv = 3300;
    bool corruptOnReadOnce = false;
    quint32 corruptAddr = 0;
    bool connected = false;
    bool halted = false;
    int haltCount = 0;
    int resetCount = 0;
    int chipEraseCount = 0;
    QString lastDllLoaded;
    LogFn log;

    void setLogCallback(LogFn cb) override { log = std::move(cb); }
    QString discoverDefaultDllPath() const override
    {
        return dllAvailable ? QStringLiteral("C:\\Fake\\SEGGER\\JLink_x64.dll") : QString();
    }
    bool loadLibrary(const QString &customPath,
                     QString *resolvedPath,
                     QString *dllVersion,
                     bool *isCustom,
                     QString *error) override
    {
        const bool custom = !customPath.trimmed().isEmpty();
        if (isCustom) *isCustom = custom;
        const QString p = custom ? customPath.trimmed() : discoverDefaultDllPath();
        if (resolvedPath) *resolvedPath = p;
        if (p.isEmpty() || (!custom && !dllAvailable)) {
            if (error) *error = QStringLiteral("未找到 JLink_x64.dll");
            return false;
        }
        lastDllLoaded = p;
        if (dllVersion) *dllVersion = QStringLiteral("V10.12");
        return true;
    }
    bool enumerateProbes(QVector<JLinkProbeInfo> *probes, QString *) override
    {
        if (probes) {
            probes->clear();
            probes->push_back({150711394u, QStringLiteral("J-Link"), QString(), QStringLiteral("USB")});
        }
        return true;
    }
    bool connectTarget(quint32 sn, int speedKhz, JLinkTargetInfo *info, QString *error) override
    {
        if (vtrefMv < 1800) {
            if (error) *error = QStringLiteral("目标板未供电（VTref 0.00 V）");
            return false;
        }
        connected = true;
        halted = true;
        if (info) {
            info->connected = true;
            info->halted = true;
            info->serialNumber = sn;
            info->speedKhz = speedKhz;
            info->vtrefMv = vtrefMv;
            info->dpid = 0x2BA01477u;
            info->firmwareString = QStringLiteral("Fake J-Link V9");
        }
        return true;
    }
    void disconnectTarget() override { connected = false; halted = false; }
    bool isConnected() const override { return connected; }
    bool resetAndGo(JLinkTargetInfo *info, QString *) override
    {
        halted = false;
        resetCount++;
        if (info) info->halted = false;
        return true;
    }
    bool haltCore(JLinkTargetInfo *info, QString *) override
    {
        halted = true;
        haltCount++;
        if (info) info->halted = true;
        return true;
    }
    bool eraseChip(const std::atomic_bool &, QString *) override
    {
        chipEraseCount++;
        flash.fill('\xFF');
        return true;
    }
    bool eraseRange(quint32 base, quint32 length, const std::atomic_bool &, QString *) override
    {
        flash.replace(static_cast<qsizetype>(base - FirmwareImage::FlashBase),
                      static_cast<qsizetype>(length),
                      QByteArray(static_cast<qsizetype>(length), '\xFF'));
        return true;
    }
    bool programMemory(quint32 base, const QByteArray &data, const std::atomic_bool &,
                       ProgressFn progress, QString *) override
    {
        if (progress) progress(50, QStringLiteral("Writing"));
        flash.replace(static_cast<qsizetype>(base - FirmwareImage::FlashBase), data.size(), data);
        if (progress) progress(100, QStringLiteral("Done"));
        return true;
    }
    bool readMemory(quint32 base, quint32 length, QByteArray *out, const std::atomic_bool &,
                    std::function<void(int)> progress, QString *) override
    {
        *out = flash.mid(static_cast<qsizetype>(base - FirmwareImage::FlashBase),
                         static_cast<qsizetype>(length));
        if (corruptOnReadOnce && corruptAddr >= base && corruptAddr < base + length) {
            corruptOnReadOnce = false;
            const qsizetype rel = static_cast<qsizetype>(corruptAddr - base);
            (*out)[rel] = static_cast<char>(static_cast<quint8>((*out)[rel]) ^ 0x55u);
        }
        if (progress) progress(100);
        return true;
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
    }

    void widgetWorkflowAndNoDemoControls()
    {
        auto fake = std::make_unique<FakeJLinkDriver>();
        auto *fakePtr = fake.get();
        JLinkFlasherWidget widget(nullptr, std::move(fake));
        widget.setUseNativeFileDialogs(false);
        widget.resize(1180, 820);
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));

        // Verify ZERO demo/example/test buttons exist in production Qt widget.
        for (const auto *btn : widget.findChildren<QPushButton *>()) {
            const QString t = btn->text();
            QVERIFY2(!t.contains(QStringLiteral("示例")) && !t.contains(QStringLiteral("测试异常"))
                     && !t.contains(QStringLiteral("模拟")),
                     qPrintable(QStringLiteral("Unexpected non-production button: ") + t));
        }

        // Wait for initial probe discovery.
        auto *probeCombo = widget.findChild<QComboBox *>(QStringLiteral("jlinkProbeCombo"));
        auto *flashBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkFlashButton"));
        auto *verifyBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkVerifyButton"));
        auto *connectBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkConnectButton"));
        auto *disconnectBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkDisconnectButton"));
        auto *resetBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkResetButton"));
        auto *haltBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkHaltButton"));
        auto *bootCheck = widget.findChild<QCheckBox *>(QStringLiteral("jlinkBootCheck"));
        auto *appCheck = widget.findChild<QCheckBox *>(QStringLiteral("jlinkAppCheck"));
        auto *resultBanner = widget.findChild<QWidget *>(QStringLiteral("jlinkResultBanner"));
        auto *connNotice = widget.findChild<QLabel *>(QStringLiteral("jlinkConnectionNotice"));
        auto *tabs = widget.findChild<QTabWidget *>(QStringLiteral("jlinkConsoleTabs"));
        auto *hexView = widget.findChild<QPlainTextEdit *>(QStringLiteral("jlinkHexView"));
        QVERIFY(probeCombo && flashBtn && verifyBtn && connectBtn && disconnectBtn && resetBtn && haltBtn);
        QVERIFY(bootCheck && appCheck && resultBanner && connNotice && tabs && hexView);

        QTRY_VERIFY(probeCombo->isEnabled());
        QVERIFY(probeCombo->currentText().contains(QStringLiteral("150711394")));
        QVERIFY(!flashBtn->isEnabled());

        // Low VTref failure path.
        fakePtr->vtrefMv = 0;
        connectBtn->click();
        QTRY_VERIFY(connNotice->isVisible());
        QVERIFY(connNotice->text().contains(QStringLiteral("VTref")));
        QVERIFY(!disconnectBtn->isEnabled());

        // Normal connect, halt, reset, disconnect.
        fakePtr->vtrefMv = 3300;
        connectBtn->click();
        QTRY_VERIFY(disconnectBtn->isEnabled());
        haltBtn->click();
        QTRY_VERIFY(fakePtr->haltCount == 1 && resetBtn->isEnabled());
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkInfoState"))->text().contains(QStringLiteral("暂停")));
        resetBtn->click();
        QTRY_VERIFY(fakePtr->resetCount == 1 && disconnectBtn->isEnabled());
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("jlinkInfoState"))->text().contains(QStringLiteral("运行")));

        // Save valid BL .bin and App .hex to temp dir and load.
        const QByteArray blBin = makeValidImage(FirmwareImage::Slot::Bootloader, 4096, 11);
        const QByteArray appBin = makeValidImage(FirmwareImage::Slot::Application, 8192, 22);
        const QString blPath = m_tmp.filePath(QStringLiteral("bl.bin"));
        const QString appPath = m_tmp.filePath(QStringLiteral("app.hex"));
        QFile f1(blPath); QVERIFY(f1.open(QIODevice::WriteOnly)); f1.write(blBin); f1.close();
        QFile f2(appPath); QVERIFY(f2.open(QIODevice::WriteOnly)); f2.write(makeIntelHex(FirmwareImage::AppBase, appBin)); f2.close();

        QVERIFY(widget.loadFirmwareFile(FirmwareImage::Slot::Bootloader, blPath));
        QVERIFY(widget.loadFirmwareFile(FirmwareImage::Slot::Application, appPath));
        QVERIFY(flashBtn->isEnabled());
        QCOMPARE(flashBtn->text(), QStringLiteral("一键烧录（Bootloader + 应用固件）"));

        appCheck->setChecked(false);
        QCOMPARE(flashBtn->text(), QStringLiteral("一键烧录（仅 Bootloader）"));
        appCheck->setChecked(true);
        QCOMPARE(flashBtn->text(), QStringLiteral("一键烧录（Bootloader + 应用固件）"));

        // Full auto flash (both slots).
        flashBtn->click();
        QTRY_VERIFY(resultBanner->isVisible() && widget.findChild<QLabel *>(QStringLiteral("jlinkStep_reset"))->text().contains(QStringLiteral("✓")));
        QCOMPARE(fakePtr->flash.mid(0, blBin.size()), blBin);
        QCOMPARE(fakePtr->flash.mid(FirmwareImage::AppBase - FirmwareImage::FlashBase, appBin.size()), appBin);

        // Verify failure & jump to mismatch in Hex View.
        fakePtr->corruptOnReadOnce = true;
        fakePtr->corruptAddr = FirmwareImage::AppBase + 0x1A0u;
        verifyBtn->click();
        QTRY_VERIFY(!widget.findChild<QPushButton *>(QStringLiteral("jlinkHexDiffButton"))->isHidden());
        widget.findChild<QPushButton *>(QStringLiteral("jlinkHexDiffButton"))->click();
        QCOMPARE(tabs->currentIndex(), 1);
        QVERIFY(widget.findChild<QPushButton *>(QStringLiteral("jlinkHexDiffButton"))->isVisible());
        QVERIFY(hexView->toPlainText().contains(QStringLiteral("[")));

        // App-only erase leaves Bootloader untouched.
        auto *eraseBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkEraseButton"));
        QTimer::singleShot(30, &widget, [&] {
            if (auto *dlg = widget.findChild<QDialog *>()) {
                if (auto *rb = dlg->findChild<QRadioButton *>(QStringLiteral("jlinkEraseOptApp")))
                    rb->setChecked(true);
                dlg->accept();
            }
        });
        eraseBtn->click();
        QTRY_VERIFY(resultBanner->isVisible()
                    && resultBanner->findChild<QLabel *>()->text().contains(QStringLiteral("擦除完成"))
                    && widget.findChild<QPushButton *>(QStringLiteral("jlinkReadbackButton"))->isEnabled());
        QCOMPARE(fakePtr->flash.mid(FirmwareImage::AppBase - FirmwareImage::FlashBase, 256), QByteArray(256, '\xFF'));
        QCOMPARE(fakePtr->flash.mid(0, blBin.size()), blBin);

        // Readback populates Hex View readback buffer.
        auto *readbackBtn = widget.findChild<QPushButton *>(QStringLiteral("jlinkReadbackButton"));
        QTimer::singleShot(30, &widget, [&] {
            if (auto *dlg = widget.findChild<QDialog *>()) {
                if (auto *rb = dlg->findChild<QRadioButton *>(QStringLiteral("jlinkReadbackOptBl")))
                    rb->setChecked(true);
                dlg->accept();
            }
        });
        readbackBtn->click();
        QTRY_VERIFY(resultBanner->isVisible()
                    && resultBanner->findChild<QLabel *>()->text().contains(QStringLiteral("回读完成"))
                    && widget.findChild<QPushButton *>(QStringLiteral("jlinkHexSaveButton"))->isHidden());
        tabs->setCurrentIndex(1);
        auto *hexSrc = widget.findChild<QComboBox *>(QStringLiteral("jlinkHexSourceCombo"));
        hexSrc->setCurrentIndex(2);
        QTRY_VERIFY(widget.findChild<QPushButton *>(QStringLiteral("jlinkHexSaveButton"))->isVisible());

        // Verify all 4 cards are placed cleanly in vertical layout (never orphaned at 0,0).
        auto *connCard = widget.findChild<QWidget *>(QStringLiteral("jlinkConnectionCard"));
        auto *fwCard = widget.findChild<QWidget *>(QStringLiteral("jlinkFirmwareCard"));
        auto *actCard = widget.findChild<QWidget *>(QStringLiteral("jlinkActionsCard"));
        auto *conCard = widget.findChild<QWidget *>(QStringLiteral("jlinkConsoleCard"));
        QVERIFY(connCard && fwCard && actCard && conCard);
        QVERIFY(connCard->isVisible() && fwCard->isVisible() && actCard->isVisible() && conCard->isVisible());
        QVERIFY(connCard->geometry().height() > 100 && fwCard->geometry().height() > 100);
        QVERIFY(connCard->geometry().bottom() <= fwCard->geometry().top());
        QVERIFY(fwCard->geometry().bottom() <= actCard->geometry().top());
        QVERIFY(actCard->geometry().bottom() <= conCard->geometry().top());

        // Dark theme + narrow layout smoke check.
        FluentUI::applyTheme(true);
        widget.resize(720, 820);
        QCoreApplication::processEvents();
        FluentUI::applyTheme(false);
    }
};

QTEST_MAIN(JLinkFlasherTest)
#include "jlink_flasher_test.moc"
