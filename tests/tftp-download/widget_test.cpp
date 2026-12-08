// SPDX-License-Identifier: GPL-3.0-or-later
#include "tftpclientwidget.h"
#include "udp_test_helpers.h"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkProxy>
#include <QPushButton>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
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
    void sharedStopIsAvailableInLayout()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));

#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
        QTest::failOnWarning(QRegularExpression(QStringLiteral("Could not parse stylesheet.*btnStop")));
#endif
        TftpClientWidget widget;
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
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        QFile source(temp.filePath("sample.rbl"));
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(QByteArray(600, 'x')), qint64(600));
        source.close();

        TftpClientWidget widget;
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
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        QFile source(temp.filePath("sample.rbl"));
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(QByteArray(512, 'x')), qint64(512));
        source.close();

        TftpClientWidget widget;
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
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const CurrentDirectoryGuard cwd;
        QVERIFY(QDir::setCurrent(temp.path()));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));

        TftpClientWidget widget;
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
        QFile oldIndex("downloaded_logs/index.txt");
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
};

QTEST_MAIN(TransferWidgetTest)
#include "widget_test.moc"
