// SPDX-License-Identifier: GPL-3.0-or-later
#include "tftpclientworker.h"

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
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        TftpClientWorker worker;
        QSignalSpy finished(&worker, &TftpClientWorker::transferFinished);
        worker.setServer(QHostAddress::LocalHost, server.localPort());
        worker.startDownload("log/test.txt", target);
        QTRY_VERIFY(server.hasPendingDatagrams());
        quint16 clientPort = 0;
        QVERIFY(take(server, &clientPort).startsWith(packet(1, 0).left(2)));
        const QByteArray payload(512, 'A');
        QVERIFY(server.writeDatagram(packet(3, 1, payload), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 1));
        QCOMPARE(readFile(target), QByteArray("previous contents"));
        QCOMPARE(finished.count(), 0);
        QVERIFY(server.writeDatagram(packet(3, 2, tail), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 2));
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.at(0).at(0).toBool(), true);
        QCOMPARE(readFile(target), payload + tail);

        QVERIFY(server.writeDatagram(packet(3, 2, tail), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_VERIFY(server.hasPendingDatagrams());
        QCOMPARE(take(server), packet(4, 2));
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
            else
                for (int i = 0; i < 6; ++i)
                    QVERIFY(QMetaObject::invokeMethod(&worker, "onTimeout", Qt::DirectConnection));
            QTRY_COMPARE(finished.count(), 1);
            QCOMPARE(finished.at(0).at(0).toBool(), false);
        }
        QCOMPARE(QFile::exists(target), existing);
        if (existing)
            QCOMPARE(readFile(target), QByteArray("keep this"));
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files | QDir::Hidden).size(), existing ? 1 : 0);
    }

    void commitFailureDoesNotAck()
    {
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
        QVERIFY(server.writeDatagram(packet(3, 1, "would-be contents"), QHostAddress::LocalHost, clientPort) > 0);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.at(0).at(0).toBool(), false);
        QVERIFY(QDir(target).exists());
        QVERIFY(!server.hasPendingDatagrams());
        QVERIFY(QDir(temp.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
    }
};

QTEST_GUILESS_MAIN(DownloadTest)
#include "download_test.moc"
