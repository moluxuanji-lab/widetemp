#include "tftpclientwidget.h"
#include "ui_tftpclientwidget.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QHostAddress>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <algorithm>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QDialog>
#include <QVBoxLayout>
#include <QListWidget>
#include <QDialogButtonBox>
#include <QScrollArea>
#include <QSizePolicy>

static constexpr qint64 MAX_UPLOAD_BYTES   = 1 * 1024 * 1024; // 2MB
static constexpr qint64 MAX_DOWNLOAD_BYTES = 1 * 1024 * 1024 * 1024; // 1GB

TftpClientWidget::TftpClientWidget(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::TftpClientWidget)
    , m_worker(new TftpClientWorker(this))
{
    ui->setupUi(this);
    ui->label_result->setTextFormat(Qt::PlainText);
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
    ui->txtServerIP->setText("192.168.62.100");
    ui->txtServerPort->setText("69");
    ui->txtServerIP->hide();
    ui->txtServerPort->hide();

    //连接 worker 信号
    connect(m_worker, &TftpClientWorker::logMessage, this, &TftpClientWidget::onLogMessage);
    connect(m_worker, &TftpClientWorker::progressChanged, this, &TftpClientWidget::onProgressChanged);
    connect(m_worker, &TftpClientWorker::transferFinished, this, &TftpClientWidget::onTransferFinished);

    ui->cmbProgramType->clear();
    ui->cmbProgramType->addItem("出厂程序", "factory");
    ui->cmbProgramType->addItem("应用程序", "download");
    ui->cmbProgramType->addItem("配置文件", "config");
    //确保下载目录存在
    QDir().mkpath(downloadDir());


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

static bool isValidNode(const QString& n) {
    return n == "A" || n == "B" || n == "C" || n == "D";
}
static bool isValidCabinet(int c) {
    return c >= 1 && c <= 4;
}

static bool validateCfgJsonFile(const QString& path, QString* errMsg)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (errMsg) *errMsg = "无法打开cfg.json进行校验";
        return false;
    }
    QString s = QString::fromUtf8(f.readAll());
    f.close();

    s = s.trimmed();
    if (s.isEmpty()) {
        if (errMsg) *errMsg = "cfg.json 为空";
        return false;
    }
    // 允许外层 { }，有就去掉一层
    if (s.startsWith('{') && s.endsWith('}')) {
        s = s.mid(1, s.size() - 2).trimmed();
    }
    //普通字符串写法（避免 raw string 终止符问题）
    QRegularExpression reNode("\\\"node\\\"\\s*:\\s*\\\"([ABCD])\\\"");
    QRegularExpression reCab ("\\\"cabinet\\\"\\s*:\\s*([1-4])");

    struct Token {
        QString type;
        QString val;
        qsizetype pos;
    };
    QList<Token> tokens;
    //node
    for (auto it = reNode.globalMatch(s); it.hasNext(); ) {
        auto m = it.next();
        Token t;
        t.type = "node";
        t.val  = m.captured(1);
        t.pos  = m.capturedStart(0);
        tokens.append(t);
    }
    //cabinet
    for (auto it = reCab.globalMatch(s); it.hasNext(); ) {
        auto m = it.next();
        Token t;
        t.type = "cabinet";
        t.val  = m.captured(1);
        t.pos  = m.capturedStart(0);
        tokens.append(t);
    }

    if (tokens.isEmpty()) {
        if (errMsg) *errMsg = "未找到任何 node/cabinet 字段";
        return false;
    }
    std::sort(tokens.begin(), tokens.end(),
              [](const Token& a, const Token& b){ return a.pos < b.pos; });
    if (tokens.size() % 2 != 0) {
        if (errMsg) *errMsg = "node/cabinet 数量不成对";
        return false;
    }
    int pairIndex = 0;
    for (int i = 0; i < tokens.size(); i += 2) {
        const Token& t1 = tokens[i];
        const Token& t2 = tokens[i + 1];
        if (!(t1.type == "node" && t2.type == "cabinet")) {
            if (errMsg) *errMsg = QString("第%1组字段顺序错误：必须 node 后紧跟 cabinet").arg(pairIndex + 1);
            return false;
        }
        const QString node = t1.val;     // A/B/C/D
        const int cabinet = t2.val.toInt(); // 1-4
        if (!(node == "A" || node == "B" || node == "C" || node == "D")) {
            if (errMsg) *errMsg = QString("第%1组 node 非法").arg(pairIndex + 1);
            return false;
        }
        if (cabinet < 1 || cabinet > 4) {
            if (errMsg) *errMsg = QString("第%1组 cabinet 非法").arg(pairIndex + 1);
            return false;
        }

        pairIndex++;
    }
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
    QFont f = ui->label_result->font();
    f.setBold(true);
    f.setPointSize(12);
    ui->label_result->setFont(f);
    ui->label_result->setStyleSheet(cancelled ? "QLabel{color:#d69d00;}"
                                            : ok ? "QLabel{color:green;}" : "QLabel{color:red;}");
    //5秒后隐藏
    m_resultTimer.start(5000);
}

TftpClientWidget::~TftpClientWidget()
{
    delete ui;
}

QString TftpClientWidget::downloadDir() const
{
    return QDir(QDir::currentPath()).filePath("downloaded_logs");
}

void TftpClientWidget::on_btnSelectFile_clicked()
{
    QString type = ui->cmbProgramType->currentData().toString();

    QString filter;
    if (type == "config") {
        filter = "Config File (cfg.json);;JSON Files (*.json)";
    } else {
        filter = "RBL Files (*.rbl)";
    }

    QString fn = QFileDialog::getOpenFileName(
        this,
        "选择要上传的文件",
        QDir::rootPath(),
        filter
        );
    if (fn.isEmpty()) return;
    if (type == "config") {
        if (QFileInfo(fn).fileName() != "cfg.json") {
            onLogMessage("配置文件必须命名为 cfg.json");
            return;
        }
        QString err;
        if (!validateCfgJsonFile(fn, &err)) {
            onLogMessage("cfg.json 校验失败：" + err);
            return;
        }
    }
    ui->lblFilePath->setText(fn);
}

void TftpClientWidget::on_btnSend_clicked()
{
    if (m_transferActive) return;
    QString ipStr = ui->txtServerIP->text().trimmed();
    quint16 port = ui->txtServerPort->text().toUShort();
    QString localFile = ui->lblFilePath->text().trimmed();
    if (ipStr.isEmpty() || port == 0) {
        onLogMessage("请填写正确的 Server IP / Port");
        return;
    }
    if (localFile.isEmpty()) {
        onLogMessage("请选择要上传的文件");
        return;
    }

    QString type = ui->cmbProgramType->currentData().toString();
    //记录本次是“上传程序”
    m_lastKind = UiTransferKind::UploadProgram;
    if (type == "factory") m_lastUploadTypeText = "出厂程序";
    else if (type == "download") m_lastUploadTypeText = "应用程序";
    else if (type == "config") m_lastUploadTypeText = "配置文件";
    else m_lastUploadTypeText = "未知类型";

    QString remotePath;
    if (type == "config") {
        if (QFileInfo(localFile).fileName() != "cfg.json") {
            onLogMessage("配置文件必须是 cfg.json");
            return;
        }
        QString err;
        if (!validateCfgJsonFile(localFile, &err)) {
            onLogMessage("cfg.json 校验失败：" + err);
            return;
        }
        remotePath = "config/cfg.json";   // TFTP一般不需要前导 '/'
    } else {
        QString remoteDir = type; // factory / download
        remotePath = remoteDir + "/" + QFileInfo(localFile).fileName();
    }

    m_worker->setServer(QHostAddress(ipStr), port);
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

void TftpClientWidget::on_btnStop_clicked()
{
    if (!m_transferActive) return;
    m_worker->stop();
    m_downloadingIndex = false;
    m_selectedLogFileNames.clear();
    m_downloadIndex = 0;
    m_lastKind = UiTransferKind::None;
    m_lastUploadTypeText.clear();
    ui->label_5->setText(tr("0 个文件，保存到目录：%1").arg(downloadDir()));
    ui->progressBar->setValue(0);
    setTransferActive(false);
    onLogMessage(tr("已取消传输"));
    showResultTip(tr("已取消传输"), false, true);
}

void TftpClientWidget::on_btnDownloadSelectedLog_clicked()
{
    if (m_transferActive) return;
    QString ipStr = ui->txtServerIP->text().trimmed();
    quint16 port = ui->txtServerPort->text().toUShort();
    if (ipStr.isEmpty() || port == 0) {
        onLogMessage("请填写正确的 Server IP / Port");
        return;
    }
    if (m_selectedLogFileNames.isEmpty()) {
        onLogMessage("请先点击“选择日志文件”(btnSelectFile_2) 获取索引并选择文件");
        return;
    }
    if (m_downloadIndex < 0 || m_downloadIndex >= m_selectedLogFileNames.size())
        m_downloadIndex = 0;

    m_worker->setServer(QHostAddress(ipStr), port);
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

    QFile logFile("data.log");
    if (logFile.open(QIODevice::Append | QIODevice::Text)) {
        logFile.write((line + "\n").toUtf8());
        logFile.close();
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
                ui->label_5->setText(QString("0 个文件，保存到目录：%1").arg(downloadDir()));
                return;
            }

            m_selectedLogFileNames = picked;
            m_downloadIndex = 0;
            ui->label_5->setText(QString("%1 个文件，保存到目录：%2")
                                     .arg(m_selectedLogFileNames.size())
                                     .arg(downloadDir()));
            onLogMessage(QString("已选择日志：%1").arg(m_selectedLogFileNames.join(", ")));
            showResultTip("索引读取完成，请点击“下载”开始", true);
            return;
        }

        if (m_downloadIndex + 1 < m_selectedLogFileNames.size()) {
            m_downloadIndex++;

            QString ipStr = ui->txtServerIP->text().trimmed();
            quint16 port = ui->txtServerPort->text().toUShort();
            m_worker->setServer(QHostAddress(ipStr), port);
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
    QString ipStr = ui->txtServerIP->text().trimmed();
    quint16 port = ui->txtServerPort->text().toUShort();
    if (ipStr.isEmpty() || port == 0) {
        onLogMessage("请填写正确的 Server IP / Port");
        return;
    }

    QDir().mkpath(downloadDir());
    m_worker->setServer(QHostAddress(ipStr), port);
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
