#include <QHBoxLayout>
#include <QFormLayout>
#include "fluentui.h"
#include "stylehelper.h"
#include "tftpclientwidget.h"
#include "ui_tftpclientwidget.h"
#include "maintenanceendpoint.h"

#include <QFileDialog>
#include <QCoreApplication>
#include <QFileInfo>
#include <QHostAddress>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QDialog>
#include <QVBoxLayout>
#include <QListWidget>
#include <QDialogButtonBox>
#include <QScrollArea>
#include <QSizePolicy>
#include <stdexcept>

static constexpr qint64 MAX_UPLOAD_BYTES   = 1 * 1024 * 1024; // 2MB
static constexpr qint64 MAX_DOWNLOAD_BYTES = 1 * 1024 * 1024 * 1024; // 1GB

static QString transferDirectory(const QString &directory)
{
    const auto path = directory.isEmpty() ? QCoreApplication::applicationDirPath() : directory;
    if (!QDir::isAbsolutePath(path))
        throw std::invalid_argument("TFTP application directory must be absolute");
    return path;
}

TftpClientWidget::TftpClientWidget(QWidget *parent, quint16 serverPort, const QString &applicationDirectory)
    : QWidget(parent)
    , m_applicationDirectory(transferDirectory(applicationDirectory))
    , ui(new Ui::TftpClientWidget)
    , m_worker(new TftpClientWorker(this))
    , m_serverPort(serverPort)
{
    ui->setupUi(this);
    auto *outer=new QVBoxLayout(this);
    outer->setContentsMargins(24,20,24,24);
    outer->setSpacing(12);
    outer->addWidget(FluentUI::title(tr("文件传输"),"page",this));
    // Old groups used fixed geometry; reparent actual controls into flow layouts.
    auto *upload=FluentUI::card(tr("上传"),this);
    auto *uploadForm=new QFormLayout;
    uploadForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    uploadForm->addRow(tr("程序类型"),ui->cmbProgramType);
    uploadForm->addRow(tr("已选文件"),ui->lblFilePath);
    ui->lblFilePath->setWordWrap(true);
    upload->addLayout(uploadForm);
    auto *upActions=new QHBoxLayout;
    upActions->addWidget(ui->btnSelectFile);
    upActions->addWidget(ui->btnSend);
    upActions->addStretch();
    upload->addLayout(upActions);
    outer->addWidget(upload->parentWidget());
    auto *download=FluentUI::card(tr("日志下载"),this);
    download->addWidget(ui->label_5);
    ui->label_5->setWordWrap(true);
    auto *downActions=new QHBoxLayout;
    downActions->addWidget(ui->btnSelectFile_2);
    downActions->addWidget(ui->btnDownloadSelectedLog);
    downActions->addStretch();
    download->addLayout(downActions);
    outer->addWidget(download->parentWidget());
    ui->groupBox->hide();
    ui->groupBox_2->hide();
    auto *state=FluentUI::card(tr("任务状态"),this);
    auto *progressRow=new QHBoxLayout;
    progressRow->addWidget(ui->label_6);
    progressRow->addWidget(ui->progressBar,1);
    progressRow->addWidget(ui->btnStop);
    state->addLayout(progressRow);
    state->addWidget(ui->label_result);
    outer->addWidget(state->parentWidget());
    auto *logs=FluentUI::card(tr("传输日志"),this);
    logs->addWidget(ui->btnStop_2,0,Qt::AlignRight);
    ui->logText->setMinimumHeight(100);
    ui->logText->setMaximumHeight(220);
    logs->addWidget(ui->logText);
    outer->addWidget(logs->parentWidget());
    outer->addStretch();
    ui->progressBar->reset();
    ui->label_result->setTextFormat(Qt::PlainText);
    ui->label_result->setWordWrap(true);
    ui->label_result->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setTransferActive(false);

    m_resultTimer.setSingleShot(true);
    connect(&m_resultTimer, &QTimer::timeout, this, [this](){
        ui->label_result->clear();
        ui->label_result->setVisible(false);
    });
    ui->label_result->setVisible(false);

    QFont f = ui->logText->font();
    f.setBold(true);
    ui->logText->setFont(f);

    //连接 worker 信号
    connect(m_worker, &TftpClientWorker::logMessage, this, &TftpClientWidget::onLogMessage);
    connect(m_worker, &TftpClientWorker::progressChanged, this, &TftpClientWidget::onProgressChanged);
    connect(m_worker, &TftpClientWorker::transferFinished, this, &TftpClientWidget::onTransferFinished);

    ui->cmbProgramType->clear();
    ui->cmbProgramType->addItem("出厂程序", "factory");
    ui->cmbProgramType->addItem("应用程序", "download");
    ui->label_5->setTextFormat(Qt::PlainText);
    updateDownloadLocation();


}

static bool isSafeLogFileName(const QString& name)
{
    QString n = name.trimmed();
    if (n.isEmpty()) return false;
    //禁止路径/目录穿越
    if (n.contains('/') || n.contains('\\')) return false;
    if (n.contains("..")) return false;
    //只允许 .log / .txt
    QString lower = n.toLower();
    if (!(lower.endsWith(".log") || lower.endsWith(".txt"))) return false;
    return true;
}

static QStringList showLogPickDialog(QWidget* parent, const QStringList& items)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("选择要下载的日志（可多选）");
    dlg.resize(500, 400);
    auto* layout = new QVBoxLayout(&dlg);
    auto* list = new QListWidget;
    list->setSelectionMode(QAbstractItemView::MultiSelection);
    //让list尽量扩展（否则可能只显示几行）
    list->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    //最多显示200个
    const int maxShow = 200;
    const int n = qMin(items.size(), maxShow);
    for (int i = 0; i < n; ++i)
        list->addItem(items[i]);

    if (items.size() > maxShow) {
        list->addItem(QString("... 共 %1 个文件，仅显示前 %2 个").arg(items.size()).arg(maxShow));
        list->item(list->count()-1)->setFlags(Qt::NoItemFlags); // 不可选提示行
    }
    //放进滚动区（保证一定能滚动）
    auto* scroll = new QScrollArea(&dlg);
    scroll->setWidgetResizable(true);
    scroll->setWidget(list);
    layout->addWidget(scroll);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    layout->addWidget(bb);
    QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted) return {};
    QStringList selected;
    for (auto* it : list->selectedItems())
        selected << it->text();
    selected.removeDuplicates();
    return selected;
}

QString TftpClientWidget::indexLocalPath() const
{
    return QDir(downloadDir()).filePath("index.txt");
}

void TftpClientWidget::showResultTip(const QString& text, bool ok, bool cancelled)
{
    ui->label_result->setText(text);
    ui->label_result->setVisible(true);
    //红色醒目字体
    StyleHelper::setLabelTextColor(ui->label_result,text,
        cancelled ? QStringLiteral("orange") : ok ? QStringLiteral("green") : QStringLiteral("red"));
    //5秒后隐藏
    m_resultTimer.start(5000);
}

TftpClientWidget::~TftpClientWidget()
{
    delete ui;
}

QString TftpClientWidget::downloadDir() const
{
    const auto root=QDir(m_applicationDirectory).filePath(QStringLiteral("downloaded_logs"));
    const auto target=m_logSelectionTarget.isNull() ? WidetempMaintenance::savedAddress() : m_logSelectionTarget;
    const QHostAddress legacy(QString::fromLatin1(WidetempMaintenance::Address));
    return target==legacy ? root : QDir(root).filePath(target.toString());
}

void TftpClientWidget::on_btnSelectFile_clicked()
{
    QString fn = QFileDialog::getOpenFileName(
        this,
        "选择要上传的文件",
        QDir::rootPath(),
        "RBL Files (*.rbl)"
        );
    if (fn.isEmpty()) return;
    ui->lblFilePath->setText(fn);
}

void TftpClientWidget::on_btnSend_clicked()
{
    if (m_transferActive) return;
    QString localFile = ui->lblFilePath->text().trimmed();
    if (localFile.isEmpty()) {
        onLogMessage("请选择要上传的文件");
        return;
    }

    QString type = ui->cmbProgramType->currentData().toString();
    if (type != "factory" && type != "download") {
        onLogMessage("请选择程序类型");
        return;
    }
    m_lastKind = UiTransferKind::UploadProgram;
    m_lastUploadTypeText = type == "factory" ? "出厂程序" : "应用程序";
    const QString remotePath = type + "/" + QFileInfo(localFile).fileName();

    m_worker->setServer(WidetempMaintenance::savedAddress(),m_serverPort);
    m_worker->setMaxUploadBytes(MAX_UPLOAD_BYTES);
    setTransferActive(true);
    m_worker->startUpload(localFile, remotePath);
    onLogMessage(QString("开始PUT: %1 -> %2").arg(localFile, remotePath));
}

void TftpClientWidget::setTransferActive(bool active)
{
    m_transferActive = active;
    ui->btnStop->setEnabled(active);
    ui->btnSend->setEnabled(!active);
    ui->btnSelectFile->setEnabled(!active);
    ui->btnSelectFile_2->setEnabled(!active);
    ui->btnDownloadSelectedLog->setEnabled(!active);
    if (active) {
        m_resultTimer.stop();
        ui->label_result->hide();
        ui->progressBar->setValue(0);
    }
}

bool TftpClientWidget::updateDownloadLocation(qsizetype count)
{
    const auto directory = downloadDir();
    const bool ready = QDir().mkpath(directory);
    ui->label_5->setText(ready
        ? tr("%1 个文件，保存到目录：%2").arg(count).arg(directory)
        : tr("无法创建日志目录：%1").arg(directory));
    return ready;
}

void TftpClientWidget::on_btnStop_clicked()
{
    if (!m_transferActive) return;
    m_worker->stop();
    m_downloadingIndex = false;
    m_selectedLogFileNames.clear();
    m_logSelectionTarget=QHostAddress{};
    m_downloadIndex = 0;
    m_lastKind = UiTransferKind::None;
    m_lastUploadTypeText.clear();
    updateDownloadLocation();
    ui->progressBar->setValue(0);
    setTransferActive(false);
    onLogMessage(tr("已取消传输"));
    showResultTip(tr("已取消传输"), false, true);
}

void TftpClientWidget::on_btnDownloadSelectedLog_clicked()
{
    if (m_transferActive) return;
    if (m_selectedLogFileNames.isEmpty()) {
        onLogMessage("请先点击“选择日志文件”(btnSelectFile_2) 获取索引并选择文件");
        return;
    }
    const auto target=WidetempMaintenance::savedAddress();
    if (target!=m_logSelectionTarget) {
        m_selectedLogFileNames.clear();
        m_logSelectionTarget=QHostAddress{};
        m_downloadIndex=0;
        updateDownloadLocation();
        showResultTip(tr("维护目标 IP 已更改，请重新选择新设备的日志文件。"),false);
        return;
    }
    if (!updateDownloadLocation(m_selectedLogFileNames.size())) {
        onLogMessage(ui->label_5->text());
        showResultTip(ui->label_5->text(), false);
        return;
    }
    if (m_downloadIndex < 0 || m_downloadIndex >= m_selectedLogFileNames.size())
        m_downloadIndex = 0;
    m_worker->setServer(target,m_serverPort);
    m_worker->setMaxDownloadBytes(MAX_DOWNLOAD_BYTES);
    QString fileName = m_selectedLogFileNames[m_downloadIndex];
    QString remote = "log/" + fileName;
    QString local  = QDir(downloadDir()).filePath(fileName);
    m_lastKind = UiTransferKind::DownloadLog;
    setTransferActive(true);
    m_worker->startDownload(remote, local);
    onLogMessage(QString("开始GET(%1/%2): %3 -> %4")
                     .arg(m_downloadIndex + 1)
                     .arg(m_selectedLogFileNames.size())
                     .arg(remote, local));
}


void TftpClientWidget::onLogMessage(const QString &msg)
{
    const QString line = QString("%1) %2").arg(++m_logLineNo).arg(msg);
    ui->logText->append(line);

    const QDir logs(QDir(m_applicationDirectory).filePath(QStringLiteral("logs")));
    QFile logFile(logs.filePath(QStringLiteral("data.log")));
    const auto bytes = (line + "\n").toUtf8();
    if (!logs.mkpath(QStringLiteral(".")) || !logFile.open(QIODevice::Append | QIODevice::Text)
        || logFile.write(bytes) != bytes.size() || !logFile.flush()) {
        ui->logText->append(tr("无法写入上位机日志：%1").arg(logFile.fileName()));
    }
}

void TftpClientWidget::onProgressChanged(int percent)
{
    ui->progressBar->setValue(percent);
}

void TftpClientWidget::onTransferFinished(bool ok, const QString &reason)
{
    if (!m_transferActive) return;
    ui->logText->append(ok ? "传输完成" : "传输失败");

    if (!ok) {
        m_downloadingIndex = false;
        setTransferActive(false);
        showResultTip(reason.isEmpty() ? tr("传输失败：请检查网络、服务器、文件路径或权限")
                                       : reason, false);
        return;
    }

    if (m_lastKind == UiTransferKind::UploadProgram) {
        setTransferActive(false);
        showResultTip(QString("%1 传输完成").arg(m_lastUploadTypeText), true);
        return;
    }

    if (m_lastKind == UiTransferKind::DownloadLog) {
        //如果刚刚下载的是 index.txt：解析它，得到文件名列表，然后开始下载第一个
        if (m_downloadingIndex) {
            m_downloadingIndex = false;
            setTransferActive(false);
            QFile f(indexLocalPath());
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                showResultTip("index.txt 下载成功但无法打开解析", false);
                return;
            }
            QStringList allNames;
            while (!f.atEnd()) {
                QString line = QString::fromUtf8(f.readLine()).trimmed();
                if (line.isEmpty()) continue;
                if (!isSafeLogFileName(line)) {
                    onLogMessage("index.txt 内文件名不合法（跳过）：" + line);
                    continue;
                }
                allNames.append(line);
            }
            f.close();
            allNames.removeDuplicates();
            if (allNames.isEmpty()) {
                showResultTip("index.txt 解析后没有任何合法日志文件名", false);
                return;
            }
            //弹窗让用户选择（可多选）
            QStringList picked = showLogPickDialog(this, allNames);
            if (picked.isEmpty()) {
                onLogMessage("未选择任何日志文件");
                updateDownloadLocation();
                return;
            }

            // The directory can become unavailable while the modal picker is open.
            if (!updateDownloadLocation(picked.size())) {
                m_logSelectionTarget = QHostAddress{};
                onLogMessage(ui->label_5->text());
                showResultTip(ui->label_5->text(), false);
                return;
            }
            m_selectedLogFileNames = picked;
            m_downloadIndex = 0;
            onLogMessage(QString("已选择日志：%1").arg(m_selectedLogFileNames.join(", ")));
            showResultTip("索引读取完成，请点击“下载”开始", true);
            return;
        }

        if (m_downloadIndex + 1 < m_selectedLogFileNames.size()) {
            m_downloadIndex++;

            m_worker->setMaxDownloadBytes(MAX_DOWNLOAD_BYTES);

            QString nextName = m_selectedLogFileNames[m_downloadIndex];
            QString remote = "log/" + nextName;
            QString local  = QDir(downloadDir()).filePath(nextName);

            m_worker->startDownload(remote, local);
            onLogMessage(QString("继续GET(%1/%2): %3 -> %4")
                             .arg(m_downloadIndex + 1)
                             .arg(m_selectedLogFileNames.size())
                             .arg(remote, local));
            return;
        }
        setTransferActive(false);
        m_downloadIndex = 0;
        showResultTip(QString("日志下载完成，共%1个，保存到：%2")
                          .arg(m_selectedLogFileNames.size())
                          .arg(downloadDir()), true);
        return;
    }
    setTransferActive(false);
    showResultTip("传输完成", true);
}

void TftpClientWidget::on_btnSelectFile_2_clicked()
{
    if (m_transferActive) return;

    m_logSelectionTarget=WidetempMaintenance::savedAddress();
    if (!updateDownloadLocation()) {
        m_selectedLogFileNames.clear();
        m_downloadIndex = 0;
        m_logSelectionTarget = QHostAddress{};
        onLogMessage(ui->label_5->text());
        showResultTip(ui->label_5->text(), false);
        return;
    }
    m_worker->setServer(m_logSelectionTarget,m_serverPort);
    m_worker->setMaxDownloadBytes(MAX_DOWNLOAD_BYTES);
    //先下载 index.txt
    m_downloadingIndex = true;
    m_lastKind = UiTransferKind::DownloadLog; // 复用 DownloadLog 分支
    m_selectedLogFileNames.clear();
    m_downloadIndex = 0;

    QString remote = "log/index.txt";
    QString local  = indexLocalPath();
    setTransferActive(true);
    m_worker->startDownload(remote, local);
    onLogMessage(QString("开始GET: %1 -> %2 (索引文件)").arg(remote, local));
}


void TftpClientWidget::on_btnStop_2_clicked()
{
    ui->logText->clear();
}

void TftpClientWidget::appendAlertRed(const QString& text)
{
    QTextCharFormat fmt;
    fmt.setForeground(QBrush(Qt::red));
    fmt.setFontWeight(QFont::Bold);
    fmt.setFontPointSize(16);

    QTextCursor c = ui->logText->textCursor();
    c.movePosition(QTextCursor::End);
    c.insertBlock();
    c.insertText(text, fmt);
    c.insertBlock();
    ui->logText->setTextCursor(c);
}
