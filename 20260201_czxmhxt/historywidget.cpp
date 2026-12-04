#include "historywidget.h"

#include <QAbstractTableModel>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

class HistoryLocalTable final : public QAbstractTableModel {
public:
    explicit HistoryLocalTable(QObject *p) : QAbstractTableModel(p) {}
    int rowCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : 7; }
    QVariant data(const QModelIndex &idx, int role) const override
    {
        return idx.isValid() && role == Qt::DisplayRole
            ? QVariant(History::localFields(rows.at(idx.row())).at(idx.column())) : QVariant();
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
            const QStringList names{tr("时间 (UTC)"), tr("探测器"), tr("温度 (°C)"),
                tr("烟雾 (mg/m³)"), tr("CO (ppm)"), tr("状态码"), tr("状态说明")};
            return names.value(section);
        }
        return QAbstractTableModel::headerData(section, orientation, role);
    }
    void replace(QVector<History::LocalSample> data)
    {
        beginResetModel();
        rows = std::move(data);
        endResetModel();
    }
    QVector<History::LocalSample> rows;
};

class HistoryMcuTable final : public QAbstractTableModel {
public:
    explicit HistoryMcuTable(QObject *p) : QAbstractTableModel(p) {}
    int rowCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex &parent) const override { return parent.isValid() ? 0 : 4 + 2 * History::DetectorCount; }
    QVariant data(const QModelIndex &idx, int role) const override
    {
        return idx.isValid() && role == Qt::DisplayRole
            ? QVariant(History::mcuFields(rows.at(idx.row())).at(idx.column())) : QVariant();
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
            return QAbstractTableModel::headerData(section, orientation, role);
        if (section == 0) return tr("来源文件");
        if (section == 1) return tr("行号");
        if (section == 2) return tr("MCU 时间（无时区）");
        if (section == 3 + 2 * History::DetectorCount) return tr("BMS 温度原值");
        return (section % 2 == 1 ? tr("探测器 %1 温度原值") : tr("探测器 %1 烟雾原值"))
            .arg(1 + (section - 3) / 2);
    }
    void replace(QVector<History::McuRecord> data)
    {
        beginResetModel();
        rows = std::move(data);
        endResetModel();
    }
    QVector<History::McuRecord> rows;
};

namespace {
QTableView *tableFor(QWidget *page, QAbstractItemModel *model)
{
    auto table = new QTableView(page);
    table->setModel(model);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setDefaultSectionSize(130);
    table->horizontalHeader()->resizeSection(0, 180);
    return table;
}

QString pickCsv(QWidget *parent, const QString &caption, const QString &name)
{
    QString file = QFileDialog::getSaveFileName(parent, caption, name, QObject::tr("CSV (*.csv)"));
    if (!file.isEmpty() && !file.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive)) {
        const QString withSuffix = file + QStringLiteral(".csv");
        if (QFileInfo::exists(withSuffix) && QMessageBox::question(parent, caption,
            QObject::tr("%1 已存在。要覆盖这个 CSV 文件吗？").arg(withSuffix)) != QMessageBox::Yes)
            return {};
        file = withSuffix;
    }
    return file;
}
}

HistoryWidget::HistoryWidget(QWidget *parent)
    : QWidget(parent),
      m_localTable(new HistoryLocalTable(this)),
      m_mcuTable(new HistoryMcuTable(this)),
      m_localHint(new QLabel(this)),
      m_mcuHint(new QLabel(this)),
      m_refreshTimer(new QTimer(this))
{
    auto tabs = new QTabWidget(this);
    auto outer = new QVBoxLayout(this);
    outer->addWidget(tabs);

    auto local = new QWidget(tabs);
    auto localLayout = new QVBoxLayout(local);
    auto exportLocalButton = new QPushButton(tr("导出本机历史 CSV…"), local);
    auto refreshButton = new QPushButton(tr("刷新本机历史"), local);
    auto localActions = new QHBoxLayout;
    localActions->addWidget(refreshButton);
    localActions->addWidget(exportLocalButton);
    localActions->addStretch();
    localLayout->addWidget(m_localHint);
    localLayout->addLayout(localActions);
    localLayout->addWidget(tableFor(local, m_localTable));
    tabs->addTab(local, tr("本机历史"));

    auto mcu = new QWidget(tabs);
    auto mcuLayout = new QVBoxLayout(mcu);
    auto openButton = new QPushButton(tr("导入已下载的 MCU 日志…"), mcu);
    auto exportMcuButton = new QPushButton(tr("导出当前 MCU 日志 CSV…"), mcu);
    exportMcuButton->setEnabled(false);
    auto mcuActions = new QHBoxLayout;
    mcuActions->addWidget(openButton);
    mcuActions->addWidget(exportMcuButton);
    mcuActions->addStretch();
    mcuLayout->addWidget(m_mcuHint);
    mcuLayout->addLayout(mcuActions);
    mcuLayout->addWidget(tableFor(mcu, m_mcuTable));
    tabs->addTab(mcu, tr("MCU 日志"));

    for (auto *hint : {m_localHint, m_mcuHint}) {
        hint->setWordWrap(true);
        hint->setTextFormat(Qt::PlainText);
    }
    m_mcuHint->setText(tr("先用文件传输功能按需下载 data.log 或 data_0.log–data_94.log，再选择本地文件。"
                          "这里只读取原值，不主动访问设备；MCU 日志未记录 CO 或状态。"));
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!dir.isEmpty())
        m_localStore = std::make_unique<History::LocalStore>(QDir(dir).filePath(QStringLiteral("history-v1.sqlite")));
    exportLocalButton->setEnabled(m_localStore && m_localStore->isOpen());
    refreshLocal();

    connect(refreshButton, &QPushButton::clicked, this, &HistoryWidget::refreshLocal);
    connect(exportLocalButton, &QPushButton::clicked, this, &HistoryWidget::exportLocal);
    connect(openButton, &QPushButton::clicked, this, &HistoryWidget::importMcuFiles);
    connect(exportMcuButton, &QPushButton::clicked, this, &HistoryWidget::exportMcu);
    connect(m_mcuTable, &QAbstractItemModel::modelReset, this, [=] {
        exportMcuButton->setEnabled(!m_mcuTable->rows.isEmpty());
    });
    m_refreshTimer->setInterval(1000);
    m_refreshTimer->setSingleShot(true);
    connect(m_refreshTimer, &QTimer::timeout, this, &HistoryWidget::refreshLocal);
}

HistoryWidget::~HistoryWidget() = default;

bool HistoryWidget::appendLocalSample(const History::LocalSample &sample)
{
    if (!m_localStore)
        return false;
    QString error;
    if (!m_localStore->append(sample, error)) {
        m_appendError = true;
        m_localHint->setText(tr("本机记录未保存：%1").arg(error));
        return false;
    }
    m_appendError = false;
    m_gotLocalSample = true;
    if (!m_refreshTimer->isActive())
        m_refreshTimer->start();
    return true;
}

void HistoryWidget::refreshLocal()
{
    if (!m_localStore) {
        m_localHint->setText(tr("无法确定本机历史的数据目录。"));
        return;
    }
    QString error;
    auto data = m_localStore->recent(error);
    if (!error.isEmpty()) {
        m_localHint->setText(tr("无法读取本机历史：%1").arg(error));
        return;
    }
    m_localTable->replace(std::move(data));
    if (!m_appendError) {
        m_localHint->setText((m_gotLocalSample
            ? tr("仅记录通过校验的卡片数据；缺测留空。")
            : tr("本次会话尚未收到有效探测器卡片样本，不记录旧 UDP 或运行时间。")) +
            tr(" 显示最近 %1 行（共显示 %2 行），CSV 导出包含全部已保存记录。")
                .arg(History::LatestLocalRows).arg(m_localTable->rows.size()));
    }
}

void HistoryWidget::importMcuFiles()
{
    const auto paths = QFileDialog::getOpenFileNames(this, tr("选择本机上的 MCU 数据日志"), {},
        tr("MCU 数据日志 (data.log data_*.log)"));
    if (paths.isEmpty())
        return;
    auto imported = History::importMcuLogs(paths);
    if (!imported.fatalError.isEmpty()) {
        m_mcuHint->setText(tr("本次导入未应用：%1").arg(imported.fatalError));
        return;
    }
    const auto summary = tr("读入 %1 行，跳过无法解析的 %2 行。")
        .arg(imported.records.size()).arg(imported.rejectedLines);
    const auto skipped = imported.fileErrors.isEmpty()
        ? QString() : tr(" 未读入文件：%1。").arg(imported.fileErrors.join(QStringLiteral("，")));
    if (imported.records.isEmpty()) {
        m_mcuHint->setText(tr("未找到完整记录，保留上次结果。") + summary + skipped);
        return;
    }
    m_mcuTable->replace(std::move(imported.records));
    m_mcuHint->setText(summary + skipped + tr(" 时间沿用 MCU 写入值，固件未记录时区、CO 或状态。"));
}

void HistoryWidget::exportLocal()
{
    const QString filename = pickCsv(this, tr("导出本机历史"), QStringLiteral("local-history.csv"));
    if (filename.isEmpty())
        return;
    QString error;
    if (!m_localStore || !m_localStore->exportCsv(filename, error))
        QMessageBox::warning(this, tr("导出失败"), error);
}

void HistoryWidget::exportMcu()
{
    if (m_mcuTable->rows.isEmpty())
        return;
    const QString filename = pickCsv(this, tr("导出 MCU 日志"), QStringLiteral("mcu-history.csv"));
    if (filename.isEmpty())
        return;
    QString error;
    if (!History::exportMcuCsv(filename, m_mcuTable->rows, error))
        QMessageBox::warning(this, tr("导出失败"), error);
}
