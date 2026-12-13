// SPDX-License-Identifier: GPL-3.0-or-later
#include "tftpclientwidget.h"
#include "udp_test_helpers.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkProxy>
#include <QPushButton>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QTimer>
#include <QUdpSocket>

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
}

class TransferWidgetTest : public QObject {
    Q_OBJECT
private slots:
    void defaultDownloadDirectoryIgnoresWorkingDirectory()
    {
        QTemporaryDir other;
        QVERIFY(other.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(other.path()));

        TftpClientWidget widget;
        const auto expected = QDir(QCoreApplication::applicationDirPath())
                                  .filePath(QStringLiteral("downloaded_logs"));
        auto *summary = widget.findChild<QLabel *>("label_5");
        QVERIFY(summary);
        QVERIFY(summary->text().endsWith(expected));
        QVERIFY(!QFileInfo::exists(other.filePath("downloaded_logs")));
    }

    void unavailableDownloadDirectoryStopsBeforeIndexTransfer()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = temp.filePath("downloaded_logs");
        QFile existingFile(path);
        QVERIFY(existingFile.open(QIODevice::WriteOnly));
        existingFile.close();

        TftpClientWidget widget(nullptr, path);
        auto *choose = widget.findChild<QPushButton *>("btnSelectFile_2");
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *result = widget.findChild<QLabel *>("label_result");
        QVERIFY(choose && stop && result);
        choose->click();
        QVERIFY(choose->isEnabled());
        QVERIFY(!stop->isEnabled());
        QVERIFY(result->text().contains(QStringLiteral("无法创建日志下载目录")));
        QVERIFY(result->text().contains(QDir::toNativeSeparators(path)));
        QVERIFY(!QFileInfo::exists(QDir(path).filePath("index.txt")));
    }

    void sharedStopIsAvailableInLayout()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());

#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
        QTest::failOnWarning(QRegularExpression(QStringLiteral("Could not parse stylesheet.*btnStop")));
#endif
        TftpClientWidget widget(nullptr, temp.filePath("downloaded_logs"));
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
    }

    void cancelUploadAcrossSharedControls()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        QFile source(temp.filePath("sample.rbl"));
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(QByteArray(600, 'x')), qint64(600));
        source.close();

        TftpClientWidget widget(nullptr, temp.filePath("downloaded_logs"));
        auto *worker = widget.findChild<TftpClientWorker *>();
        QVERIFY(worker);
        worker->setServer(QHostAddress::LocalHost, server.localPort());
        widget.findChild<QLabel *>("lblFilePath")->setText(source.fileName());
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        QVERIFY(stop && upload);
        QVERIFY(!stop->isEnabled());
        upload->click();
        QVERIFY(stop->isEnabled());
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        QVERIFY(take(server, &port).startsWith(QByteArray::fromHex("0002")));
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040000"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server, &port), QByteArray::fromHex("00030001") + QByteArray(512, 'x'));

        stop->click();
        QVERIFY(!stop->isEnabled());
        QVERIFY(upload->isEnabled());
        QCOMPARE(widget.findChild<QLabel *>("label_result")->text(), QStringLiteral("已取消传输"));

        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040001"), QHostAddress::LocalHost, port) > 0);
        // Wait past the 2 s per-packet timer: no next block or stale retry should arrive.
        QTest::qWait(2200);
        QVERIFY(noUdpPayload(server));
    }

    void uploadAcrossSharedControls()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        QFile source(temp.filePath("sample.rbl"));
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(QByteArray(512, 'x')), qint64(512));
        source.close();

        TftpClientWidget widget(nullptr, temp.filePath("downloaded_logs"));
        auto *worker = widget.findChild<TftpClientWorker *>();
        QVERIFY(worker);
        worker->setServer(QHostAddress::LocalHost, server.localPort());
        widget.findChild<QLabel *>("lblFilePath")->setText(source.fileName());
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *result = widget.findChild<QLabel *>("label_result");
        QVERIFY(stop && upload && result);
        upload->click();
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        QVERIFY(take(server, &port).startsWith(QByteArray::fromHex("0002")));
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040000"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), QByteArray::fromHex("00030001") + QByteArray(512, 'x'));
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040001"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), QByteArray::fromHex("00030002"));
        QVERIFY(stop->isEnabled());
        QVERIFY(server.writeDatagram(QByteArray::fromHex("00040002"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(!stop->isEnabled());
        QVERIFY(result->text().contains("传输完成"));
    }

    void cancelIndexAcrossSharedControls()
    {
        exerciseDownload(Download::CancelIndex);
    }
    void repeatedLogBatch() { exerciseDownload(Download::Repeat); }
    void retryFailedLog() { exerciseDownload(Download::RetrySecond); }
    void cancelSecondLog() { exerciseDownload(Download::CancelSecond); }

private:
    enum class Download { CancelIndex, Repeat, RetrySecond, CancelSecond };

    void exerciseDownload(Download mode)
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));

        TftpClientWidget widget(nullptr, temp.filePath("downloaded_logs"));
        auto *worker = widget.findChild<TftpClientWorker *>();
        QVERIFY(worker);
        worker->setServer(QHostAddress::LocalHost, server.localPort());
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *choose = widget.findChild<QPushButton *>("btnSelectFile_2");
        auto *download = widget.findChild<QPushButton *>("btnDownloadSelectedLog");
        auto *upload = widget.findChild<QPushButton *>("btnSend");
        auto *result = widget.findChild<QLabel *>("label_result");
        QVERIFY(stop && choose && download && upload && result);
        QVERIFY(widget.isAncestorOf(stop));
        QVERIFY(!stop->isEnabled());
        QVERIFY(QDir().mkpath(temp.filePath("downloaded_logs")));
        QFile oldIndex(temp.filePath("downloaded_logs/index.txt"));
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

        stop->click();
        QVERIFY(!stop->isEnabled());
        QVERIFY(choose->isEnabled());
        QVERIFY(download->isEnabled());
        QVERIFY(upload->isEnabled());
        QCOMPARE(result->text(), QStringLiteral("已取消传输"));
        QVERIFY(oldIndex.open(QIODevice::ReadOnly));
        QCOMPARE(oldIndex.readAll(), QByteArray("keep old contents"));
        oldIndex.close();

        download->click();
        QTest::qWait(30);
        QVERIFY(!server.hasPendingDatagrams());
        QCOMPARE(result->text(), QStringLiteral("已取消传输"));
        QVERIFY(!widget.findChild<QTextEdit *>("logText")->toPlainText().contains("传输失败"));
    }

    void finishLogBatches(TftpClientWidget &widget, QUdpSocket &server, quint16 port,
                          const QDir &dir, Download mode)
    {
        auto *download = widget.findChild<QPushButton *>("btnDownloadSelectedLog");
        auto *stop = widget.findChild<QPushButton *>("btnStop");
        auto *result = widget.findChild<QLabel *>("label_result");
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
            dialog->accept();
        });
        picker.start(10);
        const QByteArray data = QByteArray::fromHex("00030001");
        const QByteArray ack = QByteArray::fromHex("00040001");
        QVERIFY(server.writeDatagram(data + "A.log\nB.log\n", local, port) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), ack);
        QVERIFY(result->text().contains(QStringLiteral("索引读取完成")));

        for (int pass = 1; pass <= 2; ++pass) {
            download->click();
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
                    if (mode == Download::CancelSecond) {
                        stop->click();
                        QCOMPARE(result->text(), QStringLiteral("已取消传输"));
                    } else {
                        QVERIFY(transfer.writeDatagram(QByteArray("\0\5\0\1missing\0", 12), local, port) > 0);
                        QTRY_VERIFY(download->isEnabled());
                        QVERIFY(!result->text().contains(QStringLiteral("日志下载完成")));
                    }
                    QVERIFY(file.open(QIODevice::ReadOnly));
                    QCOMPARE(file.readAll(), QByteArray("B.log1"));
                    file.close();
                    download->click();
                    if (mode == Download::CancelSecond) {
                        QVERIFY(!stop->isEnabled()); // Cancel cleared the selection.
                        QVERIFY(noUdpPayload(server));
                        return;
                    }
                    // A failed batch resumes at B, not A.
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
            QVERIFY(result->text().contains(QStringLiteral("日志下载完成，共2个")));
        }
    }
};

QTEST_MAIN(TransferWidgetTest)
#include "widget_test.moc"
