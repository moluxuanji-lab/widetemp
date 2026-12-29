#include "tftpclientworker.h"
#include <curl/curl.h>

#include <QElapsedTimer>
#include <QUrl>
#include <algorithm>
#include <cstring>
#include <limits>

struct TftpClientWorker::CurlTransfer {
    explicit CurlTransfer(TftpClientWorker &owner) : worker(owner) {}
    ~CurlTransfer()
    {
        if (attached)
            curl_multi_remove_handle(multi, easy);
        if (easy)
            curl_easy_cleanup(easy);
        if (multi)
            curl_multi_cleanup(multi);
    }

    static size_t receive(char *data, size_t size, size_t nmemb, void *userData)
    {
        auto &t = *static_cast<CurlTransfer *>(userData);
        const auto bytes = size * nmemb; // libcurl byte callback, size is 1
        const auto n = qint64(bytes);
        auto &w = t.worker;
        if (w.m_maxDownloadBytes >= 0 && n > w.m_maxDownloadBytes - w.m_downloadedBytes) {
            t.localError = w.tr("下载超过大小限制");
            return CURL_WRITEFUNC_ERROR;
        }
        if (n > std::numeric_limits<qint64>::max() - w.m_downloadedBytes ||
            w.m_downloadFile->write(data, n) != n) {
            t.localError = w.tr("写入下载临时文件失败：%1").arg(w.m_downloadFile->errorString());
            return CURL_WRITEFUNC_ERROR;
        }
        w.m_downloadedBytes += n;
        if (n > 0)
            t.madeProgress();
        return bytes;
    }

    static size_t supply(char *data, size_t size, size_t nmemb, void *userData)
    {
        auto &t = *static_cast<CurlTransfer *>(userData);
        // libcurl TFTP advances this read only after the preceding block was
        // ACKed. A resend reuses libcurl's previous buffer, not this callback.
        if (t.supplied == 0 && !t.responded) {
            t.madeProgress(); // first read means the server accepted the WRQ
        } else if (t.supplied > t.acked) {
            t.acked = t.supplied;
            t.madeProgress();
        }
        const qint64 want = std::min<qint64>(qint64(size * nmemb), t.uploadSize - t.supplied);
        const bool fromFile = t.worker.m_file.isOpen();
        QIODevice *source = fromFile
            ? static_cast<QIODevice *>(&t.worker.m_file)
            : static_cast<QIODevice *>(&t.worker.m_uploadBuffer);
        const qint64 n = source->read(data, want);
        if (n != want) {
            t.localError = fromFile
                ? t.worker.tr("读取上传文件失败，文件可能在传输过程中更改")
                : t.worker.tr("读取上传数据快照失败");
            return CURL_READFUNC_ABORT;
        }
        t.supplied += n;
        return size_t(n);
    }

    void madeProgress() {
        if (!responded)
            responded = true;
        lastProgress.restart();
    }

    TftpClientWorker &worker;
    CURLM *multi = nullptr;
    CURL *easy = nullptr;
    QElapsedTimer lastProgress;
    bool attached = false;
    bool responded = false;
    bool usedPinnedLocalPort = false;
    quint16 pinnedPort = 0;
    quint16 pinnedRange = 0;
    QString localError;
    qint64 uploadSize = 0;
    qint64 supplied = 0;
    qint64 acked = 0;
    int emittedPercent = 0;
    qint64 reportedBytes = 0;
};

TftpClientWorker::TftpClientWorker(QObject *parent)
    : QObject(parent)
{
    m_curlTimer.setInterval(20);
    m_curlTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_curlTimer, &QTimer::timeout, this, &TftpClientWorker::driveCurlTransfer);

}

TftpClientWorker::~TftpClientWorker() = default;

void TftpClientWorker::setServer(const QHostAddress &ip, quint16 port) {
    // A preflight and its subsequent WRQ must use the confirmed endpoint.
    if (m_curl)
        return;
    m_serverIp = ip;
    m_serverPort = port;
}

void TftpClientWorker::setPinnedLocalPort(quint16 port, quint16 range) {
    m_pinnedLocalPort = port;
    m_pinnedLocalPortRange = range;
}

void TftpClientWorker::startUpload(const QString &localFile, const QString &remoteFile) {
    stop();

    m_currentJob.localPath = localFile;
    m_currentJob.remotePath = remoteFile;
    m_currentJob.op = TftpOperation::WriteFile;

    m_file.setFileName(localFile);
    if (!m_file.open(QIODevice::ReadOnly)) {
        finishCurlTransfer(false, tr("无法打开文件: %1").arg(localFile));
        return;
    }
    //上传大小限制（本地文件大小可直接获知）
    if (m_maxUploadBytes >= 0 && m_file.size() > m_maxUploadBytes) {
        finishCurlTransfer(false, tr("上传文件过大：%1 bytes，最大允许：%2 bytes")
                           .arg(m_file.size()).arg(m_maxUploadBytes));
        return;
    }

    startCurlTransfer();
}

void TftpClientWorker::startUploadData(const QByteArray &data, const QString &remoteFile,
                                       UploadCheck check) {
    stop();

    m_currentJob.localPath.clear();
    m_currentJob.remotePath = remoteFile;
    m_currentJob.op = TftpOperation::WriteFile;

    if (m_maxUploadBytes >= 0 && data.size() > m_maxUploadBytes) {
        finishCurlTransfer(false, tr("上传文件过大：%1 bytes，最大允许：%2 bytes")
                           .arg(data.size()).arg(m_maxUploadBytes));
        return;
    }
    m_checkingUpload = check == UploadCheck::ReadIndex;
    m_uploadBuffer.setData(data);
    if (!m_uploadBuffer.open(QIODevice::ReadOnly)) {
        finishCurlTransfer(false, tr("无法打开上传数据缓存"));
        return;
    }
    startCurlTransfer();
}

void TftpClientWorker::startDownload(const QString &remoteFile, const QString &localSavePath) {
    stop();

    m_currentJob.localPath = localSavePath;
    m_currentJob.remotePath = remoteFile;
    m_currentJob.op = TftpOperation::ReadFile;
    m_downloadFile.reset(new QSaveFile(localSavePath));
    m_downloadFile->setDirectWriteFallback(false);
    if (!m_downloadFile->open(QIODevice::WriteOnly)) {
        finishCurlTransfer(false, QString("无法创建下载临时文件: %1 (%2)")
                         .arg(localSavePath, m_downloadFile->errorString()));
        return;
    }
    m_downloadedBytes = 0;
    startCurlTransfer();
}

void TftpClientWorker::stop() {
    m_curlTimer.stop();
    m_curl.reset(); // destroy curl handles before closing callback files
    m_uploadBuffer.close();
    m_uploadBuffer.setData(QByteArray());
    m_downloadFile.reset();
    m_file.close();
    m_downloadedBytes = 0;
    m_checkingUpload = false;
    m_currentJob = TftpJob{};
}

void TftpClientWorker::startCurlTransfer(bool allowPinnedLocalPort)
{
    // Intentionally process-lifetime: no global cleanup while a Qt worker may
    // still be alive. First call occurs on the Qt application thread.
    static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) {
        finishCurlTransfer(false, tr("无法初始化 libcurl"));
        return;
    }

    const auto *info = curl_version_info(CURLVERSION_NOW);
    const auto protocols = info ? info->protocols : nullptr;
    bool supportsTftp = false;
    for (auto protocol = protocols; protocol && *protocol; ++protocol)
        supportsTftp = supportsTftp || std::strcmp(*protocol, "tftp") == 0;
    if (!supportsTftp) {
        finishCurlTransfer(false, tr("当前 libcurl 构建未启用 TFTP"));
        return;
    }

    // On a new Windows executable path, allow the firewall prompt and the
    // first server transfer port to be exercised before acquiring a writer.
    const QString path = m_checkingUpload ? QStringLiteral("log/index.txt") : m_currentJob.remotePath;
    const auto filename = path.toUtf8();
    if (m_serverIp.protocol() != QAbstractSocket::IPv4Protocol ||
        m_serverPort == 0 || filename.isEmpty() || filename.contains('\0') || filename.size() > 507) {
        finishCurlTransfer(false, tr("libcurl TFTP 需要有效 IPv4、端口和文件名"));
        return;
    }
    // Encode the filename, not the server/authority. Preserve existing '/'
    // request prefixes and literal '%' without URL normalization.
    const QByteArray url = QByteArray("tftp://") + m_serverIp.toString().toLatin1() + ':' +
        QByteArray::number(m_serverPort) + '/' + QUrl::toPercentEncoding(path, "/");
    m_curl = std::make_unique<CurlTransfer>(*this);
    auto &t = *m_curl;
    t.multi = curl_multi_init();
    t.easy = curl_easy_init();
    bool setup = t.multi && t.easy;
    const auto set = [&setup, &t](CURLoption option, auto value) {
        if (setup && curl_easy_setopt(t.easy, option, value) != CURLE_OK)
            setup = false;
    };

    set(CURLOPT_URL, url.constData());
    set(CURLOPT_PROTOCOLS_STR, "tftp");
    set(CURLOPT_PROXY, "");
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_PATH_AS_IS, 1L);
    set(CURLOPT_TFTP_NO_OPTIONS, 1L);
    quint16 pinnedPort = 0;
    quint16 pinnedRange = 0;
    if (allowPinnedLocalPort && m_pinnedLocalPort != 0 && m_pinnedLocalPortRange != 0) {
        pinnedPort = m_pinnedLocalPort;
        pinnedRange = m_pinnedLocalPortRange;
    }
#ifdef Q_OS_WIN
    // Windows Firewall can raise its native authorization dialog when the
    // actual UDP transfer socket binds a nonzero local port. Try a bounded
    // high-port range instead of creating a listener or modifying rules.
    // Loopback tests and the other platforms retain their ephemeral binding.
    else if (allowPinnedLocalPort && !m_serverIp.isLoopback()) {
        pinnedPort = 49152;
        pinnedRange = 32;
    }
#endif
    if (pinnedPort != 0 && pinnedRange != 0) {
        set(CURLOPT_LOCALPORT, long(pinnedPort));
        set(CURLOPT_LOCALPORTRANGE, long(pinnedRange));
        t.usedPinnedLocalPort = true;
        t.pinnedPort = pinnedPort;
        t.pinnedRange = pinnedRange;
    }
    set(CURLOPT_CONNECTTIMEOUT_MS, StartupTimeoutMs);
    // Deliberately no whole-transfer timeout. The Qt monotonic progress
    // deadline below bounds a stall without capping an active large download.
    if (m_checkingUpload) {
        // Discard probe data. Never publish an index, change upload progress,
        // or extend the startup deadline for an unbounded response.
        set(CURLOPT_WRITEFUNCTION, +[](char *, size_t size, size_t count, void *) -> size_t {
            return size * count;
        });
    } else if (m_currentJob.op == TftpOperation::ReadFile) {
        set(CURLOPT_WRITEFUNCTION, &CurlTransfer::receive);
        set(CURLOPT_WRITEDATA, &t);
    } else {
        t.uploadSize = m_file.isOpen() ? m_file.size() : m_uploadBuffer.size();
        set(CURLOPT_UPLOAD, 1L);
        set(CURLOPT_INFILESIZE_LARGE, curl_off_t(t.uploadSize));
        set(CURLOPT_READFUNCTION, &CurlTransfer::supply);
        set(CURLOPT_READDATA, &t);
    }

    if (!setup || curl_multi_add_handle(t.multi, t.easy) != CURLM_OK) {
        finishCurlTransfer(false, tr("无法配置 libcurl TFTP"));
        return;
    }
    t.attached = true;
    t.lastProgress.start();
    m_curlTimer.start();
    emit logMessage(m_checkingUpload ? tr("正在检查 TFTP 回包，尚未请求写入固件。")
                                     : tr("使用 libcurl TFTP：%1").arg(path));
}

void TftpClientWorker::driveCurlTransfer()
{
    if (!m_curl)
        return;
    auto &t = *m_curl;
    auto timeout = [this, &t] {
        return t.responded
            ? tr("传输中断：未收到下一有效数据块或确认")
#ifdef Q_OS_WIN
            : tr("服务器无初始响应：请检查设备、维护网口连线及 Windows 防火墙。若系统弹出访问请求，请确认后重试。");
#else
            : tr("服务器无初始响应：请检查设备和维护网口连线");
#endif
    };

    if (t.lastProgress.elapsed() >= (t.responded ? InactivityTimeoutMs : StartupTimeoutMs)) {
        finishCurlTransfer(false, timeout());
        return;
    }

    int running = 0;
    auto code = curl_multi_perform(t.multi, &running);
    if (code != CURLM_OK) {
        finishCurlTransfer(false, tr("libcurl TFTP 执行失败：%1")
                               .arg(QString::fromLatin1(curl_multi_strerror(code))));
        return;
    }
    // RRQ has no tsize. Coalesce received blocks per event-loop tick.
    if (m_currentJob.op == TftpOperation::ReadFile && t.reportedBytes != m_downloadedBytes) {
        t.reportedBytes = m_downloadedBytes;
        emit downloadBytesChanged(m_downloadedBytes);
        if (m_curl.get() != &t) return;
    }
    int pending = 0;
    while (auto *message = curl_multi_info_read(t.multi, &pending)) {
        if (message->msg != CURLMSG_DONE)
            continue;
        const auto result = message->data.result;
        // A missing/denied index is also a reply. Log access is not required
        // for firmware maintenance. The upload still needs its own ACK 0.
        if (m_checkingUpload && (result == CURLE_OK || result == CURLE_TFTP_NOTFOUND ||
                                 result == CURLE_TFTP_PERM || result == CURLE_TFTP_ILLEGAL)) {
            m_curlTimer.stop();
            const bool pinned = t.usedPinnedLocalPort;
            m_curl.reset();
            m_checkingUpload = false;
            startCurlTransfer(pinned);
            return;
        }
        if (result != CURLE_OK) {
            if (result == CURLE_INTERFACE_FAILED && t.usedPinnedLocalPort && !t.responded
                && m_downloadedBytes == 0 && t.supplied == 0) {
                const quint16 startPort = t.pinnedPort;
                const quint16 endPort = quint16(t.pinnedPort + t.pinnedRange - 1);
                m_curlTimer.stop();
                m_curl.reset();
                if (m_file.isOpen())
                    m_file.seek(0);
                else if (m_uploadBuffer.isOpen())
                    m_uploadBuffer.seek(0);
                emit logMessage(tr("本地端口区间 %1–%2 已被占用，回退到系统自动分配端口重试")
                                    .arg(startPort).arg(endPort));
                startCurlTransfer(false);
                return;
            }
            const bool rejectedWrite = !m_checkingUpload && m_currentJob.op == TftpOperation::WriteFile &&
                !t.responded && result == CURLE_TFTP_ILLEGAL;
            const QString reason = rejectedWrite
                ? tr("设备拒绝写请求，尚未发送固件数据。请核对目标路径，等待设备释放上一次传输后再试。")
                : result == CURLE_OPERATION_TIMEDOUT ? timeout()
                : !t.localError.isEmpty() ? t.localError
                : tr("TFTP 错误：%1").arg(QString::fromLatin1(curl_easy_strerror(result)));
            finishCurlTransfer(false, reason);
        } else if (m_currentJob.op == TftpOperation::ReadFile && !m_downloadFile->commit()) {
            // libcurl owns the final ACK, which may already be on the wire.
            // Publication is still atomic and UI must never show false success.
            finishCurlTransfer(false, tr("保存下载文件失败：%1").arg(m_downloadFile->errorString()));
        } else {
            finishCurlTransfer(true);
        }
        return;
    }

    if (m_currentJob.op == TftpOperation::WriteFile && t.uploadSize > 0) {
        const int percent = std::min(99, int(double(t.acked) / double(t.uploadSize) * 100.0));
        if (percent > t.emittedPercent) {
            t.emittedPercent = percent;
            emit progressChanged(percent);
        }
    }
}

void TftpClientWorker::finishCurlTransfer(bool ok, const QString &reason)
{
    const auto message = ok ? (m_currentJob.op == TftpOperation::ReadFile ? tr("下载完成") : tr("上传完成"))
                            : reason;
    stop();
    emit logMessage(message);
    if (ok)
        emit progressChanged(100);
    emit transferFinished(ok, reason);
}
