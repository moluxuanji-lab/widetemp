#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "maincontroller.h"
#include "configmanager.h"
#include "canreceiverwidget.h"
#include "cansenderwidget.h"
#include "tftpclientwidget.h"
#include "etherconfigwidget.h"
#include "modbusuptimewidget.h"
#include "deviceconfigdraftwidget.h"
#include "historywidget.h"
#include <QTimer>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QListWidget>
#include <QLineEdit>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabBar>
#include <QStyle>
#include <QToolButton>
#include <QStyleHints>
#include "fluentui.h"
#include "localpreferences.h"
#include "maintenanceendpoint.h"
#include "detectorreadoutstyle.h"
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStatusBar>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    // 创建主控制器（CAN 收发）
    m_controller = new MainController(this);

    auto *canRxWidget = new canreceiverwidget(*m_controller, this);

    auto *canTxWidget = new cansenderwidget(this);
    canTxWidget->setSender(m_controller->m_canSender);

    auto *maintenance = new QStackedWidget(this);
    maintenance->setObjectName(QStringLiteral("maintenanceStack"));
    maintenance->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

    auto *etherPage = new etherconfigwidget(this);
    auto *history = new HistoryWidget(this);
    auto *modbus = new ModbusUptimeWidget(this);
    connect(modbus, &ModbusUptimeWidget::detectorSnapshotReceived,
            history, &HistoryWidget::recordDetectorSnapshot);
    connect(modbus, &ModbusUptimeWidget::detectorStreamInterrupted,
            history, &HistoryWidget::recordDetectorGap);

    auto *menu = new QWidget(maintenance);
    menu->setObjectName(QStringLiteral("maintenanceMenu"));
    auto *menuLayout = new QVBoxLayout(menu);
    menuLayout->setContentsMargins(24, 20, 24, 24);
    menuLayout->setSpacing(8);
    menuLayout->addWidget(FluentUI::title(tr("维护"), "page", menu));
    auto *list = new QWidget(menu);
    list->setMaximumWidth(680);
    auto *rows = new QVBoxLayout(list);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(8);
    auto *rowLine = new QHBoxLayout;
    rowLine->setContentsMargins(0, 0, 0, 0);
    rowLine->addWidget(list, 1);
    rowLine->addStretch(0);
    menuLayout->addLayout(rowLine);
    menuLayout->addStretch();
    maintenance->addWidget(menu);

    const auto addTool = [=](const QString &label, const QString &hint, const QString &id, int iconId, QWidget *tool) {
        auto *panel = new QWidget(maintenance);
        panel->setObjectName(id + QStringLiteral("Page"));
        auto *layout = new QVBoxLayout(panel);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto *bar = new QWidget(panel);
        auto *barLayout = new QHBoxLayout(bar);
        barLayout->setContentsMargins(24, 12, 24, 0);
        auto *back = new QPushButton(tr("‹ 返回维护"), bar);
        back->setObjectName(id + QStringLiteral("Back"));
        back->setAccessibleName(tr("返回维护菜单"));
        barLayout->addWidget(back);
        barLayout->addStretch();
        layout->addWidget(bar);
        layout->addWidget(tool, 1);
        maintenance->addWidget(panel);
        auto *button = new QPushButton(list);
        button->setObjectName(id + QStringLiteral("Entry"));
        button->setAccessibleName(label);
        button->setAccessibleDescription(hint);
        button->setToolTip(hint);
        button->setProperty("maintenanceEntry", true);
        auto *row = new QHBoxLayout(button);
        row->setContentsMargins(12, 4, 12, 4);
        row->setSpacing(12);
        auto *icon = new QLabel(button);
        icon->setObjectName(id + QStringLiteral("Icon"));
        icon->setProperty("maintenanceIcon", iconId);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        icon->setPixmap(FluentUI::pageIcon(iconId, qApp->palette().color(QPalette::Highlight)).pixmap(18, 18));
        row->addWidget(icon);
        auto *name = new QLabel(label, button);
        name->setAttribute(Qt::WA_TransparentForMouseEvents);
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        row->addWidget(name, 1);
        auto *arrow = new QLabel(QStringLiteral("›"), button);
        arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
        arrow->setProperty("tone", "muted");
        row->addWidget(arrow);
        rows->addWidget(button);
        connect(button, &QPushButton::clicked, panel, [=] { maintenance->setCurrentWidget(panel); back->setFocus(); });
        connect(back, &QPushButton::clicked, menu, [=] { maintenance->setCurrentWidget(menu); button->setFocus(); });
    };
    addTool(tr("Modbus"), tr("查看运行状态、版本及探测器"), QStringLiteral("maintenanceModbus"), 7, modbus);
    auto *files = new QScrollArea;
    files->setFrameShape(QFrame::NoFrame);
    files->setWidgetResizable(true);
    files->setWidget(new TftpClientWidget);
    addTool(tr("文件传输"), tr("程序上传、日志下载"), QStringLiteral("maintenanceFiles"), 4, files);

    struct NavPage {
        QWidget *widget;
        QString title;
        int iconId;
        bool wrapScroll;
    };
    const QVector<NavPage> navPages = {
        {maintenance, tr("维护"), 7, false},
        {new DeviceConfigDraftWidget(this), tr("设备配置"), 8, true},
        {history, tr("历史记录"), 6, true},
        {canRxWidget, tr("CAN接收"), 1, true},
        {canTxWidget, tr("CAN发送"), 2, true},
        {etherPage, tr("网关配置"), 5, true},
    };
    for (const auto &entry : navPages) {
        QWidget *tabWidgetPage = entry.widget;
        if (entry.wrapScroll) {
            auto *view = new QScrollArea;
            view->setFrameShape(QFrame::NoFrame);
            view->setWidgetResizable(true);
            view->setWidget(entry.widget);
            tabWidgetPage = view;
        }
        ui->tabWidget->addTab(tabWidgetPage, entry.title);
    }

    setWindowTitle(tr("宽温灭火上位机"));
    ui->centralwidget->setObjectName(QStringLiteral("workbench"));
    ui->tabWidget->setObjectName(QStringLiteral("workbenchPages"));
    // The hidden tabs must not intercept keyboard navigation between the rail and page.
    ui->tabWidget->setFocusPolicy(Qt::NoFocus);
    ui->tabWidget->tabBar()->setFocusPolicy(Qt::NoFocus);
    ui->tabWidget->tabBar()->hide();

    const auto applyUnits = [modbus](const DetectorReadoutStyle::Units &units) {
        modbus->setReadoutUnits(units);
    };
    applyUnits(DetectorReadoutStyle::saved());

    auto *settingsPage = new QWidget;
    settingsPage->setMaximumWidth(1080);
    auto *settings = new QVBoxLayout(settingsPage);
    settings->setContentsMargins(24, 20, 24, 24);
    settings->setSpacing(12);
    settings->addWidget(FluentUI::title(tr("上位机设置"), "page", settingsPage));
    settings->addWidget(FluentUI::title(tr("这些设置只保存在本机，不会写入控制器。"), "bodyQuiet", settingsPage));

    auto *appearance = FluentUI::card(tr("外观"), settingsPage);
    auto *appearanceForm = new QFormLayout;
    appearanceForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto *theme = new QComboBox;
    theme->setObjectName(QStringLiteral("workbenchTheme"));
    theme->addItems({tr("浅色"), tr("深色"), tr("跟随系统")});
    theme->setMinimumWidth(120);
    theme->setMaximumWidth(260);
    theme->setCurrentIndex(FluentUI::choice());
    auto *themeLabel = new QLabel(tr("应用主题"), settingsPage);
    themeLabel->setBuddy(theme);
    appearanceForm->addRow(themeLabel, theme);
    appearance->addLayout(appearanceForm);
    settings->addWidget(appearance->parentWidget());

    auto *endpoint = FluentUI::card(tr("维护连接"), settingsPage);
    auto *endpointForm = new QFormLayout;
    endpointForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto *targetIp = new QLineEdit(WidetempMaintenance::savedAddress().toString());
    targetIp->setObjectName(QStringLiteral("maintenanceTargetIp"));
    targetIp->setMaximumWidth(260);
    auto *targetLabel = new QLabel(tr("控制器维护口 IP"));
    targetLabel->setBuddy(targetIp);
    targetIp->setAccessibleName(targetLabel->text());
    endpointForm->addRow(targetLabel, targetIp);
    endpoint->addLayout(endpointForm);
    auto *targetResult = FluentUI::title(
        tr("Modbus、设备配置和文件传输共用。仅设置上位机连接目标，不改控制器或本机网卡。"),
        "bodyQuiet", settingsPage);
    targetResult->setObjectName(QStringLiteral("maintenanceTargetMessage"));
    targetResult->setWordWrap(true);
    endpoint->addWidget(targetResult);
    auto *saveTarget = new QPushButton(tr("保存维护目标 IP"));
    saveTarget->setObjectName(QStringLiteral("saveMaintenanceTargetIp"));
    endpoint->addWidget(saveTarget, 0, Qt::AlignLeft);
    connect(saveTarget, &QPushButton::clicked, this, [=] {
        const auto error = WidetempMaintenance::saveAddress(targetIp->text());
        if (error.isEmpty()) {
            targetIp->setText(WidetempMaintenance::savedAddress().toString());
            modbus->refreshMaintenanceTarget();
        }
        targetResult->setText(error.isEmpty()
            ? tr("已保存。Modbus 请断开并重新连接；设备配置需先读取新设备。进行中的操作不切换。")
            : error);
    });
    settings->addWidget(endpoint->parentWidget());

    auto *display = FluentUI::card(tr("探测器显示"), settingsPage);
    auto *displayForm = new QFormLayout;
    displayForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto *count = new QSpinBox;
    count->setObjectName(QStringLiteral("modbusDetectorDisplayCount"));
    count->setRange(1, DetectorTelemetry::MaxDetectors);
    count->setValue(qMin(modbus->displayCount(), DetectorTelemetry::MaxDetectors));
    auto *countLabel = new QLabel(tr("本机显示数量"), settingsPage);
    auto *countBox = FluentUI::numberBox(count, tr("减少探测器显示数量"), tr("增加探测器显示数量"),
                                         QStringLiteral("detectorDisplay"));
    countLabel->setBuddy(countBox->focusProxy());
    countBox->focusProxy()->setAccessibleName(countLabel->text());
    countBox->setMaximumWidth(160);
    displayForm->addRow(countLabel, countBox);
    display->addLayout(displayForm);
    auto *countSummary = FluentUI::title(QString(), "bodyQuiet", settingsPage);
    countSummary->setObjectName(QStringLiteral("detectorDisplaySummary"));
    const auto describeCount = [this, countSummary](int value) {
        const int cards = qMin(value, DetectorTelemetry::MaxDetectors);
        countSummary->setText(tr("Modbus 维护显示 %1 个探测器（协议最多 %2 个）。")
                              .arg(cards).arg(DetectorTelemetry::MaxDetectors));
    };
    describeCount(count->value());
    display->addWidget(countSummary);
    settings->addWidget(display->parentWidget());

    namespace Readout = DetectorReadoutStyle;
    auto *unitCard = FluentUI::card(tr("探测器读数单位"), settingsPage);
    auto *hintUnit = FluentUI::title(
        tr("仅改显示标签，不换算数值。原生单位为 ℃、mg/m³、ppm；烟雾或 CO 选 % 不会计算百分比，仅在数值本身已表示百分比时使用。"),
        "bodyQuiet", settingsPage);
    hintUnit->setWordWrap(true);
    unitCard->addWidget(hintUnit);
    auto *unitForm = new QFormLayout;
    unitForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const auto preferences = Readout::saved();
    const std::array<QString, Readout::Count> names{tr("温度"), tr("烟雾"), tr("CO")};
    const std::array<QString, Readout::Count> ids{QStringLiteral("Temperature"), QStringLiteral("Smoke"), QStringLiteral("Co")};
    std::array<QComboBox *, Readout::Count> choices{};
    std::array<QLineEdit *, Readout::Count> custom{};
    for (int i = 0; i < Readout::Count; ++i) {
        auto *controls = new QWidget;
        auto *stack = new QVBoxLayout(controls);
        stack->setContentsMargins(0, 0, 0, 0);
        stack->setSpacing(4);
        auto *combo = new QComboBox(controls);
        choices[i] = combo;
        const auto presets = Readout::presets(static_cast<Readout::Metric>(i));
        combo->addItems(presets);
        combo->addItem(tr("自定义标签"));
        combo->setCurrentIndex(preferences[i].selection);
        combo->setObjectName(QStringLiteral("detectorUnitChoice") + ids[i]);
        combo->setAccessibleName(tr("%1单位标签").arg(names[i]));
        auto *input = new QLineEdit(preferences[i].custom, controls);
        custom[i] = input;
        input->setObjectName(QStringLiteral("detectorUnitCustom") + ids[i]);
        input->setAccessibleName(tr("%1自定义标签").arg(names[i]));
        input->setPlaceholderText(tr("不超过 16 个字符"));
        input->setVisible(combo->currentIndex() == presets.size());
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), input,
                [input, presetCount = int(presets.size())](int index) { input->setVisible(index == presetCount); });
        stack->addWidget(combo);
        stack->addWidget(input);
        auto *caption = new QLabel(names[i]);
        caption->setBuddy(combo);
        unitForm->addRow(caption, controls);
    }
    unitCard->addLayout(unitForm);
    auto *unitResult = FluentUI::title(QString(), "bodyQuiet", settingsPage);
    unitResult->setObjectName(QStringLiteral("detectorUnitResult"));
    unitResult->setWordWrap(true);
    unitCard->addWidget(unitResult);
    auto *saveUnits = new QPushButton(tr("保存读数单位标签"));
    saveUnits->setObjectName(QStringLiteral("saveDetectorUnits"));
    unitCard->addWidget(saveUnits, 0, Qt::AlignLeft);
    connect(saveUnits, &QPushButton::clicked, this, [=] {
        Readout::Units units{};
        for (int i = 0; i < Readout::Count; ++i) {
            units[i] = {choices[i]->currentIndex(), custom[i]->text()};
            const auto metric = static_cast<Readout::Metric>(i);
            if (units[i].selection == int(Readout::presets(metric).size())) {
                const auto error = Readout::validateCustom(metric, units[i].custom);
                if (!error.isEmpty()) {
                    unitResult->setText(tr("%1：%2").arg(names[i], error));
                    custom[i]->setFocus();
                    return;
                }
            }
        }
        const auto error = Readout::save(units);
        if (error.isEmpty())
            applyUnits(units);
        unitResult->setText(error.isEmpty() ? tr("已保存。读数标签已更新，数值不变。") : error);
    });
    settings->addWidget(unitCard->parentWidget());

    auto *network = FluentUI::card(tr("本机通信"), settingsPage);
    auto *networkForm = new QFormLayout;
    networkForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const auto saved = ConfigManager::savedNetworkSettings();
    const auto addNumber = [this, networkForm](const QString &label, int value, int maximum,
                                               const QString &name) {
        auto *input = new QSpinBox;
        input->setRange(1, maximum);
        input->setValue(value);
        auto *box = FluentUI::numberBox(input, tr("减小%1").arg(label), tr("增大%1").arg(label), name);
        box->setMaximumWidth(160);
        auto *caption = new QLabel(label);
        caption->setBuddy(box->focusProxy());
        box->focusProxy()->setAccessibleName(label);
        networkForm->addRow(caption, box);
        return input;
    };
    const auto addText = [networkForm](const QString &label, const QString &value, const QString &name) {
        auto *input = new QLineEdit(value);
        input->setObjectName(name);
        input->setAccessibleName(label);
        input->setMaximumWidth(260);
        networkForm->addRow(label, input);
        return input;
    };
    auto *canRxIp = addText(tr("CAN 接收来源 IP"), saved.canRxAddress, QStringLiteral("localCanRxIp"));
    auto *canRxPort = addNumber(tr("CAN 监听端口"), saved.canRxPort, 65535, QStringLiteral("localCanRxPort"));
    auto *canTxIp = addText(tr("CAN 发送目标 IP"), saved.canTxAddress, QStringLiteral("localCanTxIp"));
    auto *canTxPort = addNumber(tr("CAN 发送目标端口"), saved.canTxPort, 65535, QStringLiteral("localCanTxPort"));
    auto *canTxInterface = new QComboBox(settingsPage);
    canTxInterface->setObjectName(QStringLiteral("localCanTxInterface"));
    canTxInterface->setAccessibleName(tr("CAN 发送本机网卡"));
    canTxInterface->setMaximumWidth(260);
    canTxInterface->addItem(tr("自动（系统默认路由）"), QString());
    bool savedIfaceFound = saved.canTxBindAddress.isEmpty();
    for (const auto &opt : NetworkManager::availableIpv4Interfaces()) {
        canTxInterface->addItem(opt.label, opt.address);
        if (opt.address == saved.canTxBindAddress)
            savedIfaceFound = true;
    }
    if (!saved.canTxBindAddress.isEmpty() && !savedIfaceFound)
        canTxInterface->addItem(tr("%1（当前未检测到）").arg(saved.canTxBindAddress), saved.canTxBindAddress);
    const int savedIfaceIdx = canTxInterface->findData(saved.canTxBindAddress);
    canTxInterface->setCurrentIndex(savedIfaceIdx >= 0 ? savedIfaceIdx : 0);
    networkForm->addRow(tr("CAN 发送本机网卡"), canTxInterface);
    auto *canTimeout = addNumber(tr("CAN 离线超时（秒）"), saved.canTimeoutSec,
                                 ConfigManager::maxTimeoutSec, QStringLiteral("localCanTimeout"));
    network->addLayout(networkForm);
    auto *networkMessage = FluentUI::title(tr("保存后重新打开上位机生效。"), "bodyQuiet", settingsPage);
    networkMessage->setWordWrap(true);
    network->addWidget(networkMessage);
    auto *saveNetwork = new QPushButton(tr("保存本机通信设置"));
    saveNetwork->setObjectName(QStringLiteral("saveLocalNetworkSettings"));
    network->addWidget(saveNetwork, 0, Qt::AlignLeft);
    connect(saveNetwork, &QPushButton::clicked, this, [=] {
        LocalNetworkSettings input;
        input.canRxAddress = canRxIp->text();
        input.canRxPort = canRxPort->value();
        input.canTxAddress = canTxIp->text();
        input.canTxPort = canTxPort->value();
        input.canTxBindAddress = canTxInterface->currentData().toString();
        input.canTimeoutSec = canTimeout->value();
        const auto error = ConfigManager::saveNetworkSettings(input);
        networkMessage->setText(error.isEmpty() ? tr("已保存。重新打开上位机后生效，控制器不受影响。") : error);
    });
    settings->addWidget(network->parentWidget());

    auto *about = FluentUI::card(tr("关于"), settingsPage);
    about->addWidget(new QLabel(tr("宽温灭火上位机 · 版本 %1").arg(QCoreApplication::applicationVersion()), settingsPage));
    settings->addWidget(about->parentWidget());
    settings->addStretch();

    auto *settingsScroll = new QScrollArea;
    settingsScroll->setFrameShape(QFrame::NoFrame);
    settingsScroll->setWidgetResizable(true);
    settingsScroll->setWidget(settingsPage);
    const int settingsIndex = ui->tabWidget->addTab(settingsScroll, tr("设置"));

    auto *rail = new QFrame(ui->centralwidget);
    rail->setObjectName(QStringLiteral("rail"));
    rail->setFixedWidth(176);
    auto *railLayout = new QVBoxLayout(rail);
    railLayout->setContentsMargins(12, 16, 12, 12);
    railLayout->setSpacing(12);
    auto *railTitle = FluentUI::title(tr("宽温灭火上位机"), "brand", rail);
    auto *railHead = new QHBoxLayout;
    auto *toggle = new QToolButton(rail);
    toggle->setObjectName(QStringLiteral("navigationToggle"));
    toggle->setText(QStringLiteral("☰"));
    toggle->setToolTip(tr("折叠或展开导航"));
    toggle->setAccessibleName(toggle->toolTip());
    toggle->setAutoRaise(true);
    toggle->setFixedSize(34, 32);
    railHead->addWidget(toggle);
    railHead->addWidget(railTitle, 1);
    railLayout->addLayout(railHead);
    auto *nav = new QListWidget(rail);
    nav->setObjectName(QStringLiteral("primaryNav"));
    nav->setAccessibleName(tr("主导航"));
    nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    for (int i = 0; i < navPages.size(); ++i) {
        const int icon = navPages.at(i).iconId;
        auto *item = new QListWidgetItem(FluentUI::pageIcon(icon, qApp->palette().windowText().color()),
                                         ui->tabWidget->tabText(i), nav);
        item->setSizeHint(QSize(0, 36));
        item->setToolTip(item->text());
        item->setData(Qt::AccessibleTextRole, item->text());
        item->setData(Qt::UserRole, icon);
    }
    nav->setItemDelegate(new FluentUI::NavigationLabels(nav));
    railLayout->addWidget(nav, 1);
    auto *gear = new QPushButton(FluentUI::gear(qApp->palette().windowText().color()), tr("设置"), rail);
    gear->setObjectName(QStringLiteral("settingsNav"));
    gear->setAccessibleName(tr("上位机设置"));
    gear->setCheckable(true);
    gear->setMinimumHeight(36);
    railLayout->addWidget(gear);
    ui->gridLayout_5->setContentsMargins(0, 0, 0, 0);
    ui->gridLayout_5->setSpacing(0);
    ui->gridLayout_5->removeWidget(ui->tabWidget);
    ui->gridLayout_5->addWidget(rail, 0, 0);
    ui->gridLayout_5->addWidget(ui->tabWidget, 0, 1);
    ui->gridLayout_5->setColumnStretch(1, 1);
    connect(nav, &QListWidget::currentRowChanged, this, [this](int row) { if (row >= 0) ui->tabWidget->setCurrentIndex(row); });
    connect(ui->tabWidget, &QTabWidget::currentChanged, this, [nav, gear, settingsIndex](int row) {
        nav->setCurrentRow(row == settingsIndex ? -1 : row);
        gear->setChecked(row == settingsIndex);
    });
    connect(gear, &QPushButton::clicked, this, [this, settingsIndex, gear] {
        ui->tabWidget->setCurrentIndex(settingsIndex);
        gear->setChecked(true);
    });
    connect(count, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, count, modbus, describeCount](int value) {
        modbus->setDisplayCount(value);
        const int persisted = qMin(modbus->displayCount(), DetectorTelemetry::MaxDetectors);
        if (persisted != value) {
            const QSignalBlocker restore(count);
            count->setValue(persisted);
            statusBar()->showMessage(tr("无法保存探测器数量，仍使用原设置。"), 5000);
        }
        describeCount(persisted);
    });
    const auto applyRail = [rail, nav, gear, railTitle, toggle](bool compact) {
        toggle->setChecked(compact);
        if (nav->property("compact").isValid() && nav->property("compact").toBool() == compact) return;
        rail->setFixedWidth(compact ? 58 : 204);
        railTitle->setVisible(!compact);
        nav->setProperty("compact", compact);
        nav->viewport()->update();
        gear->setProperty("compact", compact);
        gear->setText(compact ? QString() : tr("设置"));
        gear->style()->unpolish(gear);
        gear->style()->polish(gear);
    };
    toggle->setCheckable(true);
    connect(toggle, &QToolButton::clicked, this, applyRail);
    const bool initiallyCompact = width() < 1008;
    new FluentUI::ResizeObserver(this, [this, applyRail, lastCompact = initiallyCompact]() mutable {
        const bool compact = width() < 1008;
        if (compact == lastCompact) return;
        lastCompact = compact;
        applyRail(compact);
    });
    applyRail(initiallyCompact);

    const auto updateTheme = [this, gear, nav, list](int index) {
        FluentUI::requestNativeScheme(index);
        const bool dark = FluentUI::useDark(index);
        FluentUI::applyTheme(dark);
        FluentUI::applyNativeTitleBar(*this, dark);
        const auto color = qApp->palette().windowText().color();
        gear->setIcon(FluentUI::gear(color));
        for (int i = 0; i < nav->count(); ++i) {
            auto *item = nav->item(i);
            item->setIcon(FluentUI::pageIcon(item->data(Qt::UserRole).toInt(), color));
        }
        const auto accent = qApp->palette().color(QPalette::Highlight);
        for (auto *label : list->findChildren<QLabel *>()) {
            const auto icon = label->property("maintenanceIcon");
            if (icon.isValid())
                label->setPixmap(FluentUI::pageIcon(icon.toInt(), accent).pixmap(18, 18));
        }
    };
    connect(theme, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, theme, updateTheme](int index) {
        if (!LocalPreferences::saveThemeChoice(index)) {
            const QSignalBlocker restore(theme);
            theme->setCurrentIndex(LocalPreferences::themeChoice());
            statusBar()->showMessage(tr("无法保存主题，仍使用原设置。"), 5000);
            return;
        }
        updateTheme(index);
    });
#if QT_VERSION >= QT_VERSION_CHECK(6,5,0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [theme, updateTheme] {
        if (theme->currentIndex() == 2 || FluentUI::highContrast()) updateTheme(theme->currentIndex());
    }, Qt::QueuedConnection);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6,10,0)
    connect(QGuiApplication::styleHints()->accessibility(), &QAccessibilityHints::contrastPreferenceChanged,
            this, [theme, updateTheme] { updateTheme(theme->currentIndex()); }, Qt::QueuedConnection);
#endif
#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6,0,0)
    m_lastSystemContrast = FluentUI::highContrast();
    connect(this, &MainWindow::systemContrastChanged, this, [theme, updateTheme] {
        updateTheme(theme->currentIndex());
    });
#endif
    nav->setCurrentRow(0);
}

#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6,0,0)
bool MainWindow::nativeEvent(const QByteArray &type, void *message, qintptr *result)
{
    auto *msg = static_cast<MSG *>(message);
    if (msg->message == WM_SETTINGCHANGE || msg->message == WM_THEMECHANGED ||
        msg->message == WM_SYSCOLORCHANGE || msg->message == WM_ACTIVATE) {
        // Both notifications may arrive for the same change, before the new palette is final.
        if (!m_contrastCheckQueued) {
            m_contrastCheckQueued = true;
            QTimer::singleShot(0, this, [this] {
                m_contrastCheckQueued = false;
                const bool active = FluentUI::highContrast();
                if (m_lastSystemContrast != active) {
                    m_lastSystemContrast = active;
                    emit systemContrastChanged();
                }
            });
        }
    }
    return QMainWindow::nativeEvent(type, message, result);
}
#endif

MainWindow::~MainWindow()
{
    delete ui;
}
