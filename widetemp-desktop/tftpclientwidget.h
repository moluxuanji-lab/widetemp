#ifndef TFTPCLIENTWIDGET_H
#define TFTPCLIENTWIDGET_H

#include <QWidget>
#include <QHash>
#include <QLabel>
#include "tftpclientworker.h"

namespace Ui {
class TftpClientWidget;
}

class TftpClientWidget : public QWidget
{
    Q_OBJECT

public:
    explicit TftpClientWidget(QWidget *parent = nullptr, quint16 serverPort = 69,
                              const QString &applicationDirectory = {});
    ~TftpClientWidget();

    void setLogRotationLimit(qint64 maxBytes, int maxBackups = 3);
    // app partition raw image limit, excluding the 96-byte QBoot footer
    static constexpr qint64 MaxRawBytes = 384 * 1024 - 96;
    // download/factory target partitions are 1 MiB; RBL file bytes must fit
    // align8(file_size) + 4-byte release signature within the target partition.
    static constexpr qint64 MaxRblFileBytes = 1024 * 1024 - 8;

private slots:
    void on_btnSelectFile_clicked();
    void on_btnSend_clicked();
    void on_btnStop_clicked();

    //void on_btnRefreshLogList_clicked();
    void on_btnDownloadSelectedLog_clicked();
    void onLogMessage(const QString &msg);
    void onProgressChanged(int percent);
    void onTransferFinished(bool ok, const QString &reason);
    void on_btnSelectFile_2_clicked();
    void on_btnStop_2_clicked();

private:
    const QString m_applicationDirectory;
    Ui::TftpClientWidget *ui;
    QLabel *m_uploadError;
    QLabel *m_fileCaption;
    TftpClientWorker *m_worker;
    const quint16 m_serverPort;

    void appendLogText(const QString &line);
    QString downloadDir() const;
    bool updateDownloadLocation(qsizetype count = 0);
    int m_logLineNo = 0;
    QStringList m_selectedLogFileNames; //文件名列表
    QHash<QString, qint64> m_logSizes;
    qint64 m_totalBytes = 0;
    qint64 m_completedBytes = 0;
    QHostAddress m_logSelectionTarget;
    int m_downloadIndex = 0;            //当前下载到第几个

    enum class UiTransferKind { None, UploadProgram, DownloadLog };
    UiTransferKind m_lastKind = UiTransferKind::None;
    QString m_lastUploadTypeText;       // “出厂程序/应用程序/配置文件”
    void appendAlertRed(const QString& text);

    QTimer m_resultTimer;
    void showResultTip(const QString& text, bool ok, bool cancelled = false);
    void setTransferActive(bool active);
    bool m_transferActive = false;
    bool m_downloadingIndex = false;
    qint64 m_logMaxBytes = 1024 * 1024;
    int m_logMaxBackups = 3;
    QString m_lastUploadType;
    QString indexLocalPath() const;   //downloaded_logs/index.txt


};

#endif // TFTPCLIENTWIDGET_H
