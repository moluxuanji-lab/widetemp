#include "mainwindow.h"
#include <QRegularExpressionValidator>
#include <QLineEdit>
#include "dialoghelper.h"
#include "ui_mainwindow.h"
#include "maincontroller.h"
#include "configmanager.h"
#include "canreceiverwidget.h"
#include "cansenderwidget.h"
#include "tftpclientwidget.h"
#include "jlinkflasherwidget.h"
#include "terminalwidget.h"
#include "cangateway.h"
#include "modbusuptimewidget.h"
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
#include "fluentmotion.h"
#include "fluentui.h"
#include "workbenchui.h"
#include "localpreferences.h"
#include "maintenanceendpoint.h"
#include "detectorreadoutstyle.h"
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStatusBar>
#include <memory>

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

    auto *sending = new QLabel(tr("CAN 仿真发送中"), this);
    statusBar()->addPermanentWidget(sending);
    sending->hide();
    connect(canTxWidget, &cansenderwidget::sendingChanged, sending, &QWidget::setVisible);

    auto *maintenance = new QStackedWidget(this);
    maintenance->setObjectName(QStringLiteral("maintenanceStack"));
    maintenance->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

    auto *can = new QStackedWidget(this);
    can->setObjectName("canStack");
    can->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
    auto *modbus = new ModbusUptimeWidget(this);
    canRxWidget->setDetectorCount(modbus->cachedDetectorCount());
    connect(modbus, &ModbusUptimeWidget::detectorCountChanged,
            canRxWidget, &canreceiverwidget::setDetectorCount);
    connect(modbus, &ModbusUptimeWidget::alarmThresholdsChanged,
            canTxWidget, &cansenderwidget::setAlarmThresholds);
    const auto toolMenu = [this](QStackedWidget *stack, const QString &title, const QString &prefix) {
        auto *menu = new QWidget(stack);
        menu->setObjectName(prefix + QStringLiteral("Menu"));
        menu->setMaximumWidth(FluentUI::WidePageMaxWidth);
        auto *menuLayout = new QVBoxLayout(menu);
        menuLayout->setContentsMargins(24, 16, 24, 24);
        menuLayout->setSpacing(16);
        auto *identity = new QVBoxLayout;
        identity->setSpacing(6);
        identity->addWidget(FluentUI::title(title, "page", menu));
        auto *context = FluentUI::title({}, "bodyQuiet", menu);
        context->setTextFormat(Qt::PlainText);
        if (prefix == "maintenance") {
            context->setObjectName("maintenanceAddress");
            context->setText(tr("控制器维护口  %1").arg(WidetempMaintenance::savedAddress().toString()));
        } else {
            auto *bus = m_controller->bus;
            const auto refresh = [context, bus] {
                context->setText(bus->status().isEmpty() ? tr("USBCAN-2E-U") : bus->status());
            };
            connect(bus, &CanBus::changed, context, refresh);
            refresh();
        }
        identity->addWidget(context);
        menuLayout->addLayout(identity);
        auto *list = new WorkbenchUi::ToolGrid(menu);
        menuLayout->addWidget(list);
        menuLayout->addStretch(1);
        new FluentUI::ResizeObserver(menu, [menu, menuLayout] {
            const int margin = menu->width() < 600 ? 16 : 24;
            menuLayout->setContentsMargins(margin, 16, margin, margin);
        });
        auto *overview = new QScrollArea(stack);
        overview->setObjectName(prefix + "MenuScroll");
        overview->setFrameShape(QFrame::NoFrame);
        overview->setWidgetResizable(true);
        overview->setWidget(menu);
        stack->addWidget(overview);

        const auto addTool = [=](const QString &label, const QString &hint, const QString &id, int iconId, QWidget *tool) {
            auto *panel = new QWidget(stack);
            panel->setObjectName(id + QStringLiteral("Page"));
            auto *layout = new QVBoxLayout(panel);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(0);
            auto *back = new WorkbenchUi::BackButton(
                prefix == "can" ? tr("返回 CAN 通信") : tr("返回设备维护"), panel);
            back->setObjectName(id + QStringLiteral("Back"));
            back->setAccessibleName(prefix == "can" ? tr("返回 CAN 通信菜单") : tr("返回设备维护菜单"));

            if (auto *term = qobject_cast<TerminalWidget *>(tool)) {
                term->insertLeadingHeaderWidget(back);
            } else if (auto *scroll = qobject_cast<QScrollArea *>(tool);
                       scroll && qobject_cast<TerminalWidget *>(scroll->widget())) {
                qobject_cast<TerminalWidget *>(scroll->widget())->insertLeadingHeaderWidget(back);
            } else {
                auto *bar = new QWidget(panel);
                auto *barLayout = new QBoxLayout(QBoxLayout::LeftToRight, bar);
                barLayout->setContentsMargins(16, 10, 16, 4);
                barLayout->setSpacing(10);
                barLayout->addWidget(back, 0, Qt::AlignLeft | Qt::AlignVCenter);
                QLabel *innerTitle = nullptr;
                QWidget *searchRoot = tool;
                if (auto *scroll = qobject_cast<QScrollArea *>(tool); scroll && scroll->widget())
                    searchRoot = scroll->widget();
                for (auto *lbl : searchRoot->findChildren<QLabel *>()) {
                    if (lbl->property("typeRole").toString() == QLatin1String("page")) {
                        innerTitle = lbl;
                        break;
                    }
                }
                QFrame *sep = nullptr;
                if (innerTitle) {
                    const QString pageText = innerTitle->text();
                    innerTitle->hide();
                    sep = new QFrame(bar);
                    sep->setFrameShape(QFrame::VLine);
                    sep->setFrameShadow(QFrame::Plain);
                    sep->setFixedSize(1, 18);
                    sep->setStyleSheet(QStringLiteral("background:palette(mid);border:0;"));
                    auto *inlineTitle = FluentUI::title(pageText, "card", bar);
                    inlineTitle->setWordWrap(false);
                    barLayout->addWidget(sep, 0, Qt::AlignVCenter);
                    barLayout->addWidget(inlineTitle, 0, Qt::AlignVCenter);
                }
                barLayout->addStretch(1);
                new FluentUI::ResizeObserver(bar, [bar, barLayout, sep] {
                    const bool stacked = bar->width() < 460;
                    const int edge = bar->width() < 600 ? 12 : 20;
                    barLayout->setContentsMargins(edge, 10, edge, 4);
                    barLayout->setDirection(stacked ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
                    barLayout->setSpacing(stacked ? 4 : 10);
                    if (sep) sep->setVisible(!stacked);
                });
                layout->addWidget(bar);
            }
            layout->addWidget(tool, 1);
            stack->addWidget(panel);
            auto *button = new WorkbenchUi::ToolEntry(list);
            button->setObjectName(id + QStringLiteral("Entry"));
            button->setAccessibleName(label);
            button->setAccessibleDescription(hint);
            button->setToolTip(hint);
            auto *row = new QHBoxLayout(button);
            row->setContentsMargins(16, 8, 40, 8);
            row->setSpacing(12);
            auto *icon = new QLabel(button);
            icon->setObjectName(id + QStringLiteral("Icon"));
            icon->setProperty("maintenanceIcon", iconId);
            icon->setAttribute(Qt::WA_TransparentForMouseEvents);
            icon->setFixedSize(44, 44);
            icon->setAlignment(Qt::AlignCenter);
            button->setIconBadge(icon, iconId);
            row->addWidget(icon);
            auto *name = FluentUI::title(label, "card", button);
            name->setAttribute(Qt::WA_TransparentForMouseEvents);
            name->setWordWrap(false);
            auto *description = new QVBoxLayout;
            description->setSpacing(4);
            description->addStretch();
            description->addWidget(name);
            auto *detail = FluentUI::title(hint, "bodyQuiet", button);
            detail->setAttribute(Qt::WA_TransparentForMouseEvents);
            description->addWidget(detail);
            description->addStretch();
            row->addLayout(description, 1);
            list->append(button);
            connect(button, &QPushButton::clicked, panel, [=] {
                const bool fromKeyboard = button->keyboardActivation();
                FluentMotion::transitionStack(stack, panel, FluentMotion::TransitionKind::Enter, fromKeyboard);
                back->focusFromNavigation(fromKeyboard);
            });
            connect(back, &QPushButton::clicked, menu, [=] {
                const bool fromKeyboard = back->keyboardActivation();
                FluentMotion::transitionStack(stack, overview, FluentMotion::TransitionKind::Back, fromKeyboard);
                button->focusFromNavigation(fromKeyboard);
            });
        };
        return addTool;
    };
    const auto addTool = toolMenu(maintenance, tr("设备维护"), "maintenance");
    const auto addCan = toolMenu(can, tr("CAN 通信"), "can");
    const auto scrollTool = [](QWidget *widget) {
        auto *scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setWidget(widget);
        return scroll;
    };
    addCan(tr("CAN 网关"), tr("通道、波特率"), "canGateway", FluentUI::IconCanGateway,
           scrollTool(canGateway(m_controller->bus)));
    addCan(tr("CAN 接收"), tr("探测器、设备状态"), "canReceive", FluentUI::IconCanReceive,
           scrollTool(canRxWidget));
    addCan(tr("CAN 发送"), tr("温度、时间"), "canSend", FluentUI::IconCanSend,
           scrollTool(canTxWidget));

    auto *encoding = new QWidget;
    encoding->setMaximumWidth(FluentUI::NarrowPageMaxWidth);
    auto *layout = new QVBoxLayout(encoding);
    layout->setContentsMargins(24, 12, 24, 24);
    layout->setSpacing(12);
    layout->addWidget(FluentUI::title(tr("探测器编码"), "page", encoding));
    new FluentUI::ResizeObserver(encoding, [encoding, layout] {
        const int edge = encoding->width()<600 ? 16 : 24;
        layout->setContentsMargins(edge,12,edge,edge);
    });
    auto *address = FluentUI::card(tr("编号设置"), encoding);
    address->parentWidget()->setMaximumWidth(FluentUI::NarrowPageMaxWidth);
    layout->addWidget(address->parentWidget());
    auto *number = new QComboBox(encoding);
    number->setObjectName("detectorNumber");
    number->setEditable(true);
    number->setInsertPolicy(QComboBox::NoInsert);
    number->setValidator(new QRegularExpressionValidator(
        QRegularExpression("[1-9][0-9]?|1[0-9]{2}|2[0-4][0-9]|25[0-4]"), number));
    for (int i = 1; i <= 8; ++i) number->addItem(QString::number(i));
    number->setMaximumWidth(200);
    auto *form = new QFormLayout;
    number->setAccessibleName(tr("探测器编号"));
    FluentUI::addFormRow(form, tr("探测器编号"), number)->setBuddy(number);
    address->addLayout(form);
    address->addWidget(FluentUI::title(tr("选择或输入 1–254 的编号，在 CAN 网关开启可发送的通道后编码。"), "bodyQuiet", encoding));
    auto *encode = new QPushButton(tr("编码"), encoding);
    encode->setObjectName("encodeDetector");
    encode->setProperty("primary", true);
    auto *encodeBusState = FluentUI::title({}, "bodyQuiet", encoding);
    encodeBusState->setObjectName(QStringLiteral("encodeBusState"));
    encodeBusState->setProperty("emptyHint", true);
    address->addWidget(encodeBusState);
    address->addWidget(encode, 0, Qt::AlignLeft);
    layout->addStretch();
    auto *bus = m_controller->bus;
    const auto refreshEncoding = [=] {
        const bool writable = bus->writable();
        // Name the actual reason: a "listen-only" route or a mid-flight
        // encode is not the same as "no channel open".
        encodeBusState->setText(!writable ? tr("需先在「CAN 网关」打开可发送的通道后再执行编码。")
                                 : bus->busy() ? tr("CAN 通道正在切换，请稍候。")
                                 : bus->encodeActive() ? tr("正在执行探测器编码…")
                                 : tr("CAN 通道已就绪，可执行探测器编码。"));
        encode->setEnabled(number->lineEdit()->hasAcceptableInput() && writable
                           && !bus->busy() && !bus->pending());
    };
    connect(number, &QComboBox::editTextChanged, encoding, refreshEncoding);
    connect(bus, &CanBus::changed, encoding, refreshEncoding);
    connect(encode, &QPushButton::clicked, encoding, [=] {
        if (bus->encodeDetector(number->currentText().toInt())) {
            encode->setProperty("pending", true);
            number->setEnabled(false);
            refreshEncoding();
        }
    });
    const auto finishEncoding = [=](bool ok) {
        const bool pending = encode->property("pending").toBool();
        encode->setProperty("pending", false);
        number->setEnabled(true);
        refreshEncoding();
        if (pending && !ok)
            UiDialogs::warning(encoding, tr("探测器编码"), tr("发送中断，请检查 CAN 网关。"));
    };
    connect(bus, &CanBus::transmitted, encoding, [=](CanBus::TxKind kind, bool ok) {
        if (kind == CanBus::TxKind::Encode) finishEncoding(ok);
    });
    connect(bus, &CanBus::changed, encoding, [=] {
        if (!bus->pending() && !number->isEnabled()) finishEncoding(false);
    });
    refreshEncoding();
    addCan(tr("探测器编码"), tr("设置探测器编号"), "canEncode", FluentUI::IconDetectorEncoding,
           scrollTool(encoding));
    addTool(tr("设备连接"), tr("运行状态、版本信息、设备配置"), QStringLiteral("maintenanceModbus"),
            FluentUI::IconDeviceConnection, modbus);
    auto *files = scrollTool(new TftpClientWidget);
    addTool(tr("文件传输"), tr("固件上传、日志下载"), QStringLiteral("maintenanceFiles"),
            FluentUI::IconFileTransfer, files);
    auto *flasher = scrollTool(new JLinkFlasherWidget);
    addTool(tr("程序烧录"), tr("烧录 Bootloader、应用固件"),
            QStringLiteral("maintenanceFlasher"), FluentUI::IconFlasher, flasher);
    auto *terminal = new TerminalWidget;
    addTool(tr("终端调试"), tr("串口终端、Telnet 终端"),
            QStringLiteral("maintenanceTerminal"), FluentUI::IconTerminal, scrollTool(terminal));
    auto *terminalState = new QLabel(this);
    terminalState->setTextFormat(Qt::PlainText);
    statusBar()->addPermanentWidget(terminalState);
    terminalState->hide();
    connect(terminal, &TerminalWidget::sessionChanged, terminalState, [terminalState](const QString &endpoint) {
        terminalState->setText(tr("终端已连接  %1").arg(endpoint));
        terminalState->setVisible(!endpoint.isEmpty());
    });

    struct NavPage {
        QWidget *widget;
        QString title;
        int iconId;
    };
    const QVector<NavPage> navPages = {
        {maintenance, tr("设备维护"), FluentUI::IconMaintenance},
        {can, tr("CAN 通信"), FluentUI::IconCanCommunication},
    };
    for (const auto &entry : navPages)
        ui->tabWidget->addTab(entry.widget, entry.title);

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
    settingsPage->setMaximumWidth(FluentUI::WidePageMaxWidth);
    auto *settings = new QVBoxLayout(settingsPage);
    settings->setContentsMargins(24, 20, 24, 24);
    settings->setSpacing(12);
    settings->addWidget(FluentUI::title(tr("设置"), "page", settingsPage));

    // Card 1: 常规与通信 (Theme, Controller Maintenance IP, CAN Offline Timeout)
    auto *generalCard = FluentUI::card(tr("常规与通信"), settingsPage);
    auto *generalForm = new QFormLayout;
    generalForm->setRowWrapPolicy(QFormLayout::WrapLongRows);

    auto *theme = new QComboBox;
    theme->setObjectName(QStringLiteral("workbenchTheme"));
    theme->addItems({tr("浅色"), tr("深色"), tr("跟随系统")});
    theme->setMinimumWidth(120);
    theme->setMaximumWidth(260);
    theme->setCurrentIndex(FluentUI::choice());
    auto *themeLabel = new QLabel(tr("主题"), settingsPage);
    themeLabel->setBuddy(theme);
    FluentUI::addFormRow(generalForm, themeLabel, theme);

    auto *targetIp = new QLineEdit(WidetempMaintenance::savedAddress().toString());
    targetIp->setObjectName(QStringLiteral("maintenanceTargetIp"));
    targetIp->setMaximumWidth(260);
    auto *targetLabel = new QLabel(tr("控制器维护口 IP"), settingsPage);
    targetLabel->setBuddy(targetIp);
    targetIp->setAccessibleName(targetLabel->text());
    FluentUI::addFormRow(generalForm, targetLabel, targetIp);

    const auto savedNet = ConfigManager::savedNetworkSettings();
    auto *canTimeout = new QSpinBox;
    canTimeout->setRange(1, ConfigManager::maxTimeoutSec);
    canTimeout->setValue(savedNet.canTimeoutSec);
    const QString timeoutLabelText = tr("CAN 离线超时（秒）");
    auto *canTimeoutBox = FluentUI::numberBox(canTimeout, tr("减小%1").arg(timeoutLabelText),
                                              tr("增大%1").arg(timeoutLabelText),
                                              QStringLiteral("localCanTimeout"));
    canTimeoutBox->setMaximumWidth(160);
    auto *canTimeoutLabel = new QLabel(timeoutLabelText, settingsPage);
    canTimeoutLabel->setBuddy(canTimeoutBox->focusProxy());
    canTimeoutBox->focusProxy()->setAccessibleName(timeoutLabelText);
    FluentUI::addFormRow(generalForm, canTimeoutLabel, canTimeoutBox);

    generalCard->addLayout(generalForm);
    auto *settingsColumns = new QBoxLayout(QBoxLayout::TopToBottom);
    settingsColumns->setSpacing(12);
    settingsColumns->addWidget(generalCard->parentWidget(), 1);

    // Card 2: 探测器显示 (Unit Labels)
    namespace Readout = DetectorReadoutStyle;
    auto *detectorCard = FluentUI::card(tr("探测器显示"), settingsPage);
    auto *detectorForm = new QFormLayout;
    detectorForm->setRowWrapPolicy(QFormLayout::WrapLongRows);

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
        auto *caption = new QLabel(tr("%1单位").arg(names[i]), settingsPage);
        caption->setBuddy(combo);
        FluentUI::addFormRow(detectorForm, caption, controls, combo);
    }
    detectorCard->addLayout(detectorForm);
    settingsColumns->addWidget(detectorCard->parentWidget(), 1);
    settings->addLayout(settingsColumns);
    for (auto *form : {generalForm,detectorForm}) {
        form->setVerticalSpacing(12);
        form->setHorizontalSpacing(16);
        form->setFormAlignment(Qt::AlignTop);
        for (int i=0; i<form->rowCount(); ++i)
            form->itemAt(i, QFormLayout::LabelRole)->widget()->setMinimumWidth(canTimeoutLabel->sizeHint().width());
    }
    // Unified feedback + Save / Restore Defaults row
    auto *settingsMessage = FluentUI::title(QString(), "body", settingsPage);
    settingsMessage->setObjectName(QStringLiteral("settingsSaveMessage"));
    settingsMessage->setProperty("infoBar", true);
    settingsMessage->setMaximumWidth(560);
    settingsMessage->setWordWrap(true);
    settingsMessage->hide();

    auto *settingsActions = new QBoxLayout(QBoxLayout::LeftToRight);
    settingsActions->setSpacing(10);
    auto *actionButtons = new QHBoxLayout;
    actionButtons->setSpacing(10);
    auto *saveSettings = new QPushButton(tr("保存设置"), settingsPage);
    saveSettings->setObjectName(QStringLiteral("saveSettings"));
    saveSettings->setProperty("primary", true);
    auto *resetDefaults = new QPushButton(tr("恢复默认"), settingsPage);
    resetDefaults->setObjectName(QStringLiteral("resetSettingsDefaults"));
    actionButtons->addWidget(saveSettings);
    actionButtons->addWidget(resetDefaults);
    actionButtons->addStretch();
    settingsActions->addLayout(actionButtons);
    settingsActions->addWidget(settingsMessage, 1, Qt::AlignLeft | Qt::AlignVCenter);
    settings->addLayout(settingsActions);

    new FluentUI::ResizeObserver(settingsPage, [=] {
        const int edge = settingsPage->width() < 600 ? 16 : 24;
        settings->setContentsMargins(edge, 20, edge, edge);
        const int labelWidth = canTimeoutLabel->sizeHint().width();
        const int ipWidth = targetIp->fontMetrics().horizontalAdvance(QStringLiteral("255.255.255.255")) + 28;
        const bool compact = settingsPage->width() < labelWidth + ipWidth + edge*2 + 50;
        for (auto *form : {generalForm, detectorForm}) {
            form->setRowWrapPolicy(compact ? QFormLayout::WrapAllRows : QFormLayout::WrapLongRows);
            form->setVerticalSpacing(compact ? 4 : 12);
        }
        const int cardWidth = labelWidth + 50 + qMax(ipWidth,216);
        const bool twoCols = settingsPage->width() >= cardWidth*2+2*edge+12;
        settingsColumns->setDirection(twoCols ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        const Qt::Alignment cardAlign = twoCols ? Qt::AlignTop : Qt::Alignment();
        settingsColumns->setAlignment(generalCard->parentWidget(), cardAlign);
        settingsColumns->setAlignment(detectorCard->parentWidget(), cardAlign);
        settingsActions->setDirection(settingsPage->width() >= 680 ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    });

    auto *about = FluentUI::card(tr("关于"), settingsPage);
    about->addWidget(new QLabel(tr("宽温灭火上位机 · 版本 %1").arg(QCoreApplication::applicationVersion()), settingsPage));
    settings->addWidget(about->parentWidget());
    settings->addStretch(1);

    QWidget::setTabOrder(canTimeoutBox->findChild<QPushButton *>(QStringLiteral("localCanTimeoutDecrease")), canTimeoutBox->focusProxy());
    QWidget::setTabOrder(canTimeoutBox->focusProxy(), canTimeoutBox->findChild<QPushButton *>(QStringLiteral("localCanTimeoutIncrease")));
    QWidget::setTabOrder(saveSettings, resetDefaults);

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
    toggle->setIcon(FluentUI::pageIcon(FluentUI::IconMenu, qApp->palette().windowText().color()));
    toggle->setIconSize(QSize(18,18));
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
    gear->setAccessibleName(tr("设置"));
    gear->setToolTip(gear->accessibleName());
    gear->setCheckable(true);
    gear->setIconSize(QSize(18,18));
    gear->setMinimumHeight(36);
    railLayout->addWidget(gear);
    ui->gridLayout_5->setContentsMargins(0, 0, 0, 0);
    ui->gridLayout_5->setSpacing(0);
    ui->gridLayout_5->removeWidget(ui->tabWidget);
    // Keep the content column stable while the narrow rail floats over it.
    auto *shade = new FluentMotion::BackdropShade(ui->centralwidget);
    shade->setObjectName(QStringLiteral("navigationShade"));
    shade->setAccessibleName(tr("关闭导航"));
    shade->hide();
    auto *dismiss = new QShortcut(QKeySequence(Qt::Key_Escape), rail);
    dismiss->setContext(Qt::WidgetWithChildrenShortcut);
    ui->gridLayout_5->addWidget(ui->tabWidget, 0, 1);
    ui->gridLayout_5->setColumnStretch(1, 1);
    // Moving keyboard focus through the rail must not discard the current page.
    // Only a click or an explicit keyboard activation selects a destination.
    const auto switchTopTab = [this](int index) {
        if (ui->tabWidget->currentIndex() == index) return;
        const QPixmap before = FluentMotion::captureBeforeFade(ui->tabWidget);
        ui->tabWidget->setCurrentIndex(index);
        FluentMotion::crossfadeWidget(ui->tabWidget, before, 160);
    };
    const auto selectPage = [nav, gear, settingsIndex, switchTopTab](int row) {
        if (row < 0 || row == settingsIndex) return;
        nav->setCurrentRow(row);
        switchTopTab(row);
        gear->setChecked(false);
    };
    connect(nav, &QListWidget::clicked, this, [selectPage](const QModelIndex &index) { selectPage(index.row()); });
    connect(nav, &QListWidget::activated, this, [selectPage](const QModelIndex &index) { selectPage(index.row()); });
    connect(ui->tabWidget, &QTabWidget::currentChanged, this, [nav, gear, settingsIndex](int row) {
        gear->setChecked(row == settingsIndex);
        if (row == settingsIndex || nav->currentRow() != row)
            nav->setCurrentRow(row == settingsIndex ? -1 : row);
    });
    connect(gear, &QPushButton::clicked, this, [settingsIndex, gear, nav, switchTopTab] {
        {
            const QSignalBlocker blocker(nav);
            nav->setCurrentRow(-1);
        }
        switchTopTab(settingsIndex);
        gear->setChecked(true);
    });
    const auto applyRail = [this, rail, nav, gear, railTitle, toggle, shade, dismiss, railLayout](bool compact) {
        const bool overlay = width() <= 640 && !compact;
        const bool wasOverlay = shade->isVisible();
        const bool hadCompact = nav->property("compact").isValid();
        const bool wasCompact = nav->property("compact").toBool();
        const bool wideToggle = !overlay && !wasOverlay && hadCompact && wasCompact != compact;
        const QPixmap beforeWide = wideToggle ? FluentMotion::captureBeforeFade(ui->centralwidget) : QPixmap();
        const int startX = rail->x();
        if (!overlay && wasOverlay)
            FluentMotion::stopDrawerOpen(rail);
        const QPixmap railSnap = (!overlay && wasOverlay && !FluentMotion::reducedMotion(ui->centralwidget))
            ? rail->grab() : QPixmap();
        const int startAlpha = shade->alpha();

        dismiss->setEnabled(overlay);
        ui->gridLayout_5->setColumnMinimumWidth(0, compact || overlay ? 58 : 204);
        rail->setGeometry(overlay && wasOverlay ? startX : 0, 0, compact ? 58 : 204, ui->centralwidget->height());
        shade->setGeometry(ui->centralwidget->rect());
        shade->setVisible(overlay);
        if (overlay) {
            shade->raise();
            if (!wasOverlay)
                shade->fadeIn(55);
            if (!rail->isAncestorOf(QApplication::focusWidget())) toggle->setFocus(Qt::TabFocusReason);
        } else {
            shade->setAlphaImmediate(0);
        }
        rail->raise();
        if (overlay && !wasOverlay)
            FluentMotion::animateDrawerOpen(rail);
        else if (!overlay && wasOverlay)
            FluentMotion::animateDrawerClose(ui->centralwidget, railSnap, startX, startAlpha);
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
        if (hadCompact && wasCompact == compact) return;
        rail->show();
        railTitle->setVisible(!compact);
        nav->setProperty("compact", compact);
        nav->viewport()->update();
        gear->setProperty("compact", compact);
        gear->setText(compact ? QString() : tr("设置"));
        gear->style()->unpolish(gear);
        gear->style()->polish(gear);
        if (wideToggle && !beforeWide.isNull())
            FluentMotion::animateRailToggle(ui->centralwidget, beforeWide, QRect(0, 0, 224, ui->centralwidget->height()));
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

    const auto updateTheme = [this, gear, nav, toggle](int index) {
        FluentUI::requestNativeScheme(index);
        const bool dark = FluentUI::useDark(index);
        const bool prevDark = qGray(qApp->palette().color(QPalette::Base).rgb()) < 128;
        const bool canFade = prevDark != dark;
        const QPixmap beforeTheme = canFade ? FluentMotion::captureBeforeFade(ui->centralwidget) : QPixmap();
        FluentUI::applyTheme(dark);
        FluentUI::applyNativeTitleBar(*this, dark);
        const auto color = qApp->palette().windowText().color();
        gear->setIcon(FluentUI::gear(color));
        toggle->setIcon(FluentUI::pageIcon(FluentUI::IconMenu, color));
        for (auto *btn : ui->tabWidget->findChildren<QPushButton *>()) {
            if (auto *back = dynamic_cast<WorkbenchUi::BackButton *>(btn))
                back->syncIcon();
            else if (auto *entry = dynamic_cast<WorkbenchUi::ToolEntry *>(btn))
                entry->refreshIconPixmap();
        }
        for (int i = 0; i < nav->count(); ++i) {
            auto *item = nav->item(i);
            item->setIcon(FluentUI::pageIcon(item->data(Qt::UserRole).toInt(), color));
        }
        if (canFade)
            FluentMotion::crossfadeWidget(ui->centralwidget, beforeTheme, FluentMotion::BaseMs);
    };

    const auto setFieldInvalid = [](QLineEdit *edit, bool invalid) {
        if (!edit || edit->property("invalid").toBool() == invalid) return;
        edit->setProperty("invalid", invalid);
        edit->style()->unpolish(edit);
        edit->style()->polish(edit);
        edit->update();
    };
    const auto clearAllInvalid = [=] {
        setFieldInvalid(targetIp, false);
        targetIp->setAccessibleDescription({});
        for (int i = 0; i < Readout::Count; ++i) {
            setFieldInvalid(custom[i], false);
            custom[i]->setAccessibleDescription({});
        }
    };
    // Keep validation errors directly inside their owning form card, and keep
    // save results / dirty notices compactly beside the action buttons.
    const auto showSettingsMessage = [=](const QString &text, const char *tone = nullptr,
                                         QVBoxLayout *form = nullptr) {
        if (form) {
            if (form->indexOf(settingsMessage) < 0) {
                if (settingsMessage->parentWidget() && settingsMessage->parentWidget()->layout())
                    settingsMessage->parentWidget()->layout()->removeWidget(settingsMessage);
                settingsActions->removeWidget(settingsMessage);
                form->addWidget(settingsMessage);
            }
        } else {
            if (settingsActions->indexOf(settingsMessage) < 0) {
                if (settingsMessage->parentWidget() && settingsMessage->parentWidget()->layout())
                    settingsMessage->parentWidget()->layout()->removeWidget(settingsMessage);
                settingsActions->addWidget(settingsMessage, 1, Qt::AlignLeft | Qt::AlignVCenter);
            }
        }
        if (text.isEmpty()) {
            settingsMessage->hide();
            settingsMessage->clear();
            settingsMessage->setProperty("tone", QVariant());
        } else {
            settingsMessage->setProperty("tone", tone ? QVariant(QLatin1String(tone)) : QVariant());
            settingsMessage->setText(text);
            settingsMessage->show();
        }
        settingsMessage->style()->unpolish(settingsMessage);
        settingsMessage->style()->polish(settingsMessage);
        if (tone) {
            QTimer::singleShot(0, settingsMessage, [settingsScroll, settingsMessage, form] {
                if (!settingsMessage->isVisible() || !settingsMessage->property("tone").isValid())
                    return;
                if (form)
                    settingsScroll->ensureWidgetVisible(form->parentWidget(), 0, 8);
                settingsScroll->ensureWidgetVisible(settingsMessage, 0, 8);
            });
        }
    };

    struct SavedSettingsState {
        int theme = 2;
        QString ip;
        int timeoutSec = 3;
        Readout::Units units{};
    };
    auto savedState = std::make_shared<SavedSettingsState>(SavedSettingsState{
        theme->currentIndex(),
        WidetempMaintenance::savedAddress().toString(),
        savedNet.canTimeoutSec,
        preferences
    });

    const auto isDefaultSettings = [=] {
        if (theme->currentIndex() != 2) return false;
        if (targetIp->text().trimmed() != QLatin1String(WidetempMaintenance::Address)) return false;
        if (canTimeout->value() != 3) return false;
        for (int i = 0; i < Readout::Count; ++i) {
            if (choices[i]->currentIndex() != 0)
                return false;
        }
        return true;
    };
    const auto isDirtySettings = [=] {
        if (theme->currentIndex() != savedState->theme) return true;
        if (targetIp->text().trimmed() != savedState->ip) return true;
        if (canTimeout->value() != savedState->timeoutSec) return true;
        for (int i = 0; i < Readout::Count; ++i) {
            if (choices[i]->currentIndex() != savedState->units[i].selection) return true;
            if (choices[i]->currentIndex() == choices[i]->count() - 1
                && custom[i]->text() != savedState->units[i].custom) return true;
        }
        return false;
    };
    const auto refreshResetButton = [=] {
        resetDefaults->setEnabled(!isDefaultSettings());
    };
    const auto onDraftChanged = [=] {
        if (theme->currentIndex() != savedState->theme)
            showSettingsMessage(tr("有未保存的更改。当前主题仅供预览，点击「保存设置」后保留。"));
        else
            showSettingsMessage(isDirtySettings() ? tr("有未保存的更改。点击「保存设置」后生效。") : QString{});
        clearAllInvalid();
        refreshResetButton();
    };

    connect(theme, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [=](int index) {
        updateTheme(index);
        onDraftChanged();
    });
    connect(targetIp, &QLineEdit::textChanged, this, onDraftChanged);
    connect(canTimeout, QOverload<int>::of(&QSpinBox::valueChanged), this, onDraftChanged);
    for (int i = 0; i < Readout::Count; ++i) {
        connect(choices[i], QOverload<int>::of(&QComboBox::currentIndexChanged), this, onDraftChanged);
        connect(custom[i], &QLineEdit::textChanged, this, onDraftChanged);
    }

    connect(resetDefaults, &QPushButton::clicked, this, [=] {
        {
            const QSignalBlocker bt(theme), bi(targetIp), bn(canTimeout);
            theme->setCurrentIndex(2);
            targetIp->setText(QLatin1String(WidetempMaintenance::Address));
            canTimeout->setValue(3);
            FluentUI::syncNumberBox(canTimeout);
            for (int i = 0; i < Readout::Count; ++i) {
                const QSignalBlocker bChoice(choices[i]), bCustom(custom[i]);
                choices[i]->setCurrentIndex(0);
                custom[i]->clear();
                custom[i]->setVisible(false);
            }
        }
        updateTheme(2);
        clearAllInvalid();
        if (resetDefaults->hasFocus())
            saveSettings->setFocus(Qt::TabFocusReason);
        refreshResetButton();
        if (isDirtySettings())
            showSettingsMessage(tr("已恢复为默认设置，点击「保存设置」即可保存生效。"));
        else
            showSettingsMessage({});
    });

    connect(saveSettings, &QPushButton::clicked, this, [=] {
        clearAllInvalid();
        // Validate ALL fields before persisting any setting so a failed check never partially writes.
        const auto parsedIp = WidetempMaintenance::parseAddress(targetIp->text());
        if (parsedIp.isNull()) {
            const QString msg = tr("⚠ 请输入有效的 IPv4 单播地址。");
            setFieldInvalid(targetIp, true);
            showSettingsMessage(msg, "danger", generalCard);
            targetIp->setAccessibleDescription(msg);
            targetIp->setFocus(Qt::OtherFocusReason);
            return;
        }
        Readout::Units units{};
        for (int i = 0; i < Readout::Count; ++i) {
            units[i] = {choices[i]->currentIndex(), custom[i]->text()};
            const auto metric = static_cast<Readout::Metric>(i);
            if (units[i].selection == int(Readout::presets(metric).size())) {
                const auto error = Readout::validateCustom(metric, units[i].custom);
                if (!error.isEmpty()) {
                    const QString msg = tr("⚠ %1：%2").arg(names[i], error);
                    setFieldInvalid(custom[i], true);
                    custom[i]->setAccessibleDescription(msg);
                    showSettingsMessage(msg, "danger", detectorCard);
                    custom[i]->setFocus(Qt::OtherFocusReason);
                    return;
                }
            }
        }

        const QString prevIp = WidetempMaintenance::savedAddress().toString();
        const int nextTheme = theme->currentIndex();
        const int nextTimeout = canTimeout->value();

        // Commit the whole draft before publishing the new maintenance target.
        auto values = ConfigManager::networkPreferences({nextTimeout});
        values.insert(QString::fromLatin1(WidetempMaintenance::AddressKey), parsedIp.toString());
        values.insert(QStringLiteral("appearance/theme"), nextTheme);
        const auto unitErr = Readout::appendPreferences(units, values);
        if (!unitErr.isEmpty()) {
            showSettingsMessage(tr("⚠ %1").arg(unitErr), "danger");
            return;
        }
        if (!LocalPreferences::saveValues(values)) {
            showSettingsMessage(nextTheme != savedState->theme
                ? tr("⚠ 无法保存设置。当前主题仅供预览，更改尚未保存。请检查配置文件写入权限后重试。")
                : tr("⚠ 无法保存设置，原设置未更改。请检查配置文件写入权限后重试。"), "danger");
            return;
        }

        {
            const QSignalBlocker bi(targetIp);
            targetIp->setText(WidetempMaintenance::savedAddress().toString());
        }
        clearAllInvalid();
        modbus->refreshMaintenanceTarget();
        terminal->refreshMaintenanceTarget();
        findChild<QLabel *>("maintenanceAddress")->setText(
            tr("控制器维护口  %1").arg(WidetempMaintenance::savedAddress().toString()));
        ConfigManager::instance()->loadSettings();
        m_controller->m_canReceiver->setCanTimeoutSec(nextTimeout);
        applyUnits(units);
        updateTheme(nextTheme);

        *savedState = SavedSettingsState{
            nextTheme,
            WidetempMaintenance::savedAddress().toString(),
            nextTimeout,
            units
        };
        refreshResetButton();

        const bool ipChanged = savedState->ip != prevIp;
        showSettingsMessage(
            ipChanged
                ? tr("已保存，所有设置已生效。重连 Modbus 后将使用新目标 IP，配置前请先读取新设备；进行中的操作仍用旧目标。")
                : tr("已保存，所有设置已生效。"),
            "ok");
    });

    refreshResetButton();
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
