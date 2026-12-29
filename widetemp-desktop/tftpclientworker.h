#ifndef TFTPCLIENTWORKER_H
#define TFTPCLIENTWORKER_H

#include <QObject>
#include <QBuffer>
#include <QFile>
#include <QSaveFile>
#include <memory>
#include <QHostAddress>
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
    enum class UploadCheck { Direct, ReadIndex };
    void startUploadData(const QByteArray& data, const QString& remoteFile,
                         UploadCheck check = UploadCheck::Direct);
    //GET
    void startDownload(const QString& remoteFile, const QString& localSavePath);

    void stop();
    void setMaxUploadBytes(qint64 bytes) { m_maxUploadBytes = bytes; }
    void setMaxDownloadBytes(qint64 bytes) { m_maxDownloadBytes = bytes; }
    void setPinnedLocalPort(quint16 port, quint16 range = 1);

signals:
    void progressChanged(int percent);
    void downloadBytesChanged(qint64 bytes);
    void logMessage(const QString& msg);
    void transferFinished(bool ok, const QString &reason = QString());

private:
    struct CurlTransfer;
    void startCurlTransfer(bool allowPinnedLocalPort = true);
    void driveCurlTransfer();
    void finishCurlTransfer(bool ok, const QString &reason = QString());
    std::unique_ptr<CurlTransfer> m_curl;
    QTimer m_curlTimer;
    QHostAddress m_serverIp;
    quint16 m_serverPort = 69;

    QFile m_file;                   // PUT source
    QBuffer m_uploadBuffer;         // PUT validated in-memory snapshot
    std::unique_ptr<QSaveFile> m_downloadFile;
    static constexpr long StartupTimeoutMs = 12000L;
    static constexpr long InactivityTimeoutMs = 12000L;
    TftpJob m_currentJob;
    bool m_checkingUpload = false;

    qint64 m_maxUploadBytes = -1;     //-1 = unlimited
    qint64 m_maxDownloadBytes = -1;   //-1 = unlimited
    qint64 m_downloadedBytes = 0;     //GET累计已写入
    quint16 m_pinnedLocalPort = 0;
    quint16 m_pinnedLocalPortRange = 0;
};

#endif // TFTPCLIENTWORKER_H
