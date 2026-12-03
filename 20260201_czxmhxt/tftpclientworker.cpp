#include "tftpclientworker.h"
#include <QDataStream>
#include <QString>

static quint16 readBE16(const QByteArray& b, int off) {
    return (quint16(quint8(b[off])) << 8) | quint16(quint8(b[off + 1]));
}

TftpClientWorker::TftpClientWorker(QObject *parent)
    : QObject(parent)
{
    connect(&m_socket, &QUdpSocket::readyRead, this, &TftpClientWorker::onReadyRead);
    connect(&m_timeoutTimer, &QTimer::timeout, this, &TftpClientWorker::onTimeout);
}

void TftpClientWorker::setServer(const QHostAddress &ip, quint16 port) {
    m_serverIp = ip;
    m_serverPort = port;
}

void TftpClientWorker::startUpload(const QString &localFile, const QString &remoteFile) {
    stop();

    m_currentJob.localPath = localFile;
    m_currentJob.remotePath = remoteFile;
    m_currentJob.op = TftpOperation::WriteFile;

    m_file.setFileName(localFile);
    if (!m_file.open(QIODevice::ReadOnly)) {
        emit logMessage("无法打开文件: " + localFile);
        emit transferFinished(false);
        return;
    }
    //上传大小限制（本地文件大小可直接获知）
    if (m_maxUploadBytes >= 0 && m_file.size() > m_maxUploadBytes) {
        emit logMessage(QString("上传文件过大：%1 bytes，最大允许：%2 bytes")
                            .arg(m_file.size()).arg(m_maxUploadBytes));
        m_file.close();
        emit transferFinished(false);
        return;
    }

    m_blockNumber = 0;
    m_putLastBlockSent = false;
    m_retryCount = 0;
    sendWriteRequest();
}

void TftpClientWorker::startDownload(const QString &remoteFile, const QString &localSavePath) {
    stop();

    m_currentJob.localPath = localSavePath;
    m_currentJob.remotePath = remoteFile;
    m_currentJob.op = TftpOperation::ReadFile;
    m_file.setFileName(localSavePath);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {

        emit logMessage("无法创建本地文件: " + localSavePath);
        emit transferFinished(false);
        return;
    }
    m_downloadedBytes = 0;
    m_blockNumber = 0;  //期待从 block=1 开始
    m_retryCount = 0;

    sendReadRequest();
}

void TftpClientWorker::stop() {
    m_timeoutTimer.stop();
    m_socket.abort();

    if (m_file.isOpen())
        m_file.close();
    m_lastDatagram.clear();
    m_retryCount = 0;
    m_blockNumber = 0;
    m_downloadedBytes = 0;
    m_currentJob = TftpJob{};
    m_putLastBlockSent = false;
}

void TftpClientWorker::sendWriteRequest() {
    QByteArray pkt;
    QDataStream ds(&pkt, QIODevice::WriteOnly);
    ds.setByteOrder(QDataStream::BigEndian);
    ds << quint16(2); // WRQ
    pkt.append(m_currentJob.remotePath.toUtf8());
    pkt.append('\0');
    pkt.append("octet");
    pkt.append('\0');

    m_lastDatagram = pkt;
    m_socket.writeDatagram(pkt, m_serverIp, m_serverPort);
    emit logMessage(QString("发送WRQ: %1 -> %2").arg(m_currentJob.localPath, m_currentJob.remotePath));
    m_timeoutTimer.start(2000);
}

void TftpClientWorker::sendReadRequest() {
    QByteArray pkt;
    QDataStream ds(&pkt, QIODevice::WriteOnly);
    ds.setByteOrder(QDataStream::BigEndian);
    ds << quint16(1); // RRQ

    pkt.append(m_currentJob.remotePath.toUtf8());
    pkt.append('\0');
    pkt.append("octet");
    pkt.append('\0');

    m_lastDatagram = pkt;
    m_socket.writeDatagram(pkt, m_serverIp, m_serverPort);
    emit logMessage(QString("发送RRQ: %1 -> %2").arg(m_currentJob.remotePath, m_currentJob.localPath));
    m_timeoutTimer.start(2000);
}

void TftpClientWorker::sendDataBlock() {
    //PUT：发送下一块 DATA（包括最后一块 <512 bytes）
    QByteArray chunk = m_file.read(512);
    m_blockNumber++;

    QByteArray pkt;
    QDataStream ds(&pkt, QIODevice::WriteOnly);
    ds.setByteOrder(QDataStream::BigEndian);
    ds << quint16(3);             // DATA
    ds << quint16(m_blockNumber); // block
    pkt.append(chunk);

    m_lastDatagram = pkt;
    m_socket.writeDatagram(pkt, m_serverIp, m_serverPort);
    int percent = (m_file.size() > 0)
                      ? int(double(m_file.pos()) / double(m_file.size()) * 100.0)
                      : 100;
    emit progressChanged(percent);
    emit logMessage(QString("发送DATA #%1 (%2 bytes)")
                        .arg(m_blockNumber)
                        .arg(chunk.size()));
    if (chunk.size() < 512) {
        //最后一块（包括空文件时 chunk.size()==0）
        m_putLastBlockSent = true;
    }
    m_timeoutTimer.start(2000);
}

void TftpClientWorker::sendAck(quint16 block) {
    QByteArray pkt;
    QDataStream ds(&pkt, QIODevice::WriteOnly);
    ds.setByteOrder(QDataStream::BigEndian);
    ds << quint16(4);   // ACK
    ds << quint16(block);

    m_lastDatagram = pkt;
    m_socket.writeDatagram(pkt, m_serverIp, m_serverPort);
    m_timeoutTimer.start(2000);
}

void TftpClientWorker::onReadyRead() {
    while (m_socket.hasPendingDatagrams()) {
        QByteArray pkt;
        pkt.resize(int(m_socket.pendingDatagramSize()));
        QHostAddress sender;
        quint16 port = 0;
        m_socket.readDatagram(pkt.data(), pkt.size(), &sender, &port);

        if (pkt.size() < 4) return;

        //TFTP服务器响应后会换端口(TID)，必须跟随
        m_serverIp = sender;
        m_serverPort = port;

        quint16 opcode = readBE16(pkt, 0);
        switch (opcode) {
        case 4: //ACK
            processAckPacket(pkt);
            break;
        case 3: //DATA
            processDataPacket(pkt);
            break;
        case 5: //ERROR
            processErrorPacket(pkt);
            break;
        default:
            emit logMessage(QString("未知TFTP opcode=%1").arg(opcode));
            break;
        }
    }
}

void TftpClientWorker::processAckPacket(const QByteArray &pkt) {
    if (m_currentJob.op != TftpOperation::WriteFile) return;

    quint16 ackBlock = readBE16(pkt, 2);
    //WRQ的ACK为 block=0
    if (ackBlock == 0 && m_blockNumber == 0) {
        m_retryCount = 0;
        emit logMessage("收到ACK(0)，开始发送文件DATA");
        sendDataBlock();
        return;
    }
    //DATA ACK
    if (ackBlock == m_blockNumber) {
        m_retryCount = 0;

        if (m_putLastBlockSent) {
            emit logMessage("收到最后块ACK，上传完成");
            m_timeoutTimer.stop();
            m_file.close();
            emit progressChanged(100);
            emit transferFinished(true);
            return;
        }
        sendDataBlock();
    } else {
        emit logMessage(QString("收到ACK #%1，当前块号%2").arg(ackBlock).arg(m_blockNumber));
    }
}

void TftpClientWorker::processDataPacket(const QByteArray &pkt) {
    if (m_currentJob.op != TftpOperation::ReadFile) return;
    quint16 block = readBE16(pkt, 2);
    QByteArray data = pkt.mid(4);
    //期望 block = m_blockNumber + 1
    if (block == quint16(m_blockNumber + 1)) {
        //下载大小限制（远端大小未知，只能累计判断）
        if (m_maxDownloadBytes >= 0 &&
            (m_downloadedBytes + data.size()) > m_maxDownloadBytes) {
            emit logMessage(QString("下载超过限制：当前%1 + 本块%2 > 最大%3，终止下载")
                                .arg(m_downloadedBytes)
                                .arg(data.size())
                                .arg(m_maxDownloadBytes));

            m_timeoutTimer.stop();
            if (m_file.isOpen()) m_file.close();
            emit transferFinished(false);
            return;
        }

        m_file.write(data);
        m_downloadedBytes += data.size();
        m_blockNumber = block;
        m_retryCount = 0;
        emit logMessage(QString("收到DATA #%1 (%2 bytes)").arg(block).arg(data.size()));
        sendAck(block);

        //最后一块：<512
        if (data.size() < 512) {
            emit logMessage("下载完成（收到最后块）");
            m_timeoutTimer.stop();
            m_file.close();
            emit progressChanged(100);
            emit transferFinished(true);
        }
    } else if (block == m_blockNumber) {
        //重复包，重发ACK
        emit logMessage(QString("收到重复DATA #%1，重发ACK").arg(block));
        sendAck(block);
    } else {
        emit logMessage(QString("DATA块号异常: 收到%1，期望%2")
                            .arg(block)
                            .arg(m_blockNumber + 1));
    }
}

void TftpClientWorker::processErrorPacket(const QByteArray &pkt) {
    quint16 errCode = readBE16(pkt, 2);
    QByteArray errMsg = pkt.mid(4);
    int z = errMsg.indexOf('\0');
    if (z >= 0) errMsg = errMsg.left(z);

    emit logMessage(QString("TFTP错误 %1: %2").arg(errCode).arg(QString::fromUtf8(errMsg)));
    m_timeoutTimer.stop();
    if (m_file.isOpen()) m_file.close();
    emit transferFinished(false);
}

void TftpClientWorker::onTimeout() {
    if (m_retryCount++ >= m_maxRetry) {
        emit logMessage("重试次数超限，终止传输");
        m_timeoutTimer.stop();
        if (m_file.isOpen()) m_file.close();
        emit transferFinished(false);
        return;
    }
    emit logMessage("超时，重发上一个包");
    if (!m_lastDatagram.isEmpty()) {
        m_socket.writeDatagram(m_lastDatagram, m_serverIp, m_serverPort);
        m_timeoutTimer.start(2000);
    }
}
