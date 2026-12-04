// Optional libcurl implementation, included by tftpclientworker.cpp only.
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
        const qint64 n = t.worker.m_file.read(data, want);
        if (n != want) {
            t.localError = t.worker.tr("读取上传文件失败，文件可能在传输过程中更改");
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
    QString localError;
    char error[CURL_ERROR_SIZE] = {};
    qint64 uploadSize = 0;
    qint64 supplied = 0;
    qint64 acked = 0;
    int emittedPercent = 0;
};

void TftpClientWorker::startCurlTransfer()
{
    // Intentionally process-lifetime: no global cleanup while a Qt worker may
    // still be alive. First call occurs on the Qt application thread.
    static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) {
        finishCurlTransfer(false, tr("无法初始化 libcurl"));
        return;
    }

    const auto filename = m_currentJob.remotePath.toUtf8();
    if (m_serverIp.protocol() != QAbstractSocket::IPv4Protocol ||
        m_serverPort == 0 || filename.isEmpty() || filename.contains('\0') || filename.size() > 507) {
        finishCurlTransfer(false, tr("libcurl TFTP 需要有效 IPv4、端口和文件名"));
        return;
    }
    // Encode the filename, not the server/authority. Preserve existing '/'
    // request prefixes and literal '%' without URL normalization.
    const QByteArray url = QByteArray("tftp://") + m_serverIp.toString().toLatin1() + ':' +
        QByteArray::number(m_serverPort) + '/' + QUrl::toPercentEncoding(m_currentJob.remotePath, "/");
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
    set(CURLOPT_CONNECTTIMEOUT_MS, long(PacketTimeoutMs * (m_maxRetry + 1)));
    // Deliberately no whole-transfer timeout. The Qt monotonic progress
    // deadline below bounds a stall without capping an active large download.
    set(CURLOPT_ERRORBUFFER, t.error);
    if (m_currentJob.op == TftpOperation::ReadFile) {
        set(CURLOPT_WRITEFUNCTION, &CurlTransfer::receive);
        set(CURLOPT_WRITEDATA, &t);
    } else {
        t.uploadSize = m_file.size();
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
    emit logMessage(tr("使用试验 libcurl TFTP 后端：%1").arg(m_currentJob.remotePath));
}

void TftpClientWorker::driveCurlTransfer()
{
    if (!m_curl)
        return;
    auto &t = *m_curl;
    auto timeout = [this, &t] {
        return t.responded
            ? tr("传输中断：未收到下一有效数据块或确认")
            : tr("服务器无初始响应：请检查地址、端口和连线");
    };

    if (t.lastProgress.elapsed() >= PacketTimeoutMs * (m_maxRetry + 1)) {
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
    int pending = 0;
    while (auto *message = curl_multi_info_read(t.multi, &pending)) {
        if (message->msg != CURLMSG_DONE)
            continue;
        const auto result = message->data.result;
        if (result != CURLE_OK) {
            const QString reason = result == CURLE_OPERATION_TIMEDOUT ? timeout()
                : !t.localError.isEmpty() ? t.localError
                : tr("TFTP 错误：%1").arg(QString::fromUtf8(t.error[0] ? t.error : curl_easy_strerror(result)));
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
