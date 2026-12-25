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
#include <QShortcut>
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
    list->setMaximumWidth(760);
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
        barLayout->setContentsMargins(24, 12, 24, 4);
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
        icon->setPixmap(FluentUI::pageIcon(iconId, qApp->palette().color(QPalette::Highlight)).pixmap(24, 24));
        row->addWidget(icon);
        auto *name = new QLabel(label, button);
        name->setAttribute(Qt::WA_TransparentForMouseEvents);
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto *description = new QVBoxLayout;
        description->setSpacing(2);
        auto font = name->font();
        font.setWeight(QFont::DemiBold);
        name->setFont(font);
        description->addWidget(name);
        auto *detail = FluentUI::title(hint, "bodyQuiet", button);
        detail->setAttribute(Qt::WA_TransparentForMouseEvents);
        description->addWidget(detail);
        row->addLayout(description, 1);
        button->setMinimumHeight(qMax(68, name->fontMetrics().height()*2+24));
        auto *arrow = new QLabel(QStringLiteral("›"), button);
        arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
        arrow->setProperty("tone", "muted");
        row->addWidget(arrow);
        rows->addWidget(button);
        connect(button, &QPushButton::clicked, panel, [=] { maintenance->setCurrentWidget(panel); back->setFocus(); });
        connect(back, &QPushButton::clicked, menu, [=] { maintenance->setCurrentWidget(menu); button->setFocus(); });
    };
    addTool(tr("Modbus"), tr("运行状态、版本与探测器"), QStringLiteral("maintenanceModbus"), 7, modbus);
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
        {canRxWidget, tr("CAN 接收"), 1, true},
        {canTxWidget, tr("CAN 发送"), 2, true},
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
    settingsPage->setMaximumWidth(984);
    auto *settings = new QVBoxLayout(settingsPage);
    settings->setContentsMargins(24, 20, 24, 24);
    settings->setSpacing(12);
    settings->addWidget(FluentUI::title(tr("设置"), "page", settingsPage));

    auto *appearance = FluentUI::card(tr("外观"), settingsPage);
    auto *appearanceForm = new QFormLayout;
    appearanceForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto *theme = new QComboBox;
    theme->setObjectName(QStringLiteral("workbenchTheme"));
    theme->addItems({tr("浅色"), tr("深色"), tr("跟随系统")});
    theme->setMinimumWidth(120);
    theme->setMaximumWidth(260);
    theme->setCurrentIndex(FluentUI::choice());
    auto *themeLabel = new QLabel(tr("主题"), settingsPage);
    themeLabel->setBuddy(theme);
    FluentUI::addFormRow(appearanceForm, themeLabel, theme);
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
    FluentUI::addFormRow(endpointForm, targetLabel, targetIp);
    endpoint->addLayout(endpointForm);
    auto *targetHelp = FluentUI::title(
        tr("Modbus、设备配置和文件传输共用，不改控制器或网卡。"),
        "bodyQuiet", settingsPage);
    endpoint->addWidget(targetHelp);
    auto *targetResult = FluentUI::title({}, "body", settingsPage);
    targetResult->hide();
    targetResult->setObjectName(QStringLiteral("maintenanceTargetMessage"));
    targetResult->setWordWrap(true);
    endpoint->addWidget(targetResult);
    auto *saveTarget = new QPushButton(tr("保存目标 IP"));
    saveTarget->setObjectName(QStringLiteral("saveMaintenanceTargetIp"));
    endpoint->addWidget(saveTarget, 0, Qt::AlignLeft);
    // A result belongs to the submitted text only. Editing never persists a target.
    const auto setInvalid = [targetIp](bool invalid) {
        if (targetIp->property("invalid").toBool() == invalid) return;
        targetIp->setProperty("invalid", invalid);
        targetIp->style()->unpolish(targetIp);
        targetIp->style()->polish(targetIp);
        targetIp->update();
    };
    connect(targetIp, &QLineEdit::textChanged, targetResult, [=] {
        targetResult->hide();
        targetResult->clear();
        targetResult->setProperty("tone", QVariant());
        targetIp->setAccessibleDescription({});
        setInvalid(false);
    });
    connect(saveTarget, &QPushButton::clicked, this, [=] {
        const auto error = WidetempMaintenance::saveAddress(targetIp->text());
        if (error.isEmpty()) {
            targetIp->setText(WidetempMaintenance::savedAddress().toString());
            modbus->refreshMaintenanceTarget();
        }
        const bool invalid = !error.isEmpty() && WidetempMaintenance::parseAddress(targetIp->text()).isNull();
        setInvalid(invalid);
        targetResult->setProperty("tone", error.isEmpty() ? "ok" : "danger");
        targetResult->style()->unpolish(targetResult);
        targetResult->style()->polish(targetResult);
        targetResult->setText(error.isEmpty()
            ? tr("已保存。重连 Modbus 后生效；配置前先读取新设备。进行中的操作仍用旧目标。")
            : tr("⚠ %1").arg(error));
        targetResult->show();
        targetIp->setAccessibleDescription(targetResult->text());
        if (invalid) targetIp->setFocus(Qt::OtherFocusReason);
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
    FluentUI::addFormRow(displayForm, countLabel, countBox);
    display->addLayout(displayForm);
    auto *countSummary = FluentUI::title(QString(), "bodyQuiet", settingsPage);
    countSummary->setObjectName(QStringLiteral("detectorDisplaySummary"));
    const auto describeCount = [this, countSummary](int value) {
        const int cards = qMin(value, DetectorTelemetry::MaxDetectors);
        countSummary->setText(tr("Modbus 显示 %1 个，上限 %2 个。")
                              .arg(cards).arg(DetectorTelemetry::MaxDetectors));
    };
    describeCount(count->value());
    display->addWidget(countSummary);
    settings->addWidget(display->parentWidget());

    namespace Readout = DetectorReadoutStyle;
    auto *unitCard = FluentUI::card(tr("探测器读数单位"), settingsPage);
    auto *hintUnit = FluentUI::title(
        tr("仅改标签，不换算数值；% 仅用于原值已是百分比的烟雾或 CO。"),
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
        controls->setMaximumWidth(260);
        auto *stack = new QVBoxLayout(controls);
        stack->setContentsMargins(0, 0, 0, 0);
        stack->setSpacing(4);
        auto *combo = new QComboBox(controls);
        combo->setMinimumWidth(120);
        combo->setMaximumWidth(260);
        choices[i] = combo;
        const auto presets = Readout::presets(static_cast<Readout::Metric>(i));
        combo->addItems(presets);
        combo->addItem(tr("自定义标签"));
        combo->setCurrentIndex(preferences[i].selection);
        combo->setObjectName(QStringLiteral("detectorUnitChoice") + ids[i]);
        combo->setAccessibleName(tr("%1单位标签").arg(names[i]));
        auto *input = new QLineEdit(preferences[i].custom, controls);
        input->setMaximumWidth(260);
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
        FluentUI::addFormRow(unitForm, caption, controls, combo);
    }
    unitCard->addLayout(unitForm);
    auto *unitResult = FluentUI::title(QString(), "bodyQuiet", settingsPage);
    unitResult->setObjectName(QStringLiteral("detectorUnitResult"));
    unitResult->setWordWrap(true);
    unitCard->addWidget(unitResult);
    auto *saveUnits = new QPushButton(tr("保存单位标签"));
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
        unitResult->setText(error.isEmpty() ? tr("已保存。仅标签更新，数值不变。") : error);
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
        FluentUI::addFormRow(networkForm, caption, box);
        return input;
    };
    const auto addText = [networkForm](const QString &label, const QString &value, const QString &name) {
        auto *input = new QLineEdit(value);
        input->setObjectName(name);
        input->setAccessibleName(label);
        input->setMaximumWidth(260);
        FluentUI::addFormRow(networkForm, label, input);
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
    FluentUI::addFormRow(networkForm, tr("CAN 发送本机网卡"), canTxInterface);
    auto *canTimeout = addNumber(tr("CAN 离线超时（秒）"), saved.canTimeoutSec,
                                 ConfigManager::maxTimeoutSec, QStringLiteral("localCanTimeout"));
    network->addLayout(networkForm);
    auto *networkMessage = FluentUI::title(tr("重启上位机后生效。"), "bodyQuiet", settingsPage);
    networkMessage->setWordWrap(true);
    network->addWidget(networkMessage);
    auto *saveNetwork = new QPushButton(tr("保存本机通信"));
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
        networkMessage->setText(error.isEmpty() ? tr("已保存。重启上位机后生效，控制器不受影响。") : error);
    });
    settings->addWidget(network->parentWidget());
    // Match the visual order: every port's edit precedes its two step buttons,
    // and the interface follows the target fields instead of leading the group.
    QWidget::setTabOrder(canRxIp, canRxPort->parentWidget()->focusProxy());
    QWidget::setTabOrder(canRxPort->parentWidget()->focusProxy(), canRxPort->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanRxPortDecrease")));
    QWidget::setTabOrder(canRxPort->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanRxPortDecrease")), canRxPort->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanRxPortIncrease")));
    QWidget::setTabOrder(canRxPort->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanRxPortIncrease")), canTxIp);
    QWidget::setTabOrder(canTxIp, canTxPort->parentWidget()->focusProxy());
    QWidget::setTabOrder(canTxPort->parentWidget()->focusProxy(), canTxPort->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanTxPortDecrease")));
    QWidget::setTabOrder(canTxPort->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanTxPortDecrease")), canTxPort->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanTxPortIncrease")));
    QWidget::setTabOrder(canTxPort->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanTxPortIncrease")), canTxInterface);
    QWidget::setTabOrder(canTxInterface, canTimeout->parentWidget()->focusProxy());
    QWidget::setTabOrder(canTimeout->parentWidget()->focusProxy(), canTimeout->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanTimeoutDecrease")));
    QWidget::setTabOrder(canTimeout->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanTimeoutDecrease")), canTimeout->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanTimeoutIncrease")));
    QWidget::setTabOrder(canTimeout->parentWidget()->findChild<QPushButton *>(QStringLiteral("localCanTimeoutIncrease")), saveNetwork);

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
    nav->setIconSize(QSize(18,18));
    nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    for (int i = 0; i < navPages.size(); ++i) {
        const int icon = navPages.at(i).iconId;
        auto *item = new QListWidgetItem(FluentUI::pageIcon(icon, qApp->palette().windowText().color()),
                                         ui->tabWidget->tabText(i), nav);
        item->setSizeHint(QSize(0, 40));
        item->setToolTip(item->text());
        item->setData(Qt::AccessibleTextRole, item->text());
        item->setData(Qt::UserRole, icon);
    }
    nav->setItemDelegate(new FluentUI::NavigationLabels(nav));
    railLayout->addWidget(nav, 1);
    auto *gear = new QPushButton(FluentUI::gear(qApp->palette().windowText().color()), tr("设置"), rail);
    gear->setObjectName(QStringLiteral("settingsNav"));
    gear->setAccessibleName(tr("上位机设置"));
    gear->setToolTip(gear->accessibleName());
    gear->setCheckable(true);
    gear->setMinimumHeight(36);
    railLayout->addWidget(gear);
    ui->gridLayout_5->setContentsMargins(0, 0, 0, 0);
    ui->gridLayout_5->setSpacing(0);
    ui->gridLayout_5->removeWidget(ui->tabWidget);
    // Keep the content column stable while the narrow rail floats over it.
    auto *shade = new QPushButton(ui->centralwidget);
    shade->setObjectName(QStringLiteral("navigationShade"));
    shade->setAccessibleName(tr("关闭导航"));
    shade->setFocusPolicy(Qt::NoFocus);
    shade->setStyleSheet(QStringLiteral("background:rgba(0,0,0,55);border:0;"));
    shade->hide();
    auto *dismiss = new QShortcut(QKeySequence(Qt::Key_Escape), rail);
    dismiss->setContext(Qt::WidgetWithChildrenShortcut);
    ui->gridLayout_5->addWidget(ui->tabWidget, 0, 1);
    ui->gridLayout_5->setColumnStretch(1, 1);
    // Moving keyboard focus through the rail must not discard the current page.
    // Only a click or an explicit keyboard activation selects a destination.
    const auto selectPage = [this, nav, gear, settingsIndex](int row) {
        if (row < 0 || row == settingsIndex) return;
        nav->setCurrentRow(row);
        ui->tabWidget->setCurrentIndex(row);
        gear->setChecked(false);
    };
    connect(nav, &QListWidget::clicked, this, [selectPage](const QModelIndex &index) { selectPage(index.row()); });
    connect(nav, &QListWidget::activated, this, [selectPage](const QModelIndex &index) { selectPage(index.row()); });
    connect(ui->tabWidget, &QTabWidget::currentChanged, this, [nav, gear, settingsIndex](int row) {
        gear->setChecked(row == settingsIndex);
        if (row == settingsIndex || nav->currentRow() != row)
            nav->setCurrentRow(row == settingsIndex ? -1 : row);
    });
    connect(gear, &QPushButton::clicked, this, [this, settingsIndex, gear, nav] {
        {
            const QSignalBlocker blocker(nav);
            nav->setCurrentRow(-1);
        }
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
    const auto applyRail = [this, rail, nav, gear, railTitle, toggle, shade, dismiss, railLayout](bool compact) {
        const bool overlay = width() <= 640 && !compact;
        dismiss->setEnabled(overlay);
        ui->gridLayout_5->setColumnMinimumWidth(0, compact || overlay ? 58 : 204);
        rail->setGeometry(0,0,compact ? 58 : 204,ui->centralwidget->height());
        shade->setGeometry(ui->centralwidget->rect());
        shade->setVisible(overlay);
        if (overlay) {
            shade->raise();
            if (!rail->isAncestorOf(QApplication::focusWidget())) toggle->setFocus(Qt::TabFocusReason);
        }
        rail->raise();
        toggle->setChecked(compact);
        const bool shortRail = ui->centralwidget->height() < 390;
        const int marginX = compact ? 8 : 12;
        const int marginY = shortRail ? 8 : 12;
        railLayout->setContentsMargins(marginX, marginY, marginX, marginY);
        railLayout->setSpacing(shortRail ? 6 : 12);
        gear->setMinimumHeight(shortRail ? 32 : 36);
        const int rowHeight = shortRail ? 32 : 40;
        for (int i = 0; i < nav->count(); ++i)
            nav->item(i)->setSizeHint(QSize(0, rowHeight));
        if (nav->property("compact").isValid() && nav->property("compact").toBool() == compact) return;
        rail->show();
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
    const auto closeOverlay = [=] {
        if (shade->isVisible()) {
            applyRail(true);
            toggle->setFocus(Qt::ShortcutFocusReason);
        }
    };
    connect(dismiss, &QShortcut::activated, this, closeOverlay);
    connect(shade, &QPushButton::clicked, this, closeOverlay);
    connect(nav, &QListWidget::clicked, this, closeOverlay);
    connect(nav, &QListWidget::activated, this, closeOverlay);
    connect(gear, &QPushButton::clicked, this, closeOverlay);
    connect(qApp, &QApplication::focusChanged, shade, [this, shade, toggle](QWidget *, QWidget *next) {
        if (shade->isVisible() && next && ui->tabWidget->isAncestorOf(next))
            toggle->setFocus(Qt::TabFocusReason);
    });
    new FluentUI::ResizeObserver(ui->centralwidget, [this, applyRail, toggle, previous=width()]() mutable {
        const bool crossed = (previous<1008)!=(width()<1008) || (previous<=640)!=(width()<=640);
        previous=width();
        applyRail(crossed ? width()<1008 : toggle->isChecked());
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
                label->setPixmap(FluentUI::pageIcon(icon.toInt(), accent).pixmap(24, 24));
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
#if defined(Q_OS_WIN)
    m_lastSystemContrast = FluentUI::highContrast();
    connect(this, &MainWindow::systemContrastChanged, this, [theme, updateTheme] {
        updateTheme(theme->currentIndex());
    });
#endif
    nav->setCurrentRow(0);
}

#if defined(Q_OS_WIN)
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
