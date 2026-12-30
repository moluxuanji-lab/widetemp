// SPDX-License-Identifier: GPL-3.0-or-later
#include "tftpclientwidget.h"
#include "tftplogfilepolicy.h"
#include "maintenanceendpoint.h"
#include "../network_settings/readonly_ini_fixture.h"
#include <QDialog>
#include <QListWidget>
#include <QNetworkDatagram>
#include "udp_test_helpers.h"

#include <QComboBox>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QPushButton>
#include <QProgressBar>
#include <QRegularExpression>
#include <QScopeGuard>
#include <stdexcept>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QUdpSocket>
#undef NDEBUG
#include <cassert>

namespace {
struct CurrentDirectoryGuard {
    QString previous = QDir::currentPath();
    ~CurrentDirectoryGuard() { QDir::setCurrent(previous); }
};

QByteArray take(QUdpSocket &socket, quint16 *port = nullptr)
{
    QByteArray bytes(qsizetype(socket.pendingDatagramSize()), '\0');
    return socket.readDatagram(bytes.data(), bytes.size(), nullptr, port) == bytes.size()
        ? bytes : QByteArray();
}

quint32 crc32(const QByteArray &data)
{
    quint32 crc = 0xFFFFFFFFU;
    for (const char ch : data) {
        crc ^= static_cast<quint8>(ch);
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

void setLe16(QByteArray &bytes, int offset, quint16 value)
{
    bytes[offset] = static_cast<char>(value);
    bytes[offset + 1] = static_cast<char>(value >> 8);
}

void setLe32(QByteArray &bytes, int offset, quint32 value)
{
    bytes[offset] = static_cast<char>(value);
    bytes[offset + 1] = static_cast<char>(value >> 8);
    bytes[offset + 2] = static_cast<char>(value >> 16);
    bytes[offset + 3] = static_cast<char>(value >> 24);
}

QByteArray validRbl(const QByteArray &payload, quint32 rawSize = 0)
{
    QByteArray header(96, '\0');
    header.replace(0, 4, QByteArray("RBL\0", 4));
    setLe16(header, 4, 0x0200);
    setLe16(header, 6, 0x0001);
    setLe32(header, 8, 1700000000U);
    header.replace(12, 3, QByteArray("app"));
    const QByteArray product("00010000000020250428");
    header.replace(52, product.size(), product);
    setLe32(header, 76, crc32(payload));
    setLe32(header, 80, crc32(payload));
    setLe32(header, 84, rawSize ? rawSize : static_cast<quint32>(payload.size()));
    setLe32(header, 88, static_cast<quint32>(payload.size()));
    setLe32(header, 92, crc32(header.left(92)));
    return header + payload;
}

void refreshLe16(QByteArray &bytes, int offset, quint16 value)
{
    setLe16(bytes, offset, value);
    setLe32(bytes, 92, crc32(bytes.left(92)));
}

void refreshLe32(QByteArray &bytes, int offset, quint32 value)
{
    setLe32(bytes, offset, value);
    setLe32(bytes, 92, crc32(bytes.left(92)));
}
}

class TransferWidgetTest : public QObject {
    Q_OBJECT
private slots:
    void logFilePolicyRejectsUnsafeNamesAndPaths()
    {
        for (const auto &name : {QStringLiteral("data.log"), QStringLiteral("A-1_2.TXT"),
                                 QStringLiteral("widetemp-20261228.log")})
            QVERIFY2(TftpLogFilePolicy::isSafeName(name), qPrintable(name));
        for (const auto &name : {QString(), QStringLiteral(" data.log"),
                                 QStringLiteral("data.log "), QStringLiteral("../data.log"),
                                 QStringLiteral("a/b.log"), QStringLiteral("a\\b.log"),
                                 QStringLiteral("a..b.log"), QStringLiteral("a:b.log"),
                                 QStringLiteral("a\nb.log"), QStringLiteral(".log"),
                                 QStringLiteral("data.csv"), QStringLiteral("data.1.log"),
                                 QStringLiteral("CON.log"), QStringLiteral("nul.TXT"),
                                 QStringLiteral("COM1.log"), QStringLiteral("LPT9.txt")})
            QVERIFY2(!TftpLogFilePolicy::isSafeName(name), qPrintable(name));

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString expected = QDir::cleanPath(temp.filePath("data.log"));
        QCOMPARE(TftpLogFilePolicy::directChildPath(temp.path(), QStringLiteral("data.log")), expected);
        QFile safe(expected);
        QVERIFY(safe.open(QIODevice::WriteOnly));
        safe.close();
        QCOMPARE(TftpLogFilePolicy::directChildPath(temp.path(), QStringLiteral("data.log")), expected);
        QVERIFY(QDir(temp.path()).mkdir(QStringLiteral("folder.log")));
        QVERIFY(TftpLogFilePolicy::directChildPath(temp.path(), QStringLiteral("folder.log")).isEmpty());
        QVERIFY(TftpLogFilePolicy::directChildPath(temp.filePath("missing"), QStringLiteral("data.log")).isEmpty());
    }

    void invalidTransferDirectories()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY_EXCEPTION_THROWN(TftpClientWidget(nullptr, 69, QStringLiteral("relative")),
                                 std::invalid_argument);
        QFile occupied(temp.filePath("downloaded_logs"));
        QVERIFY(occupied.open(QIODevice::WriteOnly));
        occupied.close();
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        TftpClientWidget widget(nullptr, server.localPort(), temp.path());
        auto *location = widget.findChild<QLabel *>("label_5");
        auto *choose = widget.findChild<QPushButton *>("btnSelectFile_2");
        QVERIFY(location && choose && choose->isEnabled());
        const auto path = temp.filePath("downloaded_logs/127.0.0.1");
        QCOMPARE(location->text(), QStringLiteral("无法创建日志目录：") + path);
        QCOMPARE(location->toolTip(), path);
        auto *openDir = widget.findChild<QPushButton *>("btnOpenLogDir");
        QVERIFY(openDir);
        openDir->click();
        verifyDirectoryError(widget, server, path);
        choose->click();
        verifyDirectoryError(widget, server, path);
    }

    void sharedStopIsAvailableInLayout()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));

#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
        QTest::failOnWarning(QRegularExpression(QStringLiteral("Could not parse stylesheet.*btnStop")));
#endif
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        const auto downloads = QDir(QCoreApplication::applicationDirPath()).filePath("downloaded_logs");
        const bool existed = QFile::exists(downloads);
        const auto cleanup = qScopeGuard([&] {
            if (!existed) QDir().rmdir(downloads);
        });
        TftpClientWidget widget;
        QVERIFY(widget.findChild<QLabel *>("label_5")->text().contains(
            QDir(QCoreApplication::applicationDirPath()).filePath("downloaded_logs")));
        QVERIFY(!QFile::exists(temp.filePath("downloaded_logs")));
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        QVERIFY(stop);
        widget.show();
        QVERIFY(stop->isVisible());
        QVERIFY(!stop->isEnabled());
        QCOMPARE(widget.findChildren<QPushButton *>("btnStop").size(), 1);
        QVERIFY(!widget.findChild<QLineEdit *>("txtServerIP"));
        QVERIFY(!widget.findChild<QLineEdit *>("txtServerPort"));
        auto *result = widget.findChild<QLabel *>("label_result");
        QVERIFY(result && result->wordWrap());
        QCOMPARE(result->textFormat(), Qt::PlainText);
        stop->ensurePolished();

        // Responsive two-column vs stacked transfer cards and open-folder button.
        auto *uploadCard = widget.findChild<QPushButton *>("btnSelectFile")->parentWidget();
        auto *downloadCard = widget.findChild<QPushButton *>("btnSelectFile_2")->parentWidget();
        auto *openDir = widget.findChild<QPushButton *>("btnOpenLogDir");
        QVERIFY(uploadCard && downloadCard && openDir);
        widget.resize(960, 680);
        QCoreApplication::processEvents();
        QCOMPARE(uploadCard->y(), downloadCard->y());
        QVERIFY(uploadCard->geometry().right() < downloadCard->x());
        widget.resize(520, 680);
        QCoreApplication::processEvents();
        QVERIFY(downloadCard->y() > uploadCard->geometry().bottom());

        // Firmware caption starts as "未选固件" and transitions to "已选文件" after picking a file.
        QLabel *fileCaption = nullptr;
        for (auto *lbl : uploadCard->findChildren<QLabel *>()) {
            if (lbl->text() == QStringLiteral("未选固件")) {
                fileCaption = lbl;
                break;
            }
        }
        QVERIFY2(fileCaption, "m_fileCaption should start as 未选固件");
        QFile sampleRbl(temp.filePath("caption_test.rbl"));
        QVERIFY(sampleRbl.open(QIODevice::WriteOnly));
        sampleRbl.write("dummy");
        sampleRbl.close();
        const bool prevNoNative = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
        QTimer pickTimer;
        pickTimer.setInterval(20);
        bool picked = false;
        QObject::connect(&pickTimer, &QTimer::timeout, &widget, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (!picked) {
                dialog->setDirectory(temp.path());
                if (auto *edit = dialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit")))
                    edit->setText(sampleRbl.fileName());
                else
                    dialog->selectFile(sampleRbl.fileName());
                picked = true;
            }
            if (dialog->selectedFiles() == QStringList{sampleRbl.fileName()})
                static_cast<QDialog *>(dialog)->accept();
        });
        QTimer watchdog;
        watchdog.setSingleShot(true);
        QObject::connect(&watchdog, &QTimer::timeout, &widget, [] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        watchdog.start(10000);
        pickTimer.start();
        widget.findChild<QPushButton *>("btnSelectFile")->click();
        pickTimer.stop();
        watchdog.stop();
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, prevNoNative);
        QVERIFY(picked);
        QCOMPARE(fileCaption->text(), QStringLiteral("已选文件"));
        QCOMPARE(widget.findChild<QLabel *>("lblFilePath")->text(), sampleRbl.fileName());
    }

    void cancelUploadAcrossSharedControls()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        const QByteArray firmware = validRbl(QByteArray(416, 'x'));
        QCOMPARE(firmware.size(), qsizetype(512));
        QFile source(temp.filePath("sample.rbl"));
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(firmware), qint64(firmware.size()));
        source.close();

        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        QFile occupied(temp.filePath("downloaded_logs"));
        QVERIFY(occupied.open(QIODevice::WriteOnly));
        occupied.close();
        TftpClientWidget widget(nullptr,server.localPort(),temp.path());
        widget.findChild<QLabel *>("lblFilePath")->setText(source.fileName());
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        QVERIFY(stop && upload);
        QVERIFY(!stop->isEnabled());
        QTimer::singleShot(10, &widget, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                if (auto *yes = box->button(QMessageBox::Yes)) yes->click();
            }
        });
        upload->click();
        QVERIFY(stop->isEnabled());
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        QVERIFY(take(server, &port).startsWith(QByteArray::fromHex("0002")));
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040000"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server, &port), QByteArray::fromHex("00030001") + firmware);

        stop->click();
        QVERIFY(widget.findChild<QLabel *>("label_5")->text().contains(QStringLiteral("无法创建日志目录")));
        QVERIFY(!stop->isEnabled());
        QVERIFY(upload->isEnabled());
        QCOMPARE(widget.findChild<QLabel *>("label_result")->text(), QStringLiteral("■ 已取消传输"));

        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040001"), QHostAddress::LocalHost, port) > 0);
        // Wait past the 2 s per-packet timer: no next block or stale retry should arrive.
        QTest::qWait(2200);
        QVERIFY(noUdpPayload(server));
    }

    void uploadAcrossSharedControls_data()
    {
        QTest::addColumn<bool>("blockLog");
        QTest::newRow("writable") << false;
        QTest::newRow("logs-is-a-file") << true;
    }

    void uploadAcrossSharedControls()
    {
        QFETCH(bool, blockLog);
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        const QByteArray firmware = validRbl(QByteArray(416, 'x'));
        QCOMPARE(firmware.size(), qsizetype(512));
        QFile source(temp.filePath("sample.rbl"));
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(firmware), qint64(firmware.size()));
        source.close();
        if (blockLog) {
            QFile occupied(temp.filePath("logs"));
            QVERIFY(occupied.open(QIODevice::WriteOnly));
        }

        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        TftpClientWidget widget(nullptr,server.localPort(),temp.path());
        widget.findChild<QLabel *>("lblFilePath")->setText(source.fileName());
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *result = widget.findChild<QLabel *>("label_result");
        QVERIFY(stop && upload && result);
        QTimer::singleShot(10, &widget, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                if (auto *yes = box->button(QMessageBox::Yes)) yes->click();
            }
        });
        upload->click();
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        QVERIFY(take(server, &port).startsWith(QByteArray::fromHex("0002")));
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040000"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), QByteArray::fromHex("00030001") + firmware);
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040001"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), QByteArray::fromHex("00030002"));
        QVERIFY(stop->isEnabled());
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040002"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(!stop->isEnabled());
        QVERIFY(result->text().contains("传输完成"));
        QVERIFY(widget.findChild<QTextEdit *>("logText")->toPlainText().contains(
            QRegularExpression(QStringLiteral("(?m)^[0-9]+\\) 传输完成$"))));
        QCOMPARE(widget.findChild<QTextEdit *>("logText")->toPlainText().contains(
                     QStringLiteral("无法写入上位机日志")), blockLog);
    }

    void persistedTargetControlsTransfersAndKeepsSameNameLogs()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
        QUdpSocket a,b;
        QVERIFY(a.bind(QHostAddress(QHostAddress::LocalHost),quint16(0)));
        QVERIFY2(b.bind(QHostAddress(QStringLiteral("127.0.0.2")),a.localPort()),qPrintable(b.errorString()));
        const auto serve=[](QUdpSocket &socket,const QByteArray &sample,int &queries) {
            QObject::connect(&socket,&QUdpSocket::readyRead,&socket,[&socket,&queries,sample]{
                while (socket.hasPendingDatagrams()) {
                    const auto packet=socket.receiveDatagram();
                    if (!packet.data().startsWith(QByteArray::fromHex("0001"))) continue;
                    ++queries;
                    const auto name=packet.data().mid(2).split(char()).value(0);
                    const auto payload=name=="log/index.txt" ? QByteArray("data.log\n") :
                        name=="log/data.log" ? sample : QByteArray{};
                    if (!payload.isEmpty())
                        socket.writeDatagram(QByteArray::fromHex("00030001")+payload,
                                             packet.senderAddress(),packet.senderPort());
                }
            });
        };
        int first=0,second=0;
        serve(a,"old target sample",first);
        serve(b,"new target sample",second);
        TftpClientWidget widget(nullptr,a.localPort(),temp.path());
        widget.show();
        auto *select=widget.findChild<QPushButton *>("btnSelectFile_2");
        auto *download=widget.findChild<QPushButton *>("btnDownloadSelectedLog");
        auto *result=widget.findChild<QLabel *>("label_result");
        auto *location=widget.findChild<QLabel *>("label_5");
        QVERIFY(select&&download&&result&&location);
        QVERIFY(location->text().endsWith(temp.filePath("downloaded_logs")));
        QFile legacy(temp.filePath("downloaded_logs/data.log"));
        QVERIFY(legacy.open(QIODevice::WriteOnly));
        QCOMPARE(legacy.write("legacy"),qint64(6));
        legacy.close();
        QTimer picker;
        QObject::connect(&picker,&QTimer::timeout,&widget,[]{
            auto *dialog=qobject_cast<QDialog *>(QApplication::activeModalWidget());
            auto *list=dialog ? dialog->findChild<QListWidget *>() : nullptr;
            if (list&&list->count()==1) { list->item(0)->setSelected(true); dialog->accept(); }
        });
        picker.start(10);
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        const auto transfer=[&] {
            select->click();
            QTRY_VERIFY(result->text().contains(QStringLiteral("索引读取完成")));
            download->click();
            QTRY_VERIFY(result->text().contains(QStringLiteral("日志下载完成")));
        };
#ifdef Q_OS_UNIX
        const auto ini=LocalPreferences::open().fileName();
        ReadOnlyIni ro(ini);
        QVERIFY(ro.lock());
        if (!ro.effective())
            QSKIP("Effective privileges bypass the isolated read-only fixture");
        QVERIFY(!WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
#endif
        transfer();
        QCOMPARE(first,2);
        QCOMPARE(second,0);
#ifdef Q_OS_UNIX
        ro.restore();
#endif
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
        transfer();
        QCOMPARE(first,2);
        QCOMPARE(second,2);
        QFile old(temp.filePath("downloaded_logs/127.0.0.1/data.log"));
        QFile fresh(temp.filePath("downloaded_logs/127.0.0.2/data.log"));
        QVERIFY(old.open(QIODevice::ReadOnly)&&fresh.open(QIODevice::ReadOnly)&&legacy.open(QIODevice::ReadOnly));
        QCOMPARE(old.readAll(),QByteArray("old target sample"));
        QCOMPARE(fresh.readAll(),QByteArray("new target sample"));
        QCOMPARE(legacy.readAll(),QByteArray("legacy"));
    }

    void cancelIndexAcrossSharedControls()
    {
        exerciseDownload(Download::CancelIndex);
    }
    void repeatedLogBatch() { exerciseDownload(Download::Repeat); }
    void retryFailedLog() { exerciseDownload(Download::RetrySecond); }
    void cancelSecondLog() { exerciseDownload(Download::CancelSecond); }

    void directoryLostWhilePicking() { exerciseDownload(Download::BlockDialog); }
    void retryAfterDirectoryRestored() { exerciseDownload(Download::BlockRetry); }
    void failedReselectionClearsBatch() { exerciseDownload(Download::BlockReselect); }

    void uploadSafetyButtonsAndLogRotation()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());

        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWidget widget(nullptr, server.localPort(), temp.path());
        widget.setLogRotationLimit(200, 2);

        auto *combo = widget.findChild<QComboBox *>("cmbProgramType");
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *selectLog = widget.findChild<QPushButton *>("btnSelectFile_2");
        auto *result = widget.findChild<QLabel *>("label_result");
        auto *log = widget.findChild<QTextEdit *>("logText");
        QVERIFY(combo && upload && selectLog && result && log);

        // No PUT/GET labels and no raw object name in user-facing hints.
        for (auto *btn : widget.findChildren<QPushButton *>()) {
            QVERIFY(!btn->text().contains(QStringLiteral("PUT")));
            QVERIFY(!btn->text().contains(QStringLiteral("GET")));
        }
        QCOMPARE(combo->currentData().toString(), QStringLiteral("download"));
        QCOMPARE(combo->count(), 2);
        QCOMPARE(combo->itemData(0).toString(), QStringLiteral("download"));
        QCOMPARE(combo->itemData(1).toString(), QStringLiteral("factory"));
        QCOMPARE(combo->itemText(0), QStringLiteral("应用程序"));
        QCOMPARE(combo->itemText(1), QStringLiteral("出厂备份"));
        QCOMPARE(log->font().family(), QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        QCOMPARE(log->font().weight(), QFont::Normal);

        // Oversized upload is rejected before any UDP traffic.
        QFile bigFile(temp.filePath("too_big.rbl"));
        QVERIFY(bigFile.open(QIODevice::WriteOnly));
        QVERIFY(bigFile.resize(TftpClientWidget::MaxRblFileBytes + 1));
        bigFile.close();
        widget.findChild<QLabel *>("lblFilePath")->setText(bigFile.fileName());
        upload->click();
        QVERIFY(result->text().contains(QStringLiteral("超出允许范围")));
        QVERIFY(noUdpPayload(server));

        // Cancelling confirmation sends no UDP traffic.
        const QByteArray firmware = validRbl(QByteArray(104, 'a'));
        QCOMPARE(firmware.size(), qsizetype(200));
        QFile okFile(temp.filePath("small.rbl"));
        QVERIFY(okFile.open(QIODevice::WriteOnly));
        QCOMPARE(okFile.write(firmware), qint64(firmware.size()));
        okFile.close();
        widget.findChild<QLabel *>("lblFilePath")->setText(okFile.fileName());
        QTimer::singleShot(10, &widget, [] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            assert(box != nullptr);
            auto *confirm = qobject_cast<QPushButton *>(box->button(QMessageBox::Yes));
            auto *cancel = qobject_cast<QPushButton *>(box->button(QMessageBox::Cancel));
            assert(confirm && confirm->text() == QStringLiteral("确认上传"));
            assert(cancel && cancel->text() == QStringLiteral("取消"));
            assert(cancel->isDefault() && box->escapeButton() == cancel);
            assert(!box->text().contains(QStringLiteral("SHA-256")));
            assert(box->text().contains(QStringLiteral("small.rbl")));
            assert(box->text().contains(QStringLiteral("校验失败则不会安装或重启")));
            cancel->click();
        });
        upload->click();
        QTest::qWait(60);
        QVERIFY(noUdpPayload(server));

        // Factory backup target shows non-installing, non-rebooting completion tip.
        const int factoryIdx = combo->findData(QStringLiteral("factory"));
        QVERIFY(factoryIdx >= 0);
        combo->setCurrentIndex(factoryIdx);
        QTimer::singleShot(10, &widget, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                if (auto *yes = box->button(QMessageBox::Yes)) yes->click();
            }
        });
        upload->click();
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        const auto wrq = take(server, &port);
        QVERIFY(wrq.startsWith(QByteArray("\0\2factory/small.rbl\0", 20)));
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040000"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), QByteArray::fromHex("00030001") + firmware);
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040001"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(result->text().contains(QStringLiteral("等待控制器校验")));
        QVERIFY(result->text().contains(QStringLiteral("未安装、未重启")));
        QVERIFY(result->text().startsWith(QStringLiteral("● ")));

        // Download empty selection hint uses Chinese button label, not btnSelectFile_2.
        widget.findChild<QPushButton *>("btnDownloadSelectedLog")->click();
        QVERIFY(!log->toPlainText().contains(QStringLiteral("btnSelectFile_2")));

        // Log rotation creates widetemp-desktop.log.1 and never writes logs/data.log.
        widget.findChild<QLabel *>("lblFilePath")->setText(bigFile.fileName());
        for (int i = 0; i < 6; ++i)
            upload->click(); // triggers oversized rejection log lines quickly
        QVERIFY(QFile::exists(temp.filePath("logs/widetemp-desktop.log")));
        QVERIFY(QFile::exists(temp.filePath("logs/widetemp-desktop.log.1")));
        QVERIFY(!QFile::exists(temp.filePath("logs/data.log")));
    }

    void uploadRejectsInvalidRblBeforeConfirmation()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWidget widget(nullptr, server.localPort(), temp.path());
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *result = widget.findChild<QLabel *>("label_result");
        auto *pathLabel = widget.findChild<QLabel *>("lblFilePath");
        QVERIFY(upload && result && pathLabel);

        const QByteArray payload(104, 'a');
        const QByteArray base = validRbl(payload);
        QCOMPARE(base.size(), qsizetype(200));
        const auto withHeader = [&](auto mutate) {
            QByteArray bytes = base;
            mutate(bytes);
            setLe32(bytes, 92, crc32(bytes.left(92)));
            return bytes;
        };
        QByteArray part(16, '\0');
        part.replace(0, 7, QByteArray("factory"));
        QList<QPair<QString, QByteArray>> cases;
        QByteArray noMagic = base;
        noMagic.replace(0, 4, QByteArray("BAD\0", 4));
        cases.append({QStringLiteral("缺少 RBL 魔数"), noMagic});
        QByteArray badHeaderCrc = base;
        badHeaderCrc[92] = static_cast<char>(badHeaderCrc.at(92) ^ 1);
        cases.append({QStringLiteral("包头 CRC-32"), badHeaderCrc});
        cases.append({QStringLiteral("算法不受支持"),
                      withHeader([&](QByteArray &b) { setLe16(b, 4, 0x0100); })});
        cases.append({QStringLiteral("算法不受支持"),
                      withHeader([&](QByteArray &b) { setLe16(b, 6, 0x0002); })});
        cases.append({QStringLiteral("目标分区无效"),
                      withHeader([&](QByteArray &b) { b.replace(12, 16, part); })});
        QByteArray product(24, '\0');
        product.replace(0, 20, QByteArray("00010000000020250429"));
        cases.append({QStringLiteral("产品码不匹配"),
                      withHeader([&](QByteArray &b) { b.replace(52, 24, product); })});
        cases.append({QStringLiteral("解压大小无效"),
                      withHeader([&](QByteArray &b) { setLe32(b, 84, 0); })});
        cases.append({QStringLiteral("解压大小无效"), withHeader([&](QByteArray &b) {
            setLe32(b, 84, static_cast<quint32>(TftpClientWidget::MaxRawBytes + 1));
        })});
        cases.append({QStringLiteral("包长度与文件大小不一致"), withHeader([&](QByteArray &b) {
            setLe32(b, 88, static_cast<quint32>(payload.size() + 1));
        })});
        QByteArray badPayload = base;
        badPayload[badPayload.size() - 1] = 'z';
        cases.append({QStringLiteral("载荷 CRC-32"), badPayload});

        QFile file(temp.filePath("invalid.rbl"));
        const auto writeCase = [&](const QByteArray &bytes) {
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(file.write(bytes), qint64(bytes.size()));
            file.close();
            pathLabel->setText(file.fileName());
        };
        for (const auto &testCase : cases) {
            writeCase(testCase.second);
            QTimer guard;
            guard.setSingleShot(true);
            QObject::connect(&guard, &QTimer::timeout, &widget, [] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                    box->reject();
            });
            guard.start(25);
            upload->click();
            guard.stop();
            QVERIFY2(result->text().contains(testCase.first),
                     qPrintable(result->text() + QStringLiteral(" vs ") + testCase.first));
            QVERIFY(noUdpPayload(server));
        }
        for (const qint64 size : {qint64(0), qint64(1), qint64(96)}) {
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(file.write(QByteArray(int(size), 'x')), size);
            file.close();
            pathLabel->setText(file.fileName());
            upload->click();
            QVERIFY(result->text().contains(QStringLiteral("超出允许范围")));
            QVERIFY(noUdpPayload(server));
        }
        pathLabel->setText(temp.filePath("missing.rbl"));
        upload->click();
        QVERIFY(result->text().contains(QStringLiteral("文件不存在")));
        QVERIFY(noUdpPayload(server));
    }

    void cancelWhileWaitingForServerReply()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWidget widget(nullptr, server.localPort(), temp.path());
        const QByteArray firmware = validRbl(QByteArray(104, 'a'));
        QFile file(temp.filePath("waiting.rbl"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(firmware), qint64(firmware.size()));
        file.close();
        widget.findChild<QLabel *>("lblFilePath")->setText(file.fileName());
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *result = widget.findChild<QLabel *>("label_result");
        QVERIFY(upload && stop && result);
        QTimer::singleShot(10, &widget, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->button(QMessageBox::Yes)->click();
        });
        upload->click();
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        const auto wrq = take(server, &port);
        QVERIFY(wrq.startsWith(QByteArray::fromHex("0002") +
                               QByteArray("download/waiting.rbl\0", 21)));
        QVERIFY(stop->isEnabled());
        stop->click();
        QVERIFY(!stop->isEnabled());
        QVERIFY(upload->isEnabled());
        QCOMPARE(result->text(), QStringLiteral("■ 已取消传输"));
        QTest::qWait(500);
        QVERIFY(noUdpPayload(server));
    }

    void synchronousTransferFailureLogsStartBeforeError()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        TftpClientWidget widget(nullptr, 0, temp.path());
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *choose = widget.findChild<QPushButton *>("btnSelectFile_2");
        auto *log = widget.findChild<QTextEdit *>("logText");
        auto *result = widget.findChild<QLabel *>("label_result");
        QVERIFY(upload && choose && log && result);
        const QByteArray firmware = validRbl(QByteArray(104, 'a'));
        QFile file(temp.filePath("sync-fail.rbl"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(firmware), qint64(firmware.size()));
        file.close();
        widget.findChild<QLabel *>("lblFilePath")->setText(file.fileName());
        QTimer::singleShot(10, &widget, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->button(QMessageBox::Yes)->click();
        });
        upload->click();
        QString text = log->toPlainText();
        int startPos = text.indexOf(QStringLiteral("开始上传"));
        int errorPos = text.indexOf(QStringLiteral("libcurl TFTP 需要有效"));
        QVERIFY2(startPos >= 0 && errorPos > startPos, qPrintable(text));
        QVERIFY(result->text().contains(QStringLiteral("libcurl TFTP 需要有效")));

        log->clear();
        choose->click();
        text = log->toPlainText();
        startPos = text.indexOf(QStringLiteral("开始下载：log/index.txt"));
        errorPos = text.indexOf(QStringLiteral("libcurl TFTP 需要有效"));
        QVERIFY2(startPos >= 0 && errorPos > startPos, qPrintable(text));
    }

    void uploadRblSizeBoundsFollowRawAndTargetPartitionLimits()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWidget widget(nullptr, server.localPort(), temp.path());
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *result = widget.findChild<QLabel *>("label_result");
        auto *pathLabel = widget.findChild<QLabel *>("lblFilePath");
        QVERIFY(upload && result && pathLabel);
        QFile file(temp.filePath("bounds.rbl"));
        const auto writeFixture = [&](const QByteArray &bytes) {
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(file.write(bytes), qint64(bytes.size()));
            file.close();
            pathLabel->setText(file.fileName());
        };
        const auto acceptThenCancel = [&](const QByteArray &bytes) {
            writeFixture(bytes);
            bool confirmed = false;
            bool sizeShown = false;
            QTimer::singleShot(10, &widget, [&] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                assert(box != nullptr);
                confirmed = true;
                sizeShown = box->text().contains(QStringLiteral("%1 字节").arg(bytes.size()));
                box->button(QMessageBox::Cancel)->click();
            });
            upload->click();
            QVERIFY(confirmed && !sizeShown);
            QVERIFY(!result->text().contains(QStringLiteral("超出允许范围")));
            QVERIFY(!result->text().contains(QStringLiteral("解压大小无效")));
            QVERIFY(noUdpPayload(server));
        };

        // QuickLZ worst-case package may exceed the old 393120-byte file limit
        // while raw_size still fits the 384 KiB application partition.
        const QByteArray compressed(400000, 'z');
        const QByteArray largerPackage = validRbl(compressed, TftpClientWidget::MaxRawBytes);
        QCOMPARE(largerPackage.size(), qsizetype(400096));
        QVERIFY(largerPackage.size() > TftpClientWidget::MaxRawBytes);
        acceptThenCancel(largerPackage);

        // Exact file-size boundary allowed by align8(file_size)+4 <= 1 MiB.
        const QByteArray boundaryPayload(TftpClientWidget::MaxRblFileBytes - 96, 'q');
        const QByteArray maxFile = validRbl(boundaryPayload, TftpClientWidget::MaxRawBytes);
        QCOMPARE(maxFile.size(), qsizetype(TftpClientWidget::MaxRblFileBytes));
        acceptThenCancel(maxFile);

        // raw_size one byte over the 384 KiB app partition is rejected.
        const QByteArray rawTooLarge = validRbl(QByteArray(104, 'r'),
                                                TftpClientWidget::MaxRawBytes + 1);
        writeFixture(rawTooLarge);
        bool unexpectedModal = false;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &widget, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                unexpectedModal = true;
                box->reject();
            }
        });
        guard.start(30);
        upload->click();
        guard.stop();
        QVERIFY(!unexpectedModal);
        QVERIFY(result->text().contains(QStringLiteral("解压大小无效")));
        QVERIFY(result->text().contains(QString::number(TftpClientWidget::MaxRawBytes)));
        QVERIFY(noUdpPayload(server));

        // One byte over the target-partition file limit is rejected before read/confirm.
        const QByteArray fileTooLarge(TftpClientWidget::MaxRblFileBytes + 1, '\0');
        writeFixture(fileTooLarge);
        upload->click();
        QVERIFY(result->text().contains(QStringLiteral("超出允许范围")));
        QVERIFY(result->text().contains(QString::number(TftpClientWidget::MaxRblFileBytes)));
        QVERIFY(noUdpPayload(server));
    }

    void uploadUsesValidatedSnapshotDuringConfirmation()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWidget widget(nullptr, server.localPort(), temp.path());
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *result = widget.findChild<QLabel *>("label_result");
        auto *pathLabel = widget.findChild<QLabel *>("lblFilePath");
        QVERIFY(upload && result && pathLabel);
        const QByteArray original = validRbl(QByteArray(104, 'A'));
        const QByteArray replaced = QByteArray(200, 'Z');
        QFile file(temp.filePath("snapshot.rbl"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(original), qint64(original.size()));
        file.close();
        pathLabel->setText(file.fileName());
        bool confirmationSeen = false;
        QTimer::singleShot(10, &widget, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            assert(box != nullptr);
            confirmationSeen = !box->text().contains(QStringLiteral("SHA-256")) &&
                               box->text().contains(QStringLiteral("127.0.0.1"));
            // A settings change during confirmation must not redirect a
            // write that the user reviewed for the original board.
            assert(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.2")).isEmpty());
            QFile changed(file.fileName());
            assert(changed.open(QIODevice::WriteOnly | QIODevice::Truncate));
            assert(changed.write(replaced) == replaced.size());
            changed.close();
            box->button(QMessageBox::Yes)->click();
        });
        upload->click();
        QVERIFY(confirmationSeen);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        const auto wrq = take(server, &port);
        QVERIFY(wrq.startsWith(QByteArray::fromHex("0002") +
                               QByteArray("download/snapshot.rbl\0", 22)));
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040000"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), QByteArray::fromHex("00030001") + original);
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040001"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(result->text().contains(QStringLiteral("等待控制器校验")));
        QVERIFY(result->text().contains(QStringLiteral("重启并安装")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), replaced);
    }

    void uploadLogRotationBackupsAndFailureFallback()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWidget widget(nullptr, server.localPort(), temp.path());
        widget.setLogRotationLimit(120, 2);
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *log = widget.findChild<QTextEdit *>("logText");
        QVERIFY(upload && log);
        QFile bigFile(temp.filePath("too_big.rbl"));
        QVERIFY(bigFile.open(QIODevice::WriteOnly));
        QVERIFY(bigFile.resize(TftpClientWidget::MaxRblFileBytes + 1));
        bigFile.close();
        widget.findChild<QLabel *>("lblFilePath")->setText(bigFile.fileName());
        for (int i = 0; i < 6; ++i)
            upload->click();
        const auto active = temp.filePath("logs/widetemp-desktop.log");
        const auto one = temp.filePath("logs/widetemp-desktop.log.1");
        const auto two = temp.filePath("logs/widetemp-desktop.log.2");
        const auto three = temp.filePath("logs/widetemp-desktop.log.3");
        QVERIFY(QFile::exists(active) && QFile::exists(one) && QFile::exists(two));
        QVERIFY(!QFile::exists(three));
        const auto readFile = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        QVERIFY(readFile(two).contains("4)"));
        QVERIFY(readFile(one).contains("5)"));
        QVERIFY(readFile(active).contains("6)"));

        // Block the oldest backup slot so rotation fails; logging must continue
        // in the active file with a visible warning instead of stopping.
        QVERIFY(QFile::remove(two));
        QVERIFY(QDir().mkpath(two));
        QFile child(QDir(two).filePath("occupied"));
        QVERIFY(child.open(QIODevice::WriteOnly));
        child.close();
        const auto beforeSize = QFileInfo(active).size();
        upload->click();
        QVERIFY(log->toPlainText().contains(QStringLiteral("日志轮转失败，将继续追加当前上位机日志")));
        QVERIFY(QFileInfo(active).size() > beforeSize);
        QVERIFY(readFile(active).contains("7)"));
        upload->click();
        QVERIFY(readFile(active).contains("8)"));
        QVERIFY(!readFile(active).isEmpty());
    }

    void uploadLogRotationKeepsThreeBackups()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWidget widget(nullptr, server.localPort(), temp.path());
        widget.setLogRotationLimit(120, 3);
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        QVERIFY(upload);
        QFile bigFile(temp.filePath("too_big.rbl"));
        QVERIFY(bigFile.open(QIODevice::WriteOnly));
        QVERIFY(bigFile.resize(TftpClientWidget::MaxRblFileBytes + 1));
        bigFile.close();
        widget.findChild<QLabel *>("lblFilePath")->setText(bigFile.fileName());
        for (int i = 0; i < 8; ++i)
            upload->click();
        const auto readFile = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        const auto logs = QDir(temp.filePath("logs"));
        QVERIFY(readFile(logs.filePath("widetemp-desktop.log.3")).contains("5)"));
        QVERIFY(readFile(logs.filePath("widetemp-desktop.log.2")).contains("6)"));
        QVERIFY(readFile(logs.filePath("widetemp-desktop.log.1")).contains("7)"));
        QVERIFY(readFile(logs.filePath("widetemp-desktop.log")).contains("8)"));
        QVERIFY(!QFile::exists(logs.filePath("widetemp-desktop.log.4")));
    }

    void logSelectionRejectsMarkupLikeNames()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWidget widget(nullptr, server.localPort(), temp.path());
        widget.show();
        auto *choose = widget.findChild<QPushButton *>("btnSelectFile_2");
        auto *log = widget.findChild<QTextEdit *>("logText");
        auto *result = widget.findChild<QLabel *>("label_result");
        QVERIFY(choose && log && result);
        QTimer picker;
        QObject::connect(&picker, &QTimer::timeout, &widget, [&] {
            auto *dialog = widget.findChild<QDialog *>();
            if (!dialog || !dialog->isVisible())
                return;
            auto *list = dialog->findChild<QListWidget *>();
            if (!list || list->count() != 1)
                return;
            picker.stop();
            list->item(0)->setSelected(true);
            dialog->accept();
        });
        picker.start(10);
        choose->click();
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        QCOMPARE(take(server, &port), QByteArray("\0\1log/index.txt\0octet\0", 22));
        const QByteArray indexPayload("<b>evil.log\n");
        const QByteArray reply = QByteArray::fromHex("00030001") + indexPayload;
        QVERIFY(server.writeDatagram(reply, QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), QByteArray::fromHex("00040001"));
        QTRY_VERIFY(result->text().contains(QStringLiteral("没有任何合法日志文件名")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("文件名不合法（跳过）")));
        QVERIFY(log->toPlainText().contains(QStringLiteral("<b>evil.log")));
        QVERIFY(QFile(temp.filePath("logs/widetemp-desktop.log")).exists());
    }

private:
    enum class Download { CancelIndex, Repeat, RetrySecond, CancelSecond,
                          BlockDialog, BlockRetry, BlockReselect };

    static bool blockDirectory(const QString &path)
    {
        if (!QDir().rename(path, path + ".bak"))
            return false;
        QFile occupied(path);
        return occupied.open(QIODevice::WriteOnly);
    }

    static void verifyDirectoryError(TftpClientWidget &widget, QUdpSocket &server,
                                     const QString &path)
    {
        auto *location = widget.findChild<QLabel *>("label_5");
        auto *result = widget.findChild<QLabel *>("label_result");
        auto *log = widget.findChild<QTextEdit *>("logText");
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        QVERIFY(location && result && log && stop);
        const auto error = QStringLiteral("无法创建日志目录：") + path;
        QCOMPARE(location->text(), error);
        QVERIFY(!result->isHidden());
        QCOMPARE(result->text(), error);
        QVERIFY(log->toPlainText().contains(error));
        QVERIFY(!stop->isEnabled());
        QTest::qWait(100); // Allow the worker's 20 ms timer to send any unexpected request.
        QVERIFY(noUdpPayload(server));
    }

    static void verifyEmptySelection(TftpClientWidget &widget, QUdpSocket &server)
    {
        auto *download = widget.findChild<QPushButton *>("btnDownloadSelectedLog");
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *result = widget.findChild<QLabel *>("label_result");
        auto *log = widget.findChild<QTextEdit *>("logText");
        QVERIFY(download && stop && result && log);
        QVERIFY(download->isEnabled());
        const auto previous = result->text();
        download->click();
        QTest::qWait(100);
        QVERIFY(!stop->isEnabled());
        QCOMPARE(result->text(), previous);
        QVERIFY(log->toPlainText().contains(QStringLiteral("请先点击")));
        QVERIFY(noUdpPayload(server));
    }

    void exerciseDownload(Download mode)
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));

        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
        QVERIFY(WidetempMaintenance::saveAddress(QStringLiteral("127.0.0.1")).isEmpty());
        const auto appDir = temp.filePath("program");
        TftpClientWidget widget(nullptr,server.localPort(),appDir);
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *choose = widget.findChild<QPushButton *>("btnSelectFile_2");
        auto *download = widget.findChild<QPushButton *>("btnDownloadSelectedLog");
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *result = widget.findChild<QLabel *>("label_result");
        QVERIFY(stop && choose && download && upload && result);
        QVERIFY(widget.isAncestorOf(stop));
        QVERIFY(!stop->isEnabled());
        QFile oldIndex(QDir(appDir).filePath("downloaded_logs/127.0.0.1/index.txt"));
        QVERIFY(oldIndex.open(QIODevice::WriteOnly));
        QCOMPARE(oldIndex.write("keep old contents"), qint64(17));
        oldIndex.close();

        choose->click();
        QVERIFY(stop->isEnabled());
        QVERIFY(!choose->isEnabled());
        QVERIFY(!download->isEnabled());
        QVERIFY(!upload->isEnabled());
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        QCOMPARE(take(server, &port), QByteArray("\0\1log/index.txt\0octet\0", 22));
        if (mode != Download::CancelIndex) {
            finishLogBatches(widget, server, port, QFileInfo(oldIndex).dir(), mode);
            return;
        }
        QByteArray first;
        QDataStream stream(&first, QIODevice::WriteOnly);
        stream << quint16(3) << quint16(1);
        first.append(QByteArray(512, 'x'));
        QVERIFY(server.writeDatagram(first, QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server, &port), QByteArray::fromHex("00040001"));
        auto *progress = widget.findChild<QProgressBar *>("progressBar");
        auto *detail = widget.findChild<QLabel *>("label_6");
        QVERIFY(progress && detail);
        QCOMPARE(progress->maximum(), 0);
        QVERIFY(detail->text().contains("512"));

        stop->click();
        QCOMPARE(progress->maximum(), 100);
        QCOMPARE(progress->value(), 0);
        QVERIFY(!stop->isEnabled());
        QVERIFY(choose->isEnabled());
        QVERIFY(download->isEnabled());
        QVERIFY(upload->isEnabled());
        QCOMPARE(result->text(), QStringLiteral("■ 已取消传输"));
        QVERIFY(oldIndex.open(QIODevice::ReadOnly));
        QCOMPARE(oldIndex.readAll(), QByteArray("keep old contents"));
        oldIndex.close();

        download->click();
        QTest::qWait(30);
        QFile activity(QDir(appDir).filePath("logs/widetemp-desktop.log"));
        QVERIFY(activity.open(QIODevice::ReadOnly));
        QVERIFY(activity.readAll().contains(QStringLiteral("已取消传输").toUtf8()));
        QVERIFY(!QFile::exists(temp.filePath("data.log")));
        QVERIFY(!QFile::exists(temp.filePath("downloaded_logs")));
        QVERIFY(!QFile::exists(QDir(appDir).filePath("data.log")));
        QVERIFY(!QFile::exists(QDir(appDir).filePath("logs/data.log")));
        QVERIFY(!server.hasPendingDatagrams());
        QCOMPARE(result->text(), QStringLiteral("■ 已取消传输"));
        QVERIFY(!widget.findChild<QTextEdit *>("logText")->toPlainText().contains("传输失败"));
    }

    void finishLogBatches(TftpClientWidget &widget, QUdpSocket &server, quint16 port,
                          const QDir &dir, Download mode)
    {
        auto *download = widget.findChild<QPushButton *>("btnDownloadSelectedLog");
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *result = widget.findChild<QLabel *>("label_result");
        auto *choose = widget.findChild<QPushButton *>("btnSelectFile_2");
        QVERIFY(download && stop && result && choose);
        const QHostAddress local(QHostAddress::LocalHost);
        // Pick both logs once through the real, modal selection dialog.
        QTimer picker;
        connect(&picker, &QTimer::timeout, &widget, [&] {
            auto *dialog = widget.findChild<QDialog *>();
            if (!dialog || !dialog->isVisible())
                return;
            picker.stop();
            auto *list = dialog->findChild<QListWidget *>();
            if (!list || list->count() != 2) {
                dialog->reject();
                return;
            }
            list->selectAll();
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->flags() & Qt::ItemIsUserCheckable)
                    assert(list->item(i)->checkState() == Qt::Checked);
            if (mode == Download::BlockDialog && !blockDirectory(dir.path())) {
                dialog->reject();
                QFAIL("Could not block the log directory while the picker was open");
            }
            dialog->accept();
        });
        picker.start(10);
        const QByteArray data = QByteArray::fromHex("00030001");
        const QByteArray ack = QByteArray::fromHex("00040001");
        QVERIFY(server.writeDatagram(data + "A.log\n#size 6\nB.log\n#size 1024\n", local, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), ack);
        if (mode == Download::BlockDialog) {
            verifyDirectoryError(widget, server, dir.path());
            verifyEmptySelection(widget, server);
            return;
        }
        QVERIFY(result->text().contains(QStringLiteral("索引读取完成")));

        for (int pass = 1; pass <= 2; ++pass) {
            QVERIFY(download->isEnabled());
            download->click();
            QVERIFY(result->isHidden());
            for (const QByteArray &name : {QByteArray("A.log"), QByteArray("B.log")}) {
                const auto request = QByteArray::fromHex("0001") + "log/" + name + QByteArray("\0octet\0", 7);
                QTRY_VERIFY(server.hasPendingDatagrams());
                QCOMPARE(take(server, &port), request);
                QFile file(dir.filePath(QString::fromLatin1(name)));
                if (pass == 2 && name == "B.log" && mode != Download::Repeat) {
                    // A partial B must not overwrite the previous successful B.
                    // Keep a failed transfer's error replies separate from fresh requests.
                    QUdpSocket transfer;
                    QVERIFY(transfer.bind(local, quint16(0)));
                    QVERIFY(transfer.writeDatagram(data + QByteArray(512, 'x'), local, port) > 0);
                    QTRY_VERIFY(transfer.hasPendingDatagrams());
                    QCOMPARE(take(transfer), ack);
                    auto *progress = widget.findChild<QProgressBar *>("progressBar");
                    QVERIFY(progress);
                    QCOMPARE(progress->maximum(), 100);
                    QCOMPARE(progress->value(), 50); // (6 + 512) / (6 + 1024)
                    if (mode == Download::CancelSecond) {
                        stop->click();
                        QCOMPARE(result->text(), QStringLiteral("■ 已取消传输"));
                    } else {
                        QVERIFY(transfer.writeDatagram(QByteArray("\0\5\0\1missing\0", 12), local, port) > 0);
                        QTRY_VERIFY(download->isEnabled());
                        QVERIFY(!result->isHidden());
                        QVERIFY(!result->text().isEmpty());
                        QVERIFY(!result->text().contains(QStringLiteral("日志下载完成")));
                    }
                    QVERIFY(file.open(QIODevice::ReadOnly));
                    QCOMPARE(file.readAll(), QByteArray("B.log1"));
                    file.close();
                    if (mode == Download::CancelSecond) {
                        verifyEmptySelection(widget, server);
                        return;
                    }
                    if (mode == Download::BlockRetry || mode == Download::BlockReselect) {
                        QVERIFY(blockDirectory(dir.path()));
                        auto *action = mode == Download::BlockRetry ? download : choose;
                        QVERIFY(action->isEnabled());
                        action->click();
                        verifyDirectoryError(widget, server, dir.path());
                        QVERIFY(QFile::remove(dir.path()));
                        QVERIFY(QDir().rename(dir.path() + ".bak", dir.path()));
                        if (mode == Download::BlockReselect) {
                            verifyEmptySelection(widget, server);
                            return;
                        }
                    }
                    // A failed batch resumes at B, not A.
                    QVERIFY(download->isEnabled());
                    download->click();
                    QTRY_VERIFY(server.hasPendingDatagrams());
                    QCOMPARE(take(server, &port), request);
                }
                const auto content = name + QByteArray::number(pass);
                QVERIFY(server.writeDatagram(data + content, local, port) > 0);
                QTRY_VERIFY(server.hasPendingDatagrams());
                QCOMPARE(take(server), ack);
                QVERIFY(file.open(QIODevice::ReadOnly));
                QCOMPARE(file.readAll(), content);
            }
            QTRY_VERIFY(download->isEnabled());
            QVERIFY(!result->isHidden());
            QCOMPARE(result->text(), QStringLiteral("● 日志下载完成，共2个，保存到：") + dir.path());
        }
    }
};

QTEST_MAIN(TransferWidgetTest)
#include "widget_test.moc"
