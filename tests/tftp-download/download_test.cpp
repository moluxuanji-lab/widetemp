// SPDX-License-Identifier: GPL-3.0-or-later
#include "tftpclientworker.h"
#include "udp_test_helpers.h"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QNetworkProxy>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUdpSocket>

namespace {
QByteArray packet(quint16 opcode, quint16 number, const QByteArray &payload = {})
{
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream << opcode << number;
    return bytes + payload;
}

QByteArray tftpError(quint16 number, const QByteArray &message)
{
    return packet(5, number, message + QByteArray(1, '\0'));
}

QByteArray take(QUdpSocket &socket, quint16 *port = nullptr)
{
    QByteArray bytes(qsizetype(socket.pendingDatagramSize()), '\0');
    if (socket.readDatagram(bytes.data(), bytes.size(), nullptr, port) != bytes.size())
        return {};
    return bytes;
}

bool writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size()
        && file.flush();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
}

class DownloadTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    }

    void success_data()
    {
        QTest::addColumn<QByteArray>("tail");
        QTest::newRow("short final block") << QByteArray("end");
        QTest::newRow("empty final block") << QByteArray();
    }

    void success()
    {
        QFETCH(QByteArray, tail);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QString target = temp.filePath("log.txt");
        QVERIFY(writeFile(target, "previous contents"));
        QUdpSocket listener, server;
        QVERIFY(listener.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy bytes(&worker, &TftpClientWorker::downloadBytesChanged);
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, listener.localPort());
        worker.startDownload("log/test.txt", target);
        QTRY_VERIFY(listener.hasPendingDatagrams());
        quint16 clientPort = 0;
        QCOMPARE(take(listener, &clientPort), QByteArray("\0\1log/test.txt\0octet\0", 21));
        const QByteArray payload(512, 'A');
        QVERIFY(server.writeDatagram(packet(3, 1, payload), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 1));
        QCOMPARE(readFile(target), QByteArray("previous contents"));
        QCOMPARE(finished.count(), 0);
        QVERIFY(!bytes.isEmpty());
        QCOMPARE(bytes.last().first().toLongLong(), 512LL);
        QVERIFY(server.writeDatagram(packet(3, 2, tail), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 2));
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.at(0).at(0).toBool(), true);
        QCOMPARE(readFile(target), payload + tail);

        QVERIFY(server.writeDatagram(packet(3, 2, tail), QHostAddress::LocalHost, clientPort) > 0);
        // libcurl releases the socket on success, with no final re-ACK grace.
        QTest::qWait(150);
        QVERIFY(noUdpPayload(server));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(readFile(target), payload + tail);
    }

    void interrupted_data()
    {
        QTest::addColumn<bool>("existing");
        QTest::addColumn<int>("failure");
        for (const bool existing : {false, true}) {
            for (int failure = 0; failure < 4; ++failure)
                QTest::newRow(qPrintable(QString("%1-%2").arg(existing).arg(failure))) << existing << failure;
        }
    }

    void interrupted()
    {
        QFETCH(bool, existing);
        QFETCH(int, failure);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QString target = temp.filePath("log.txt");
        if (existing)
            QVERIFY(writeFile(target, "keep this"));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.setMaxDownloadBytes(512);
        worker.startDownload("log/test.txt", target);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 clientPort = 0;
        take(server, &clientPort);
        QVERIFY(server.writeDatagram(packet(3, 1, QByteArray(512, 'B')), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 1));

        if (failure == 0) {
            worker.stop();
            QCOMPARE(finished.count(), 0); // Existing stop() remains silent.
        } else {
            if (failure == 1)
                QVERIFY(server.writeDatagram(packet(5, 1, QByteArray("gone\0", 5)), QHostAddress::LocalHost, clientPort) > 0);
            else if (failure == 2)
                QVERIFY(server.writeDatagram(packet(3, 2, "over limit"), QHostAddress::LocalHost, clientPort) > 0);
            QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 13500);
            QCOMPARE(finished.at(0).at(0).toBool(), false);
        }
        QCOMPARE(QFile::exists(target), existing);
        if (existing)
            QCOMPARE(readFile(target), QByteArray("keep this"));
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files | QDir::Hidden).size(), existing ? 1 : 0);
    }

    void noInitialResponseReportsUnreachableServer()
    {
        QTemporaryDir temp;
        const auto target = temp.filePath("log.txt");
        QVERIFY(writeFile(target, "old"));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.startDownload("log/test.txt", target);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 13500);
        QCOMPARE(finished.first().at(0).toBool(), false);
        QVERIFY(finished.first().at(1).toString().contains("服务器无初始响应"));
        QCOMPARE(readFile(target), QByteArray("old"));
    }

    void delayedInitialResponseRecovers()
    {
        QTemporaryDir temp;
        const auto target = temp.filePath("log.txt");
        QVERIFY(writeFile(target, "old"));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        QSignalSpy messages(&worker, &TftpClientWorker::logMessage);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.startDownload("log/test.txt", target);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 clientPort = 0;
        const auto request = take(server, &clientPort);

        // Wait for the real timer, not a direct timeout invocation.
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingDatagrams(), 6500);
        QCOMPARE(take(server), request);
        QCOMPARE(finished.count(), 0);
        QCOMPARE(readFile(target), QByteArray("old"));

        QVERIFY(server.writeDatagram(packet(3, 1, "new"), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 1));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(0).toBool(), true);
        QCOMPARE(readFile(target), QByteArray("new"));
    }

    void lostMidTransferAckComparison()
    {
        QTemporaryDir temp;
        const auto target = temp.filePath("log.txt");
        QVERIFY(writeFile(target, "old"));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.startDownload("log/test.txt", target);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 clientPort = 0;
        take(server, &clientPort);
        const auto data = packet(3, 1, QByteArray(512, 'x'));
        QVERIFY(server.writeDatagram(data, QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 1));

        // Keep the fixture silent after ACK1. Do not assume a local per-packet retry interval.
        QTest::qWait(3500);
        QVERIFY(!server.hasPendingDatagrams());
        QCOMPARE(finished.count(), 0);
        QCOMPARE(readFile(target), QByteArray("old"));

        // Recovery when the server resends DATA1 works for both variants.
        QVERIFY(server.writeDatagram(data, QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 1));
        QVERIFY(server.writeDatagram(packet(3, 2, "last"), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(0).toBool(), true);
        QCOMPARE(readFile(target), QByteArray(512, 'x') + "last");
    }

    void duplicateDataCannotExtendNoProgressDeadline()
    {
        QTemporaryDir temp;
        const auto target = temp.filePath("log.txt");
        QVERIFY(writeFile(target, "old"));
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy messages(&worker, &TftpClientWorker::logMessage);
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.startDownload("log/test.txt", target);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 clientPort = 0;
        take(server, &clientPort);
        const auto first = packet(3, 1, QByteArray(512, 'x'));
        QVERIFY(server.writeDatagram(first, QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 1));

        QTimer repeat;
        repeat.setInterval(75);
        connect(&repeat, &QTimer::timeout, &server, [&] {
            server.writeDatagram(first, QHostAddress::LocalHost, clientPort);
        });
        connect(&server, &QUdpSocket::readyRead, &server, [&] {
            while (server.hasPendingDatagrams())
                take(server);
        });
        repeat.start();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 13500);
        repeat.stop();
        QCOMPARE(finished.first().at(0).toBool(), false);
        QVERIFY(messages.last().at(0).toString().contains("传输中断"));
        QCOMPARE(finished.first().at(1).toString(), messages.last().at(0).toString());
        QCOMPARE(readFile(target), QByteArray("old"));
    }

    void commitFailureAckOrdering_data()
    {
        QTest::addColumn<QByteArray>("finalPayload");
        QTest::newRow("short final block") << QByteArray("would-be contents");
        QTest::newRow("empty final block") << QByteArray();
    }

    void commitFailureAckOrdering()
    {
        QFETCH(QByteArray, finalPayload);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QString target = temp.filePath("log.txt");
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.startDownload("log/test.txt", target);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 clientPort = 0;
        take(server, &clientPort);

        // An external destination change makes replacing it at commit impossible.
        QVERIFY(QDir().mkdir(target));
        QVERIFY(server.writeDatagram(packet(3, 1, finalPayload), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.at(0).at(0).toBool(), false);
        QVERIFY(QDir(target).exists());
        QVERIFY(finished.first().at(1).toString().contains("保存下载文件失败"));
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 1));
        QVERIFY(QDir(temp.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
    }

    void uploadCheckPrecedesWriteAndPinsDestination()
    {
        QUdpSocket server, transfer, other;
        for (auto *socket : {&server, &transfer, &other})
            QVERIFY(socket->bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.startUploadData("image", "app.rbl", TftpClientWorker::UploadCheck::ReadIndex);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        const QByteArray rrq("\0\1log/index.txt\0octet\0", 22);
        QCOMPARE(take(server, &port), rrq);
        worker.setServer(QHostAddress::LocalHost, other.localPort());
        // Drop the first response. Only the harmless read may repeat.
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingDatagrams(), 7000);
        QCOMPARE(take(server, &port), rrq);
        QVERIFY(transfer.writeDatagram(packet(3, 1, "list"), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(transfer.hasPendingDatagrams());
        QCOMPARE(take(transfer), packet(4, 1));
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server, &port), QByteArray("\0\2app.rbl\0octet\0", 16));
        QVERIFY(!other.hasPendingDatagrams());
        QCOMPARE(finished.count(), 0);
        QVERIFY(transfer.writeDatagram(packet(4, 0), QHostAddress::LocalHost, port) > 0);
        QTRY_VERIFY(transfer.hasPendingDatagrams());
        QCOMPARE(take(transfer), packet(3, 1, "image"));
        QVERIFY(transfer.writeDatagram(packet(4, 1), QHostAddress::LocalHost, port) > 0);
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(finished.first().first().toBool());
    }

    void uploadCheckErrorStillStartsWrite_data()
    {
        QTest::addColumn<int>("errorCode");
        QTest::newRow("not-found") << 1;
        QTest::newRow("access-violation") << 2;
        QTest::newRow("illegal-operation") << 4;
    }

    void uploadCheckErrorStillStartsWrite()
    {
        QFETCH(int, errorCode);
        QUdpSocket server, transfer;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        QVERIFY(transfer.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.startUploadData("image", "app.rbl", TftpClientWorker::UploadCheck::ReadIndex);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 clientPort = 0;
        QCOMPARE(take(server, &clientPort), QByteArray("\0\1log/index.txt\0octet\0", 22));
        QVERIFY(transfer.writeDatagram(tftpError(quint16(errorCode), "denied"),
                                       QHostAddress::LocalHost, clientPort) > 0);

        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 transferPort = 0;
        QCOMPARE(take(server, &transferPort), QByteArray("\0\2app.rbl\0octet\0", 16));
        QVERIFY(transfer.writeDatagram(packet(4, 0), QHostAddress::LocalHost, transferPort) > 0);
        QTRY_VERIFY(transfer.hasPendingDatagrams());
        quint16 dataPort = 0;
        QCOMPARE(take(transfer, &dataPort), packet(3, 1, "image"));
        QVERIFY(transfer.writeDatagram(packet(4, 1), QHostAddress::LocalHost, dataPort) > 0);
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(finished.first().first().toBool());
    }

    void uploadCheckNoResponseTimesOutWithoutWriting()
    {
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.startUploadData("image", "app.rbl", TftpClientWorker::UploadCheck::ReadIndex);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 clientPort = 0;
        QCOMPARE(take(server, &clientPort), QByteArray("\0\1log/index.txt\0octet\0", 22));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 16000);
        QCOMPARE(finished.first().first().toBool(), false);
        QVERIFY(finished.first().at(1).toString().contains(QStringLiteral("服务器无初始响应")));
        while (server.hasPendingDatagrams()) {
            const auto request = take(server);
            QVERIFY(request.isEmpty() || request.at(0) != '\0' || request.size() < 2 || request.at(1) != 2);
        }
    }

    void pinnedUploadRetriesOnEphemeralPort()
    {
        QUdpSocket blocker, server;
        QVERIFY(blocker.bind(QHostAddress::AnyIPv4, quint16(0), QAbstractSocket::DontShareAddress));
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        QSignalSpy logs(&worker, &TftpClientWorker::logMessage);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.setPinnedLocalPort(blocker.localPort(), 1);
        const QByteArray image = QByteArray(512, char(0xA5)) + QByteArray("\0end", 4);
        worker.startUploadData(image, "app.rbl");
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 port = 0;
        QCOMPARE(take(server, &port), QByteArray("\0\2app.rbl\0octet\0", 16));
        QVERIFY(port && port != blocker.localPort());
        for (int block = 0; block <= 2; ++block) {
            QVERIFY(server.writeDatagram(packet(4, block), QHostAddress::LocalHost, port) > 0);
            if (block < 2) {
                QTRY_VERIFY(server.hasPendingDatagrams());
                QCOMPARE(take(server), packet(3, block + 1, image.mid(512 * block, 512)));
            }
        }
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(finished.first().first().toBool());
        bool retried = false;
        for (const auto &entry : logs)
            retried |= entry.first().toString().contains(QStringLiteral("回退"));
        QVERIFY(retried);
    }

    void pinnedLocalPortExhaustionFallsBackToEphemeral()
    {
        QUdpSocket blocker;
        QVERIFY(blocker.bind(QHostAddress::AnyIPv4, quint16(0), QAbstractSocket::DontShareAddress));
        const quint16 busyPort = blocker.localPort();
        QVERIFY(busyPort != 0);

        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString target = temp.filePath("fallback.txt");

        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        QSignalSpy logs(&worker, &TftpClientWorker::logMessage);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.setPinnedLocalPort(busyPort, 1);
        worker.startDownload("log/test.txt", target);

        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 clientPort = 0;
        const QByteArray rrq = take(server, &clientPort);
        QCOMPARE(rrq, QByteArray("\0\1log/test.txt\0octet\0", 21));
        QVERIFY(clientPort != busyPort);

        QVERIFY(server.writeDatagram(packet(3, 1, "fallback-ok"), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.at(0).at(0).toBool(), true);
        QCOMPARE(finished.at(0).at(1).toString(), QString());
        QCOMPARE(readFile(target), QByteArray("fallback-ok"));

        bool sawFallbackLog = false;
        for (const auto &entry : logs)
            sawFallbackLog |= entry.at(0).toString().contains(QStringLiteral("回退"));
        QVERIFY(sawFallbackLog);
    }
};

QTEST_GUILESS_MAIN(DownloadTest)
#include "download_test.moc"
