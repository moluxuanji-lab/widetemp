#include "tftpclientwidget.h"
#include "tftplogfilepolicy.h"
#include <QTimer>
#include "ui_tftpclientwidget.h"
#include "dialoghelper.h"
#include "fluentmotion.h"
#include "fluentui.h"
#include "maintenanceendpoint.h"
#include "stylehelper.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QListWidget>
#include <QPainter>
#include <QScrollArea>
#include <QSizePolicy>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextStream>
#include <QUrl>
#include <QVBoxLayout>
#include <QtEndian>
#include <limits>
#include <stdexcept>

static constexpr qint64 MAX_RAW_BYTES      = TftpClientWidget::MaxRawBytes;
static constexpr qint64 MAX_RBL_FILE_BYTES = TftpClientWidget::MaxRblFileBytes;
static constexpr qint64 TARGET_PART_BYTES = 1024 * 1024;
static constexpr qint64 RBL_RELEASE_SIGN_ALIGN = 8;
static constexpr qint64 RBL_RELEASE_SIGN_SIZE = 4;
static constexpr qint64 MAX_DOWNLOAD_BYTES = 1 * 1024 * 1024 * 1024; // 1GB
static constexpr int RBL_HEADER_BYTES      = 96;
static constexpr quint16 RBL_ALGO_QUICKLZ  = 0x0200;
static constexpr quint16 RBL_ALGO2_CRC     = 0x0001;
static constexpr char RBL_PRODUCT_CODE[]   = "00010000000020250428";

static bool rblFitsTargetPartition(qint64 fileSize)
{
    if (fileSize < RBL_HEADER_BYTES)
        return false;
    if (fileSize > std::numeric_limits<qint64>::max() - (RBL_RELEASE_SIGN_ALIGN - 1)
        - RBL_RELEASE_SIGN_SIZE) {
        return false;
    }
    const qint64 aligned = (fileSize + (RBL_RELEASE_SIGN_ALIGN - 1))
                           & ~(RBL_RELEASE_SIGN_ALIGN - 1);
    return aligned + RBL_RELEASE_SIGN_SIZE <= TARGET_PART_BYTES;
}

static quint32 rblCrc32(const QByteArray &data)
{
    quint32 crc = 0xFFFFFFFFU;
    for (const char ch : data) {
        crc ^= static_cast<quint8>(ch);
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

static bool rblHeaderString(const QByteArray &hdr, int offset, int length, QByteArray *value)
{
    const QByteArray field = hdr.mid(offset, length);
    const int nul = field.indexOf('\0');
    if (nul < 0)
        return false;
    if (value)
        *value = field.left(nul);
    return true;
}

static QString validateRblPackage(const QByteArray &data)
{
    if (data.size() <= RBL_HEADER_BYTES || data.size() > MAX_RBL_FILE_BYTES
        || !rblFitsTargetPartition(data.size())) {
        return QObject::tr("文件大小超出允许范围（需在 %1–%2 字节之间，当前 %3 字节）。")
            .arg(RBL_HEADER_BYTES + 1).arg(MAX_RBL_FILE_BYTES).arg(data.size());
    }
    if (!data.startsWith(QByteArray("RBL\0", 4)))
        return QObject::tr("文件不是有效的 RBL 固件（缺少 RBL 魔数）。");
    const QByteArray hdr = data.left(RBL_HEADER_BYTES);
    const auto le16 = [&](int offset) {
        return qFromLittleEndian<quint16>(reinterpret_cast<const uchar *>(hdr.constData() + offset));
    };
    const auto le32 = [&](int offset) {
        return qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(hdr.constData() + offset));
    };
    if (rblCrc32(hdr.left(92)) != le32(92))
        return QObject::tr("RBL 包头 CRC-32 校验失败。");
    if (le16(4) != RBL_ALGO_QUICKLZ || le16(6) != RBL_ALGO2_CRC)
        return QObject::tr("RBL 包头压缩或校验算法不受支持。");
    QByteArray partName, productCode;
    if (!rblHeaderString(hdr, 12, 16, &partName) || partName != QByteArrayLiteral("app"))
        return QObject::tr("RBL 包头目标分区无效（必须为 app）。");
    if (!rblHeaderString(hdr, 52, 24, &productCode)
        || productCode != QByteArray(RBL_PRODUCT_CODE))
        return QObject::tr("RBL 产品码不匹配（应为 %1）。").arg(QString::fromLatin1(RBL_PRODUCT_CODE));
    const quint32 rawSize = le32(84);
    const quint32 pkgSize = le32(88);
    if (rawSize == 0 || rawSize > quint32(MAX_RAW_BYTES))
        return QObject::tr("RBL 解压大小无效：%1 字节（上限 %2 字节）。")
            .arg(rawSize).arg(MAX_RAW_BYTES);
    if (pkgSize == 0 || qint64(RBL_HEADER_BYTES) + qint64(pkgSize) != data.size())
        return QObject::tr("RBL 包长度与文件大小不一致：包=%1 字节，文件=%2 字节。")
            .arg(pkgSize).arg(data.size());
    if (rblCrc32(data.mid(RBL_HEADER_BYTES)) != le32(76))
        return QObject::tr("RBL 载荷 CRC-32 校验失败。");
    return {};
}

static bool rotateLogFileIfNeeded(const QDir &logsDir, const QString &baseName,
                                  qint64 incomingBytes, qint64 maxBytes, int maxBackups)
{
    if (maxBytes <= 0 || maxBackups < 1)
        return true;
    const QString activePath = logsDir.filePath(baseName);
    const QFileInfo info(activePath);
    if (!info.exists() || info.size() + incomingBytes <= maxBytes)
        return true;
    for (int i = maxBackups; i >= 2; --i) {
        const QString src = logsDir.filePath(QStringLiteral("%1.%2").arg(baseName).arg(i - 1));
        const QString dst = logsDir.filePath(QStringLiteral("%1.%2").arg(baseName).arg(i));
        if (QFile::exists(src)) {
            if (QFile::exists(dst) && !QFile::remove(dst))
                return false;
            if (!QFile::rename(src, dst))
                return false;
        }
    }
    const QString firstBackup = logsDir.filePath(QStringLiteral("%1.1").arg(baseName));
    if (QFile::exists(firstBackup) && !QFile::remove(firstBackup))
        return false;
    return QFile::rename(activePath, firstBackup);
}

static QString transferDirectory(const QString &directory)
{
    const auto path = directory.isEmpty() ? QCoreApplication::applicationDirPath() : directory;
    if (!QDir::isAbsolutePath(path))
        throw std::invalid_argument("TFTP application directory must be absolute");
    return path;
}

// Visually elides long filesystem paths in the middle while keeping label->text()
// intact for accessibility, copying, tooltips, and assertions.
class PathElideFilter final : public QObject
{
public:
    explicit PathElideFilter(QLabel *label) : QObject(label), m_label(label)
    {
        label->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_label && event->type() == QEvent::Paint) {
            QPainter p(m_label);
            const QRect cr = m_label->contentsRect();
            const QString elided = m_label->fontMetrics().elidedText(
                m_label->text(), Qt::ElideMiddle, qMax(0, cr.width()));
            p.setPen(m_label->palette().color(QPalette::WindowText));
            p.drawText(cr, Qt::AlignLeft | Qt::AlignVCenter, elided);
            return true;
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QLabel *m_label;
};

TftpClientWidget::TftpClientWidget(QWidget *parent, quint16 serverPort, const QString &applicationDirectory)
    : QWidget(parent)
    , m_applicationDirectory(transferDirectory(applicationDirectory))
    , ui(new Ui::TftpClientWidget)
    , m_worker(new TftpClientWorker(this))
    , m_serverPort(serverPort)
{
    ui->setupUi(this);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(24, 12, 24, 24);
    outer->setSpacing(12);
    outer->addWidget(FluentUI::title(tr("文件传输"), "page", this));

    // Old groups used fixed geometry; reparent actual controls into flow layouts.
    auto *upload = FluentUI::card(tr("固件上传"), this);
    auto *uploadForm = new QFormLayout;
    uploadForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    FluentUI::addFormRow(uploadForm, tr("程序类型"), ui->cmbProgramType);
    m_fileCaption = new QLabel(tr("未选固件"), this);
    uploadForm->addRow(m_fileCaption, ui->lblFilePath);
    ui->lblFilePath->setWordWrap(true);
    ui->lblFilePath->setTextFormat(Qt::PlainText);
    ui->lblFilePath->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    upload->addLayout(uploadForm);
    auto *upActions = new QHBoxLayout;
    upActions->addWidget(ui->btnSelectFile);
    upActions->addWidget(ui->btnSend);
    upActions->addStretch();
    upload->addLayout(upActions);
    m_uploadError = FluentUI::title(tr("请先选择 .rbl 固件文件。"), "body", this);
    m_uploadError->setObjectName(QStringLiteral("uploadError"));
    m_uploadError->setProperty("tone", "danger");
    m_uploadError->hide();
    upload->addWidget(m_uploadError);
    ui->cmbProgramType->setMinimumWidth(120);
    ui->cmbProgramType->setMaximumWidth(260);
    ui->cmbProgramType->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    ui->cmbProgramType->setMinimumContentsLength(12);
    auto *programHint = FluentUI::title({}, "bodyQuiet", this);
    uploadForm->insertRow(1, programHint);
    const auto syncHint = [combo=ui->cmbProgramType, programHint] {
        const auto value = combo->currentText();
        programHint->setText(value);
        programHint->setVisible(combo->fontMetrics().horizontalAdvance(value)+48 > combo->width());
    };
    new FluentUI::ResizeObserver(ui->cmbProgramType, syncHint);
    connect(ui->cmbProgramType, &QComboBox::currentTextChanged, programHint, syncHint);
    auto *transfers = new QBoxLayout(QBoxLayout::TopToBottom);
    transfers->setSpacing(12);
    transfers->addWidget(upload->parentWidget(), 1);
    outer->addLayout(transfers);

    auto *download = FluentUI::card(tr("日志下载"), this);
    download->addWidget(ui->label_5);
    download->addStretch();
    ui->label_5->setWordWrap(false);
    ui->label_5->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    ui->label_5->setProperty("tone", "muted");
    new PathElideFilter(ui->label_5);
    auto *downActions = new QHBoxLayout;
    downActions->addWidget(ui->btnSelectFile_2);
    downActions->addWidget(ui->btnDownloadSelectedLog);
    auto *openDirBtn = new QPushButton(tr("打开目录"), this);
    openDirBtn->setObjectName(QStringLiteral("btnOpenLogDir"));
    connect(openDirBtn, &QPushButton::clicked, this, [this] {
        const auto dir = downloadDir();
        QString error;
        if (!QDir().mkpath(dir))
            error = tr("无法创建日志目录：%1").arg(dir);
        else if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir)))
            error = tr("无法打开日志目录：%1").arg(dir);
        if (!error.isEmpty()) {
            onLogMessage(error);
            showResultTip(error, false);
        }
    });
    downActions->addWidget(openDirBtn);
    downActions->addStretch();
    download->addLayout(downActions);
    transfers->addWidget(download->parentWidget(), 1);
    new FluentUI::ResizeObserver(this, [this, transfers, outer] {
        const int edge = width()<340 ? 8 : width()<600 ? 16 : 24;
        outer->setContentsMargins(edge,12,edge,edge);
        transfers->setDirection(width() >= 800 ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    });

    ui->groupBox->hide();
    ui->groupBox_2->hide();

    auto *state = FluentUI::card(tr("任务状态"), this);
    auto *progressRow = new QHBoxLayout;
    progressRow->addWidget(ui->label_6);
    progressRow->addWidget(ui->progressBar, 1);
    progressRow->addWidget(ui->btnStop);
    state->addLayout(progressRow);
    state->addWidget(ui->label_result);
    outer->addWidget(state->parentWidget());

    auto *logs = FluentUI::card(tr("日志"), this);
    auto *header = new QHBoxLayout;
    auto *title = logs->takeAt(0);
    header->addWidget(title->widget());
    delete title;
    header->addStretch();
    ui->btnStop_2->setFixedSize(68, FluentUI::ControlHeight);
    header->addWidget(ui->btnStop_2);
    logs->insertLayout(0, header);
    ui->logText->setAccessibleName(tr("日志"));
    ui->logText->setMinimumHeight(140);
    ui->logText->setMaximumHeight(320);
    ui->logText->setPlaceholderText(tr("暂无传输记录。选择固件上传或下载设备日志后，过程与结果会显示在这里。"));
    ui->logText->setAcceptRichText(false);
    logs->addWidget(ui->logText);
    outer->addWidget(logs->parentWidget());
    outer->addStretch(1);

    ui->progressBar->reset();
    ui->label_result->setTextFormat(Qt::PlainText);
    ui->label_result->setWordWrap(true);
    ui->label_result->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setTransferActive(false);

    m_resultTimer.setSingleShot(true);
    connect(&m_resultTimer, &QTimer::timeout, this, [this]() {
        ui->label_result->clear();
        ui->label_result->setVisible(false);
    });
    ui->label_result->setVisible(false);

    ui->btnSelectFile->setText(tr("选择固件"));
    ui->btnSend->setText(tr("开始上传"));
    ui->btnSelectFile_2->setText(tr("选择日志列表"));
    ui->btnDownloadSelectedLog->setText(tr("下载选中日志"));
    ui->btnStop->setText(tr("取消传输"));
    ui->btnStop_2->setText(tr("清空"));
    ui->btnStop_2->setAccessibleName(tr("清空日志"));
    ui->label_6->setText(tr("传输进度"));

    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setBold(false);
    f.setWeight(QFont::Normal);
    ui->logText->setFont(f);

    // 连接 worker 信号
    connect(m_worker, &TftpClientWorker::logMessage, this, &TftpClientWidget::onLogMessage);
    connect(m_worker, &TftpClientWorker::downloadBytesChanged, this, [this](qint64 bytes) {
        if (!m_transferActive || m_lastKind != UiTransferKind::DownloadLog) return;
        const QString step = m_downloadingIndex ? tr("索引") :
            tr("文件 %1/%2").arg(m_downloadIndex + 1).arg(m_selectedLogFileNames.size());
        if (!m_downloadingIndex && m_totalBytes > 0) {
            // An active log can grow after the index was read. Reserve 100% for commit.
            const auto received = m_completedBytes + qMin(bytes, m_logSizes.value(m_selectedLogFileNames.at(m_downloadIndex)));
            ui->progressBar->setValue(qMin(99, int(100.0 * received / m_totalBytes)));
        }
        ui->label_6->setText(tr("%1 · 已接收 %2").arg(step, QLocale().formattedDataSize(bytes, 1)));
    });
    connect(m_worker, &TftpClientWorker::progressChanged, this, &TftpClientWidget::onProgressChanged);
    connect(m_worker, &TftpClientWorker::transferFinished, this, &TftpClientWidget::onTransferFinished);

    ui->cmbProgramType->clear();
    ui->cmbProgramType->addItem(tr("应用程序"), QStringLiteral("download"));
    ui->cmbProgramType->addItem(tr("出厂备份"), QStringLiteral("factory"));
    ui->cmbProgramType->setCurrentIndex(0);
    for (int i=0; i<ui->cmbProgramType->count(); ++i)
        ui->cmbProgramType->setItemData(i, ui->cmbProgramType->itemText(i), Qt::ToolTipRole);
    connect(ui->cmbProgramType, &QComboBox::currentTextChanged, ui->cmbProgramType, &QWidget::setToolTip);
    ui->cmbProgramType->setToolTip(ui->cmbProgramType->currentText());
    ui->label_5->setTextFormat(Qt::PlainText);
    updateDownloadLocation();
}

void TftpClientWidget::setLogRotationLimit(qint64 maxBytes, int maxBackups)
{
    m_logMaxBytes = maxBytes;
    m_logMaxBackups = maxBackups;
}

static QStringList showLogPickDialog(QWidget *parent, const QStringList &items)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(QObject::tr("选择日志文件"));
    dlg.resize(500, 400);
    auto *layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(12);
    auto *hint = FluentUI::title(QObject::tr("勾选需要下载的日志文件（共 %1 个）").arg(items.size()), "bodyQuiet", &dlg);
    layout->addWidget(hint);
    auto *list = new QListWidget(&dlg);
    list->setAccessibleName(QObject::tr("可下载的日志"));
    list->setSelectionMode(QAbstractItemView::MultiSelection);
    list->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    const int maxShow = 200;
    const int n = qMin(items.size(), maxShow);
    for (int i = 0; i < n; ++i) {
        auto *item = new QListWidgetItem(items[i], list);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
    }

    if (items.size() > maxShow) {
        list->addItem(QObject::tr("... 共 %1 个文件，仅显示前 %2 个").arg(items.size()).arg(maxShow));
        list->item(list->count() - 1)->setFlags(Qt::NoItemFlags);
    }
    // Keep checkmarks and row selection bidirectionally synchronized.
    auto syncing = std::make_shared<bool>(false);
    QObject::connect(list, &QListWidget::itemSelectionChanged, list, [list, syncing] {
        if (*syncing) return;
        *syncing = true;
        for (int i = 0; i < list->count(); ++i) {
            auto *it = list->item(i);
            if (!(it->flags() & Qt::ItemIsUserCheckable)) continue;
            const auto target = it->isSelected() ? Qt::Checked : Qt::Unchecked;
            if (it->checkState() != target)
                it->setCheckState(target);
        }
        *syncing = false;
    });
    QObject::connect(list, &QListWidget::itemChanged, list, [syncing](QListWidgetItem *it) {
        if (*syncing || !(it->flags() & Qt::ItemIsUserCheckable)) return;
        *syncing = true;
        const bool checked = it->checkState() == Qt::Checked;
        if (it->isSelected() != checked)
            it->setSelected(checked);
        *syncing = false;
    });
    layout->addWidget(list, 1);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    UiDialogs::localizeButtonBox(bb);
    auto *ok = bb->button(QDialogButtonBox::Ok);
    ok->setProperty("primary", true);
    ok->style()->unpolish(ok);
    ok->style()->polish(ok);
    layout->addWidget(bb);
    QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    FluentMotion::attachModalMotion(&dlg);

    if (dlg.exec() != QDialog::Accepted)
        return {};
    QStringList selected;
    for (int i = 0; i < list->count(); ++i) {
        auto *it = list->item(i);
        if ((it->flags() & Qt::ItemIsUserCheckable) && (it->checkState() == Qt::Checked || it->isSelected()))
            selected << it->text();
    }
    selected.removeDuplicates();
    return selected;
}

QString TftpClientWidget::indexLocalPath() const
{
    return QDir(downloadDir()).filePath(QStringLiteral("index.txt"));
}

void TftpClientWidget::showResultTip(const QString &text, bool ok, bool cancelled)
{
    const QString prefix = cancelled ? QStringLiteral("■ ")
                         : ok ? QStringLiteral("● ")
                              : QString();
    const QString display = text.startsWith(QStringLiteral("● "))
        || text.startsWith(QStringLiteral("■ "))
        ? text : (prefix + text);
    ui->label_result->setVisible(true);
    StyleHelper::setLabelTextColor(
        ui->label_result,
        display,
        cancelled ? QStringLiteral("orange") : ok ? QStringLiteral("green") : QStringLiteral("red"));
    m_resultTimer.start(5000);
}

TftpClientWidget::~TftpClientWidget()
{
    delete ui;
}

QString TftpClientWidget::downloadDir() const
{
    const auto root = QDir(m_applicationDirectory).filePath(QStringLiteral("downloaded_logs"));
    const auto target = m_logSelectionTarget.isNull() ? WidetempMaintenance::savedAddress() : m_logSelectionTarget;
    const QHostAddress legacy(QString::fromLatin1(WidetempMaintenance::Address));
    return target == legacy ? root : QDir(root).filePath(target.toString());
}

void TftpClientWidget::on_btnSelectFile_clicked()
{
    const QString fn = QFileDialog::getOpenFileName(
        this,
        tr("选择要上传的固件文件"),
        QDir::rootPath(),
        tr("RBL 固件文件 (*.rbl)"));
    if (fn.isEmpty())
        return;
    m_fileCaption->setText(tr("已选文件"));
    ui->lblFilePath->setText(fn);
    m_uploadError->hide();
    ui->btnSelectFile->setAccessibleDescription({});
}

void TftpClientWidget::on_btnSend_clicked()
{
    if (m_transferActive)
        return;
    const QString localFile = ui->lblFilePath->text().trimmed();
    if (localFile.isEmpty()) {
        onLogMessage(tr("请先点击“选择固件”选择 .rbl 文件。"));
        ui->label_result->hide();
        m_uploadError->show();
        ui->btnSelectFile->setAccessibleDescription(m_uploadError->text());
        ui->btnSelectFile->setFocus();
        QTimer::singleShot(0, this, [this] {
            for (auto *p = parentWidget(); p; p = p->parentWidget()) {
                if (auto *area = qobject_cast<QScrollArea *>(p)) {
                    area->ensureWidgetVisible(m_uploadError, 0, 12);
                    break;
                }
            }
        });
        return;
    }
    const QFileInfo fi(localFile);
    if (!fi.exists() || !fi.isFile()) {
        const QString msg = tr("文件不存在或不是常规文件：%1").arg(localFile);
        onLogMessage(msg);
        showResultTip(msg, false);
        return;
    }
    QFile sourceFile(localFile);
    if (!sourceFile.open(QIODevice::ReadOnly)) {
        const QString msg = tr("无法打开固件文件：%1（%2）。").arg(localFile, sourceFile.errorString());
        onLogMessage(msg);
        showResultTip(msg, false);
        return;
    }
    const qint64 fileSize = sourceFile.size();
    if (fileSize <= RBL_HEADER_BYTES || fileSize > MAX_RBL_FILE_BYTES
        || !rblFitsTargetPartition(fileSize)) {
        const QString msg = tr("文件大小超出允许范围（需在 %1–%2 字节之间，当前 %3 字节）。")
            .arg(RBL_HEADER_BYTES + 1).arg(MAX_RBL_FILE_BYTES).arg(fileSize);
        onLogMessage(msg);
        showResultTip(msg, false);
        return;
    }
    // Read and validate one immutable snapshot: the bytes shown in the
    // confirmation and later uploaded are never reopened from the path.
    const QByteArray uploadBytes = sourceFile.read(fileSize + 1);
    const bool completeRead = uploadBytes.size() == fileSize && sourceFile.atEnd();
    sourceFile.close();
    if (!completeRead) {
        const QString msg = tr("读取固件文件失败或文件大小已变化：%1。").arg(localFile);
        onLogMessage(msg);
        showResultTip(msg, false);
        return;
    }
    if (const QString error = validateRblPackage(uploadBytes); !error.isEmpty()) {
        onLogMessage(error);
        showResultTip(error, false);
        return;
    }

    const QString type = ui->cmbProgramType->currentData().toString();
    if (type != QLatin1String("factory") && type != QLatin1String("download")) {
        onLogMessage(tr("请选择上传目标分区。"));
        return;
    }
    const QString targetDesc = type == QLatin1String("download")
        ? tr("应用程序")
        : tr("出厂备份（factory）");
    const QString consequence = type == QLatin1String("download")
        ? tr("校验通过约 1 秒后重启并安装；校验失败则不会安装或重启。")
        : tr("仅写备份分区，不立即生效、不重启；校验失败时设备拒绝写入。");
    // Bind the confirmed file snapshot and destination to the same operation.
    const auto uploadTarget = WidetempMaintenance::savedAddress();
    const QString confirmText = tr("目标设备：%1\n目标分区：%2\n文件：%3\n\n%4")
        .arg(uploadTarget.toString(), targetDesc, fi.fileName(), consequence);
    if (!UiDialogs::confirm(this, tr("上传固件"), confirmText,
                            tr("确认上传"), tr("取消"), QMessageBox::Information)) {
        onLogMessage(tr("已取消上传操作。"));
        return;
    }

    m_lastKind = UiTransferKind::UploadProgram;
    m_lastUploadType = type;
    m_lastUploadTypeText = type == QLatin1String("factory") ? tr("出厂恢复备份") : tr("应用程序");
    const QString remotePath = type + QLatin1Char('/') + fi.fileName();

    m_worker->setServer(uploadTarget, m_serverPort);
    m_worker->setMaxUploadBytes(MAX_RBL_FILE_BYTES);
    setTransferActive(true);
    onLogMessage(tr("开始上传（已校验 RBL）：%1 -> %2").arg(localFile, remotePath));
    auto check = TftpClientWorker::UploadCheck::Direct;
#ifdef Q_OS_WIN
    if (!uploadTarget.isLoopback())
        check = TftpClientWorker::UploadCheck::ReadIndex;
#endif
    m_worker->startUploadData(uploadBytes, remotePath, check);
}

void TftpClientWidget::setTransferActive(bool active)
{
    m_transferActive = active;
    ui->progressBar->setRange(0, 100);
    if (active) ui->label_6->setText(tr("传输进度"));
    ui->btnStop->setEnabled(active);
    ui->btnSend->setEnabled(!active);
    ui->btnSelectFile->setEnabled(!active);
    ui->btnSelectFile_2->setEnabled(!active);
    ui->btnDownloadSelectedLog->setEnabled(!active);
    if (active) {
        m_resultTimer.stop();
        ui->label_result->hide();
        ui->progressBar->setValue(0);
        if (m_lastKind == UiTransferKind::DownloadLog && (m_downloadingIndex || !m_totalBytes))
            ui->progressBar->setRange(0, 0);
    }
}

bool TftpClientWidget::updateDownloadLocation(qsizetype count)
{
    const auto directory = downloadDir();
    const bool ready = QDir().mkpath(directory);
    ui->label_5->setText(ready
        ? tr("%1 个文件，保存到目录：%2").arg(count).arg(directory)
        : tr("无法创建日志目录：%1").arg(directory));
    ui->label_5->setToolTip(directory);
    const QString tone = ready ? QStringLiteral("muted") : QStringLiteral("danger");
    if (ui->label_5->property("tone").toString() != tone) {
        ui->label_5->setProperty("tone", tone);
        ui->label_5->style()->unpolish(ui->label_5);
        ui->label_5->style()->polish(ui->label_5);
    }
    ui->label_5->update();
    return ready;
}

void TftpClientWidget::on_btnStop_clicked()
{
    if (!m_transferActive)
        return;
    m_worker->stop();
    m_downloadingIndex = false;
    m_selectedLogFileNames.clear();
    m_logSelectionTarget = QHostAddress{};
    m_downloadIndex = 0;
    m_lastKind = UiTransferKind::None;
    m_lastUploadTypeText.clear();
    m_lastUploadType.clear();
    updateDownloadLocation();
    setTransferActive(false);
    ui->label_6->setText(tr("传输进度"));
    ui->progressBar->setValue(0);
    onLogMessage(tr("已取消传输"));
    showResultTip(tr("已取消传输"), false, true);
}

void TftpClientWidget::on_btnDownloadSelectedLog_clicked()
{
    if (m_transferActive)
        return;
    if (m_selectedLogFileNames.isEmpty()) {
        onLogMessage(tr("请先点击“选择日志列表”并选择文件。"));
        return;
    }
    const auto target = WidetempMaintenance::savedAddress();
    if (target != m_logSelectionTarget) {
        m_selectedLogFileNames.clear();
        m_logSelectionTarget = QHostAddress{};
        m_downloadIndex = 0;
        updateDownloadLocation();
        showResultTip(tr("维护目标 IP 已更改，请重新选择新设备的日志文件。"), false);
        return;
    }
    if (!updateDownloadLocation(m_selectedLogFileNames.size())) {
        onLogMessage(ui->label_5->text());
        showResultTip(ui->label_5->text(), false);
        return;
    }
    if (m_downloadIndex < 0 || m_downloadIndex >= m_selectedLogFileNames.size())
        m_downloadIndex = 0;
    m_worker->setServer(target, m_serverPort);
    m_worker->setMaxDownloadBytes(MAX_DOWNLOAD_BYTES);
    const QString fileName = m_selectedLogFileNames[m_downloadIndex];
    const QString remote = QStringLiteral("log/") + fileName;
    const QString local = TftpLogFilePolicy::directChildPath(downloadDir(), fileName);
    if (local.isEmpty()) {
        const auto error = tr("日志文件名或保存路径不安全，已拒绝下载。");
        onLogMessage(error);
        showResultTip(error, false, true);
        m_selectedLogFileNames.clear();
        m_downloadIndex = 0;
        m_logSelectionTarget = QHostAddress{};
        updateDownloadLocation();
        return;
    }
    m_totalBytes = m_completedBytes = 0;
    for (int i = 0; i < m_selectedLogFileNames.size(); ++i) {
        const auto size = m_logSizes.value(m_selectedLogFileNames.at(i), -1);
        if (size < 0) {
            m_totalBytes = 0; // Legacy index: show received bytes and file count.
            break;
        }
        m_totalBytes += size;
        if (i < m_downloadIndex)
            m_completedBytes += size;
    }
    m_lastKind = UiTransferKind::DownloadLog;
    setTransferActive(true);
    onLogMessage(tr("开始下载(%1/%2)：%3 -> %4")
                     .arg(m_downloadIndex + 1)
                     .arg(m_selectedLogFileNames.size())
                     .arg(remote, local));
    m_worker->startDownload(remote, local);
}

void TftpClientWidget::appendLogText(const QString &line)
{
    const bool reading = ui->logText->textCursor().hasSelection();
    QTextCursor cursor(ui->logText->document());
    cursor.movePosition(QTextCursor::End);
    if (!ui->logText->document()->isEmpty())
        cursor.insertText(QStringLiteral("\n"));
    cursor.insertText(line);
    if (!reading) {
        ui->logText->setTextCursor(cursor);
        ui->logText->ensureCursorVisible();
    }
}

void TftpClientWidget::onLogMessage(const QString &msg)
{
    const QString line = QStringLiteral("%1) %2").arg(++m_logLineNo).arg(msg);
    appendLogText(line);

    const QDir logs(QDir(m_applicationDirectory).filePath(QStringLiteral("logs")));
    const QString logName = QStringLiteral("widetemp-desktop.log");
    QFile logFile(logs.filePath(logName));
    const auto bytes = (line + QLatin1Char('\n')).toUtf8();
    if (!logs.mkpath(QStringLiteral("."))) {
        appendLogText(tr("无法写入上位机日志：%1").arg(logFile.fileName()));
    } else {
        if (!rotateLogFileIfNeeded(logs, logName, bytes.size(), m_logMaxBytes, m_logMaxBackups))
            appendLogText(tr("日志轮转失败，将继续追加当前上位机日志：%1").arg(logFile.fileName()));
        if (!logFile.open(QIODevice::Append | QIODevice::Text)
            || logFile.write(bytes) != bytes.size() || !logFile.flush())
            appendLogText(tr("无法写入上位机日志：%1").arg(logFile.fileName()));
    }
}

void TftpClientWidget::onProgressChanged(int percent)
{
    if (m_lastKind == UiTransferKind::DownloadLog) {
        if (!m_downloadingIndex && !m_selectedLogFileNames.isEmpty()) {
            m_completedBytes += m_logSizes.value(m_selectedLogFileNames.at(m_downloadIndex));
            if (m_downloadIndex + 1 < m_selectedLogFileNames.size())
                percent = m_totalBytes > 0 ? qMin(99, int(100.0 * m_completedBytes / m_totalBytes))
                                           : int(100LL * (m_downloadIndex + 1) / m_selectedLogFileNames.size());
        }
        ui->progressBar->setRange(0, 100);
    }
    ui->progressBar->setValue(percent);
}

void TftpClientWidget::onTransferFinished(bool ok, const QString &reason)
{
    if (!m_transferActive)
        return;
    onLogMessage(ok ? tr("传输完成") : tr("传输失败"));

    if (!ok) {
        m_downloadingIndex = false;
        setTransferActive(false);
        showResultTip(reason.isEmpty() ? tr("传输失败：请检查网络、服务器、文件路径或权限")
                                       : reason, false);
        return;
    }

    if (m_lastKind == UiTransferKind::UploadProgram) {
        setTransferActive(false);
        const QString tip = m_lastUploadType == QLatin1String("factory")
            ? tr("出厂备份传输完成，等待控制器校验；通过后写入 factory 分区（未安装、未重启）")
            : tr("应用程序传输完成，等待控制器校验；通过后约 1 秒重启并安装");
        showResultTip(tip, true);
        return;
    }

    if (m_lastKind == UiTransferKind::DownloadLog) {
        if (m_downloadingIndex) {
            m_downloadingIndex = false;
            setTransferActive(false);
            QFile f(indexLocalPath());
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                showResultTip(tr("index.txt 下载成功但无法打开解析"), false);
                return;
            }
            QStringList allNames;
            QString previousName;
            m_logSizes.clear();
            while (!f.atEnd()) {
                const QString line = QString::fromUtf8(f.readLine()).trimmed();
                if (line.startsWith(QLatin1String("#size "))) {
                    bool ok = false;
                    const auto size = line.mid(6).toLongLong(&ok);
                    if (!previousName.isEmpty() && ok && size >= 0 && size <= MAX_DOWNLOAD_BYTES)
                        m_logSizes.insert(previousName, size);
                    previousName.clear();
                    continue;
                }
                previousName.clear();
                if (line.isEmpty())
                    continue;
                if (!TftpLogFilePolicy::isSafeName(line)) {
                    onLogMessage(tr("index.txt 内文件名不合法（跳过）：") + line);
                    continue;
                }
                previousName = line;
                allNames.append(line);
            }
            f.close();
            allNames.removeDuplicates();
            if (allNames.isEmpty()) {
                showResultTip(tr("index.txt 解析后没有任何合法日志文件名"), false);
                return;
            }
            const QStringList picked = showLogPickDialog(this, allNames);
            if (picked.isEmpty()) {
                onLogMessage(tr("未选择任何日志文件"));
                updateDownloadLocation();
                return;
            }

            if (!updateDownloadLocation(picked.size())) {
                m_logSelectionTarget = QHostAddress{};
                onLogMessage(ui->label_5->text());
                showResultTip(ui->label_5->text(), false);
                return;
            }
            m_selectedLogFileNames = picked;
            m_downloadIndex = 0;
            onLogMessage(tr("已选择日志：%1").arg(m_selectedLogFileNames.join(QStringLiteral(", "))));
            showResultTip(tr("索引读取完成，请点击“下载选中日志”开始"), true);
            return;
        }

        if (m_downloadIndex + 1 < m_selectedLogFileNames.size()) {
            m_downloadIndex++;
            m_worker->setMaxDownloadBytes(MAX_DOWNLOAD_BYTES);
            const QString nextName = m_selectedLogFileNames[m_downloadIndex];
            const QString remote = QStringLiteral("log/") + nextName;
            const QString local = TftpLogFilePolicy::directChildPath(downloadDir(), nextName);
            if (local.isEmpty()) {
                setTransferActive(false);
                m_selectedLogFileNames.clear();
                m_downloadIndex = 0;
                m_logSelectionTarget = QHostAddress{};
                const auto error = tr("日志文件名或保存路径不安全，已拒绝下载。");
                onLogMessage(error);
                showResultTip(error, false, true);
                updateDownloadLocation();
                return;
            }
            ui->label_6->setText(tr("文件 %1/%2 · 等待数据").arg(m_downloadIndex + 1)
                                     .arg(m_selectedLogFileNames.size()));
            m_worker->startDownload(remote, local);
            onLogMessage(tr("继续下载(%1/%2)：%3 -> %4")
                             .arg(m_downloadIndex + 1)
                             .arg(m_selectedLogFileNames.size())
                             .arg(remote, local));
            return;
        }
        setTransferActive(false);
        m_downloadIndex = 0;
        showResultTip(tr("日志下载完成，共%1个，保存到：%2")
                          .arg(m_selectedLogFileNames.size())
                          .arg(downloadDir()), true);
        return;
    }
    setTransferActive(false);
    showResultTip(tr("传输完成"), true);
}

void TftpClientWidget::on_btnSelectFile_2_clicked()
{
    if (m_transferActive)
        return;

    m_logSelectionTarget = WidetempMaintenance::savedAddress();
    if (!updateDownloadLocation()) {
        m_selectedLogFileNames.clear();
        m_downloadIndex = 0;
        m_logSelectionTarget = QHostAddress{};
        onLogMessage(ui->label_5->text());
        showResultTip(ui->label_5->text(), false);
        return;
    }
    m_worker->setServer(m_logSelectionTarget, m_serverPort);
    m_worker->setMaxDownloadBytes(MAX_DOWNLOAD_BYTES);
    m_downloadingIndex = true;
    m_lastKind = UiTransferKind::DownloadLog;
    m_selectedLogFileNames.clear();
    m_downloadIndex = 0;

    const QString remote = QStringLiteral("log/index.txt");
    const QString local = indexLocalPath();
    setTransferActive(true);
    onLogMessage(tr("开始下载：%1 -> %2（索引文件）").arg(remote, local));
    m_worker->startDownload(remote, local);
}

void TftpClientWidget::on_btnStop_2_clicked()
{
    ui->logText->clear();
}

void TftpClientWidget::appendAlertRed(const QString &text)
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
