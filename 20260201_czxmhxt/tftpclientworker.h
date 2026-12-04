#ifndef TFTPCLIENTWORKER_H
#define TFTPCLIENTWORKER_H

#include <QObject>
#include <QFile>
#include <QSaveFile>
#include <memory>
#include <QHostAddress>
#include <QUdpSocket>
#include <QTimer>

enum class TftpOperation {
    None,
    ReadFile,   //GET
    WriteFile   //PUT
};

struct TftpJob {
    QString localPath;   //PUT: 本地文件路径; GET: 本地保存路径
    QString remotePath;  //远端路径
    TftpOperation op = TftpOperation::None;
};

class TftpClientWorker : public QObject {
    Q_OBJECT
public:
    explicit TftpClientWorker(QObject *parent = nullptr);
    ~TftpClientWorker() override;
    void setServer(const QHostAddress& ip, quint16 port);
    //PUT
    void startUpload(const QString& localFile, const QString& remoteFile);
    //GET
    void startDownload(const QString& remoteFile, const QString& localSavePath);

    void stop();
    void setMaxUploadBytes(qint64 bytes) { m_maxUploadBytes = bytes; }
    void setMaxDownloadBytes(qint64 bytes) { m_maxDownloadBytes = bytes; }

signals:
    void progressChanged(int percent);
    void logMessage(const QString& msg);
    void transferFinished(bool ok, const QString &reason = QString());

private slots:
    void onReadyRead();
    void onTimeout();

private:
    //PUT
    void sendWriteRequest();
    void sendDataBlock();
    void processAckPacket(const QByteArray& pkt);

    //GET
    void sendReadRequest();
    void processDataPacket(const QByteArray& pkt);
    void sendAck(quint16 block, bool retry = true);
    void failDownload(const QString &reason);

    void processErrorPacket(const QByteArray& pkt);

private:
#ifdef WIDETEMP_TFTP_LIBCURL
    struct CurlTransfer;
    void startCurlTransfer();
    void driveCurlTransfer();
    void finishCurlTransfer(bool ok, const QString &reason = QString());
    std::unique_ptr<CurlTransfer> m_curl;
    QTimer m_curlTimer;
#endif
    QUdpSocket m_socket;
    QHostAddress m_serverIp;
    quint16 m_serverPort = 69;

    QFile m_file;                   // PUT source
    std::unique_ptr<QSaveFile> m_downloadFile;
    bool m_downloadCommitted = false;
    quint16 m_blockNumber = 0;       //PUT: 当前已发送block; GET: 当前已接收block
    QByteArray m_lastDatagram;       //超时重发
    QTimer m_timeoutTimer;
    int m_retryCount = 0;
    static constexpr int PacketTimeoutMs = 2000;
    static constexpr int m_maxRetry = 5;
    bool m_receivedProgress = false;

    TftpJob m_currentJob;
    bool m_putLastBlockSent = false;  //PUT: 是否已发送最后一块(<512)

    qint64 m_maxUploadBytes = -1;     //-1 = unlimited
    qint64 m_maxDownloadBytes = -1;   //-1 = unlimited
    qint64 m_downloadedBytes = 0;     //GET累计已写入
};

#endif // TFTPCLIENTWORKER_H
