// SPDX-License-Identifier: GPL-3.0-or-later
#include "terminalwidget.h"
#include "terminalconsole.h"
#include "terminalstyle.h"
#include "dialoghelper.h"
#include "fluentmotion.h"
#include "fluentui.h"
#include "maintenanceendpoint.h"

#include <QCheckBox>
#include <QFileDialog>
#include <QSaveFile>
#include <QSerialPort>
#include <QSerialPortInfo>
#include <QStackedWidget>
#include <QStyleOptionComboBox>
#include <QTabBar>
#include <QTcpSocket>
#include <QTimer>

namespace {
// A wrapped serial form should not reserve an empty row in Telnet mode.
class ConnectionPages final : public QStackedWidget
{
public:
    using QStackedWidget::QStackedWidget;
    QSize sizeHint() const override
    {
        return currentWidget() ? currentWidget()->sizeHint() : QSize();
    }
    QSize minimumSizeHint() const override
    {
        return currentWidget() ? currentWidget()->minimumSizeHint() : QSize();
    }
};

// Keep the port number visible when the device description cannot fit.
class PortComboBox final : public QComboBox
{
public:
    using QComboBox::QComboBox;

protected:
    void initStyleOption(QStyleOptionComboBox *option) const override
    {
        QComboBox::initStyleOption(option);
        if (currentIndex() < 0) return;
        const auto field = style()->subControlRect(QStyle::CC_ComboBox, option, QStyle::SC_ComboBoxEditField, this);
        if (option->fontMetrics.horizontalAdvance(option->currentText) > field.width() - 4)
            option->currentText = currentData().toString();
    }
};

int controlHeight(const QWidget *widget)
{
    return qMax(FluentUI::ControlHeight, widget->fontMetrics().height() + 12);
}

void addField(QHBoxLayout *row, const QString &label, QWidget *control, int stretch = 0)
{
    auto *field = new QVBoxLayout;
    field->setSpacing(6);
    auto *name = FluentUI::title(label, "bodyQuiet", nullptr);
    name->setWordWrap(false);
    name->setBuddy(control);
    control->setFixedHeight(controlHeight(control));
    control->setAccessibleName(label);
    field->addWidget(name);
    field->addWidget(control);
    row->addLayout(field, stretch);
}
}

TerminalWidget::TerminalWidget(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 10, 24, 20);
    layout->setSpacing(14);
    auto *heading = new QHBoxLayout;
    auto *titleRow = new QHBoxLayout;
    m_titleRow = titleRow;
    heading->setSpacing(12);
    auto *title = FluentUI::title(tr("终端调试"), "page", this);
    title->setWordWrap(false);
    titleRow->addWidget(title);
    m_status = new QLabel(this);
    m_status->setObjectName("terminalStatus");
    titleRow->addWidget(m_status, 0, Qt::AlignVCenter);
    titleRow->addStretch();
    heading->addLayout(titleRow, 1);
    auto *selector = new QFrame(this);
    selector->setObjectName("terminalSwitch");
    auto *switchLayout = new QHBoxLayout(selector);
    switchLayout->setContentsMargins(3, 3, 3, 3);
    m_modes = new QTabBar(selector);
    m_modes->setObjectName("terminalMode");
    m_modes->setAccessibleName(tr("终端类型"));
    m_modes->addTab(tr("串口终端"));
    m_modes->addTab(tr("Telnet 终端"));
    m_modes->setIconSize(QSize(17, 17));
    m_modes->setDrawBase(false);
    m_modes->setUsesScrollButtons(false);
    m_modes->setExpanding(false);
    switchLayout->addWidget(m_modes);
    heading->addWidget(selector);
    layout->addLayout(heading);

    auto *card = new QFrame(this);
    card->setObjectName("terminalSettings");
    card->setProperty("card", true);
    auto *settings = new QVBoxLayout(card);
    settings->setContentsMargins(16, 12, 16, 16);
    settings->setSpacing(12);
    auto *connection = new QBoxLayout(QBoxLayout::LeftToRight);
    connection->setSpacing(12);
    auto *pages = new ConnectionPages(card);
    connect(pages, &QStackedWidget::currentChanged, pages, [pages] { pages->updateGeometry(); });
    m_settings = pages;
    m_extra = new QWidget(card);
    pages->addWidget(serialSettings());
    pages->addWidget(telnetSettings());
    connection->addWidget(pages, 1);
    m_connect = new QPushButton(card);
    m_connect->setObjectName("terminalConnect");
    m_connect->setProperty("primary", true);
    m_connect->setFixedHeight(controlHeight(m_connect));
    m_connect->setMinimumWidth(112);
    connection->addWidget(m_connect, 0, Qt::AlignBottom);
    settings->addLayout(connection);
    settings->addWidget(m_extra);
    layout->addWidget(card);
    m_error = FluentUI::title({}, "bodyQuiet", this);
    m_error->setObjectName("terminalError");
    m_error->setTextFormat(Qt::PlainText);
    m_error->setMargin(5);
    m_error->setProperty("tone", "danger");
    m_error->hide();
    layout->addWidget(m_error);

    auto *panel = new QFrame(this);
    panel->setObjectName("terminalPanel");
    auto *screen = new QVBoxLayout(panel);
    screen->setContentsMargins(0, 0, 0, 0);
    screen->setSpacing(0);
    auto *bar = new QFrame(panel);
    bar->setObjectName("terminalTools");
    auto *toolbar = new QBoxLayout(QBoxLayout::LeftToRight, bar);
    toolbar->setContentsMargins(16, 7, 10, 7);
    m_counters = new QLabel(bar);
    m_counters->setObjectName("terminalCounters");
    m_counters->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    toolbar->addWidget(m_counters, 1);
    auto *tools = new QHBoxLayout;
    tools->setSpacing(10);
    m_echo = new QCheckBox(tr("本地回显"), bar);
    m_echo->setToolTip(tr("设备不回显时可开启。输入密码时请关闭。"));
    tools->addWidget(m_echo);
    auto *follow = new QCheckBox(tr("自动滚动"), bar);
    follow->setChecked(true);
    tools->addWidget(follow);
    auto *divider = new QFrame(bar);
    divider->setObjectName("terminalDivider");
    divider->setFixedSize(1, 17);
    tools->addWidget(divider, 0, Qt::AlignVCenter);
    const auto tool = [=](const QString &text, TerminalStyle::Symbol symbol) {
        auto *button = new QPushButton(TerminalStyle::icon(symbol, QColor("#c2d3e7")), text, bar);
        button->setAccessibleName(text);
        button->setToolTip(text);
        tools->addWidget(button);
        return button;
    };
    auto *save = tool(tr("保存输出"), TerminalStyle::Save);
    auto *clear = tool(tr("清屏"), TerminalStyle::Clear);
    toolbar->addLayout(tools);
    screen->addWidget(bar);
    m_console = new TerminalConsole(panel);
    screen->addWidget(m_console, 1);

    auto *line = new QFrame(panel);
    line->setObjectName("terminalInput");
    auto *input = new QHBoxLayout(line);
    input->setSpacing(10);
    input->setContentsMargins(16, 10, 12, 10);
    auto *prompt = new QLabel(">_", line);
    prompt->setObjectName("terminalPrompt");
    prompt->setFont(m_console->font());
    input->addWidget(prompt);
    m_command = new QLineEdit(line);
    m_command->setObjectName("terminalCommand");
    m_command->setAccessibleName(tr("单行命令"));
    m_command->setFont(m_console->font());
    m_command->setMaxLength(4096);
    input->addWidget(m_command, 1);
    m_ending = new QComboBox(line);
    m_ending->setObjectName("terminalEnding");
    m_ending->setAccessibleName(tr("发送行尾"));
    m_ending->setToolTip(tr("发送行尾"));
    m_ending->addItem("CR", QByteArray("\r"));
    m_ending->addItem("LF", QByteArray("\n"));
    m_ending->addItem("CRLF", QByteArray("\r\n"));
    m_ending->addItem(tr("无行尾"), QByteArray());
    input->addWidget(m_ending);
    m_send = new QPushButton(TerminalStyle::icon(TerminalStyle::Send, Qt::white), tr("发送"), line);
    m_send->setObjectName("terminalSend");
    m_send->setProperty("primary", true);
    m_send->setMinimumWidth(86);
    input->addWidget(m_send);
    for (auto *field : QList<QWidget *>{m_command, m_ending, m_send})
        field->setFixedHeight(controlHeight(line));
    screen->addWidget(line);
    layout->addWidget(panel, 1);
    setStyleSheet(TerminalStyle::connectionStyle());
    if (!FluentUI::highContrast()) {
        const bool dark = qGray(qApp->palette().color(QPalette::Base).rgb()) < 128;
        panel->setStyleSheet(TerminalStyle::panelStyle(dark));
    }

    new FluentUI::ResizeObserver(this, [=] {
        const bool compact = width() < qMax(660, fontMetrics().height() * 36);
        const bool stacked = width() < qMax(400, fontMetrics().height() * 22);
        const int margin = compact ? 8 : 24;
        heading->setDirection(stacked ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        heading->setAlignment(selector, stacked ? Qt::AlignLeft : Qt::AlignRight);
        tools->setSpacing(stacked ? 2 : 10);
        divider->setVisible(!stacked);
        prompt->setVisible(!stacked);
        m_send->setMinimumWidth(stacked ? 56 : 86);
        layout->setContentsMargins(margin, 10, margin, compact ? 8 : 20);
        layout->setSpacing(compact ? 6 : 14);
        heading->setSpacing(compact ? 5 : 12);
        m_modes->setTabText(0, compact ? tr("串口") : tr("串口终端"));
        m_modes->setTabText(1, compact ? tr("Telnet") : tr("Telnet 终端"));
        settings->setContentsMargins(compact ? 8 : 16, compact ? 8 : 12, compact ? 8 : 16, compact ? 8 : 16);
        settings->setSpacing(compact ? 8 : 12);
        connection->setSpacing(compact ? 8 : 12);
        connection->setDirection(compact ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        toolbar->setDirection(compact ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        toolbar->setContentsMargins(compact ? 10 : 16, compact ? 5 : 7, 10, compact ? 5 : 7);
        m_console->setMinimumHeight(compact ? 120 : 160);
        const bool iconsOnly = width() < qMax(410,fontMetrics().height()*22) || (!compact && width() < 720);
        for (auto *button : {save, clear})
            button->setText(iconsOnly ? QString{} : button->accessibleName());
        m_command->setPlaceholderText(compact ? tr("输入命令") : tr("输入命令，按 Enter 发送"));
        input->setSpacing(compact ? 5 : 10);
        input->setContentsMargins(compact ? 8 : 16, compact ? 6 : 10, compact ? 8 : 12, compact ? 6 : 10);
    });

    connect(m_modes, &QTabBar::currentChanged, pages, &QStackedWidget::setCurrentIndex);
    connect(m_modes, &QTabBar::currentChanged, this, [this](int mode) {
        m_ending->setCurrentIndex(mode == 0 ? 0 : 2);
        m_echo->setChecked(false);
        m_error->hide();
        if (mode == 0) refreshPorts();
        refreshControls();
    });
    connect(m_connect, &QPushButton::clicked, this, [this] {
        if (m_device) endSession();
        else connectTerminal();
    });
    connect(m_port, &QComboBox::currentIndexChanged, this, &TerminalWidget::updateConnectEnabled);
    connect(m_host, &QLineEdit::textChanged, this, &TerminalWidget::updateConnectEnabled);
    connect(follow, &QCheckBox::toggled, m_console, &TerminalConsole::setFollow);
    connect(clear, &QPushButton::clicked, m_console, &TerminalConsole::resetScreen);
    connect(save, &QPushButton::clicked, this, &TerminalWidget::saveOutput);
    connect(m_console, &TerminalConsole::typed, this, &TerminalWidget::send);
    connect(m_console, &TerminalConsole::enterPressed, this, [this] {
        send(m_ending->currentData().toByteArray());
    });
    connect(m_send, &QPushButton::clicked, this, [this] {
        const auto text = m_command->text();
        if (text.contains('\r') || text.contains('\n')) {
            m_error->setText(tr("请一次发送一行命令。"));
            m_error->show();
            return;
        }
        if (send(text.toUtf8() + m_ending->currentData().toByteArray()))
            m_command->clear();
    });
    connect(m_command, &QLineEdit::returnPressed, m_send, &QPushButton::click);
    updateCounters();
    refreshControls();
}

void TerminalWidget::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateIcons();
    if (!m_device && m_modes->currentIndex() == 0)
        refreshPorts();
}

void TerminalWidget::insertLeadingHeaderWidget(QWidget *widget)
{
    if (!m_titleRow || !widget) return;
    widget->setParent(this);
    auto *sep = new QFrame(this);
    sep->setFrameShape(QFrame::VLine);
    sep->setFrameShadow(QFrame::Plain);
    sep->setFixedSize(1, 18);
    sep->setStyleSheet(QStringLiteral("background:palette(mid);border:0;"));
    m_titleRow->insertWidget(0, widget, 0, Qt::AlignVCenter);
    m_titleRow->insertWidget(1, sep, 0, Qt::AlignVCenter);
}

void TerminalWidget::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && m_connect) {
        updateIcons();
        if (auto *panel = findChild<QFrame *>(QStringLiteral("terminalPanel"))) {
            if (FluentUI::highContrast())
                panel->setStyleSheet(QString());
            else
                panel->setStyleSheet(TerminalStyle::panelStyle(
                    qGray(qApp->palette().color(QPalette::Base).rgb()) < 128));
        }
    }
}

TerminalWidget::~TerminalWidget()
{
    if (m_device) {
        m_device->disconnect(this);
        m_device->close();
    }
}

QWidget *TerminalWidget::serialSettings()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    m_port = new PortComboBox(page);
    m_port->setObjectName("terminalPort");
    m_port->setPlaceholderText(tr("未发现串口"));
    m_port->setMinimumContentsLength(4);
    m_port->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_port->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_port->setMinimumWidth(90);
    addField(row, tr("串口"), m_port, 2);
    m_refresh = new QPushButton(page);
    m_refresh->setObjectName("terminalRefresh");
    m_refresh->setAccessibleName(tr("刷新串口"));
    m_refresh->setToolTip(tr("刷新串口"));
    m_refresh->setFixedSize(controlHeight(page), controlHeight(page));
    row->addWidget(m_refresh, 0, Qt::AlignBottom);
    connect(m_refresh, &QPushButton::clicked, this, &TerminalWidget::refreshPorts);
    auto *serialValues = new QHBoxLayout;
    serialValues->setSpacing(8);
    layout->addLayout(serialValues);
    serialValues->addLayout(row, 2);
    auto *baudRow = new QHBoxLayout;
    baudRow->setSpacing(8);
    serialValues->addLayout(baudRow, 2);
    m_baud = new QComboBox(page);
    m_baud->setObjectName("terminalBaud");
    for (int rate : {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600})
        m_baud->addItem(QString::number(rate), rate);
    m_baud->setCurrentText("115200");
    addField(baudRow, tr("波特率"), m_baud, 1);
    auto *more = new QPushButton(page);
    more->setObjectName("terminalMore");
    more->setFixedHeight(controlHeight(page));
    more->setCheckable(true);
    baudRow->addWidget(more, 0, Qt::AlignBottom);
    auto *options = new QHBoxLayout(m_extra);
    options->setContentsMargins(0, 0, 0, 0);
    options->setSpacing(8);
    auto *first = new QHBoxLayout;
    auto *last = new QHBoxLayout;
    options->addLayout(first, 5);
    options->addLayout(last, 6);
    new FluentUI::ResizeObserver(this, [this, serialValues, options] {
        const auto direction = width() < qMax(398, fontMetrics().height()*22)
                ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        serialValues->setDirection(direction);
        options->setDirection(direction);
    });
    m_bits = new QComboBox(m_extra);
    for (int bits : {8, 7, 6, 5}) m_bits->addItem(QString::number(bits), bits);
    addField(first, tr("数据位"), m_bits, 2);
    m_parity = new QComboBox(m_extra);
    m_parity->addItem(tr("无"), QSerialPort::NoParity);
    m_parity->addItem(tr("奇校验"), QSerialPort::OddParity);
    m_parity->addItem(tr("偶校验"), QSerialPort::EvenParity);
    addField(first, tr("校验"), m_parity, 3);
    m_stop = new QComboBox(m_extra);
    m_stop->addItem("1", QSerialPort::OneStop);
    m_stop->addItem("2", QSerialPort::TwoStop);
    addField(last, tr("停止位"), m_stop, 2);
    m_flow = new QComboBox(m_extra);
    m_flow->addItem(tr("无"), QSerialPort::NoFlowControl);
    m_flow->addItem("RTS/CTS", QSerialPort::HardwareControl);
    m_flow->addItem("XON/XOFF", QSerialPort::SoftwareControl);
    addField(last, tr("流控"), m_flow, 4);
    for (auto *combo : {m_bits, m_parity, m_stop, m_flow})
        combo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_extra->hide();
    connect(more, &QPushButton::toggled, m_extra, [this](bool checked) {
        FluentMotion::animateCollapsible(m_extra, checked, false);
    });
    connect(m_modes, &QTabBar::currentChanged, m_extra, [=](int mode) {
        FluentMotion::animateCollapsible(m_extra, mode == 0 && more->isChecked(), true);
    });
    const auto summary = [=] {
        const QString code = m_bits->currentText() + QString("NOE").at(m_parity->currentIndex())
            + m_stop->currentText();
        more->setText(code + (more->isChecked() ? tr("  收起") : tr("  更多")));
    };
    for (auto *box : {m_bits, m_parity, m_stop})
        connect(box, &QComboBox::currentIndexChanged, page, summary);
    connect(more, &QPushButton::toggled, page, summary);
    summary();
    return page;
}

QWidget *TerminalWidget::telnetSettings()
{
    auto *page = new QWidget;
    auto *row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(12);
    m_defaultHost = WidetempMaintenance::savedAddress().toString();
    m_host = new QLineEdit(m_defaultHost, page);
    m_host->setObjectName("terminalHost");
    m_host->setMaxLength(253);
    addField(row, tr("主机地址"), m_host, 3);
    m_tcpPort = new QSpinBox(page);
    m_tcpPort->setObjectName("terminalTcpPort");
    m_tcpPort->setRange(1, 65535);
    m_tcpPort->setValue(23);
    addField(row, tr("端口"), m_tcpPort, 1);
    return page;
}

void TerminalWidget::refreshMaintenanceTarget()
{
    const auto target = WidetempMaintenance::savedAddress().toString();
    if (target == m_defaultHost) return;
    if (m_host->text().trimmed() == m_defaultHost) {
        if (m_device && m_modes->currentIndex() == 1)
            endSession(tr("维护地址已变更，请重新连接。"));
        m_host->setText(target);
    }
    m_defaultHost = target;
}

void TerminalWidget::refreshPorts()
{
    const auto previous = m_port->currentData().toString();
    m_port->clear();
    for (const auto &info : QSerialPortInfo::availablePorts()) {
        const QString name = info.portName();
        m_port->addItem(info.description().isEmpty() ? name : name + "  ·  " + info.description(), name);
        m_port->setItemData(m_port->count() - 1, info.systemLocation(), Qt::ToolTipRole);
    }
    const int index = m_port->findData(previous);
    m_port->setCurrentIndex(previous.isEmpty() && m_port->count() ? 0 : index);
    m_port->setPlaceholderText(m_port->count() ? tr("请选择串口") : tr("未发现串口"));
}

void TerminalWidget::updateIcons()
{
    const auto colors = qApp->palette();
    const auto accent = colors.color(QPalette::Highlight);
    const auto muted = colors.color(QPalette::PlaceholderText);
    const bool serial = m_modes->currentIndex() == 0;
    m_modes->setTabIcon(0, TerminalStyle::icon(TerminalStyle::Serial, serial ? accent : muted));
    m_modes->setTabIcon(1, TerminalStyle::icon(TerminalStyle::Network, serial ? muted : accent));
    m_refresh->setIcon(TerminalStyle::icon(TerminalStyle::Refresh, colors.color(QPalette::ButtonText)));
    m_connect->setIcon(TerminalStyle::icon(TerminalStyle::Power,
        colors.color(m_device ? QPalette::ButtonText : QPalette::HighlightedText)));
}

void TerminalWidget::updateConnectEnabled()
{
    const bool serial = m_modes->currentIndex() == 0;
    m_connect->setEnabled(m_device || (serial ? m_port->currentIndex() >= 0 : !m_host->text().trimmed().isEmpty()));
}

void TerminalWidget::refreshControls()
{
    const bool serial = m_modes->currentIndex() == 0;
    const bool busy = m_device != nullptr;
    m_modes->setTabEnabled(serial ? 1 : 0, !busy);
    m_settings->setEnabled(!busy);
    m_extra->setEnabled(!busy);
    m_connect->setProperty("primary", !busy);
    m_connect->style()->unpolish(m_connect);
    m_connect->style()->polish(m_connect);
    updateIcons();
    m_connect->setText(m_connected ? tr("断开连接") : busy ? tr("取消连接") : tr("连接"));
    updateConnectEnabled();
    m_status->setText(m_connected ? tr("●  已连接") : busy ? tr("●  连接中") : tr("●  未连接"));
    m_status->setProperty("tone", m_connected ? "ok" : busy ? "accent" : "muted");
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
    m_send->setEnabled(m_connected);
    m_command->setEnabled(m_connected);
    m_console->setInteractive(m_connected);
}

void TerminalWidget::connectTerminal()
{
    m_error->hide();
    if (m_modes->currentIndex() == 0) {
        auto *port = new QSerialPort(this);
        m_device = port;
        port->setPortName(m_port->currentData().toString());
        port->setReadBufferSize(65536);
        if (!port->setBaudRate(m_baud->currentData().toInt())
            || !port->setDataBits(QSerialPort::DataBits(m_bits->currentData().toInt()))
            || !port->setParity(QSerialPort::Parity(m_parity->currentData().toInt()))
            || !port->setStopBits(QSerialPort::StopBits(m_stop->currentData().toInt()))
            || !port->setFlowControl(QSerialPort::FlowControl(m_flow->currentData().toInt()))
            || !port->open(QIODevice::ReadWrite)) {
            endSession(tr("无法打开 %1，请检查串口是否被占用或参数是否正确。%2")
                       .arg(port->portName(), port->errorString()));
            return;
        }
        connect(port, &QSerialPort::errorOccurred, this, [this, port](QSerialPort::SerialPortError error) {
            if (error != QSerialPort::NoError && m_device == port)
                endSession(tr("串口通信中断。%1").arg(port->errorString()));
        });
        connected();
        return;
    }

    auto *socket = new QTcpSocket(this);
    m_device = socket;
    socket->setReadBufferSize(65536);
    refreshControls();
    connect(socket, &QTcpSocket::connected, this, &TerminalWidget::connected);
    connect(socket, &QTcpSocket::errorOccurred, this, [this, socket](QAbstractSocket::SocketError error) {
        if (error == QAbstractSocket::RemoteHostClosedError) {
            if (socket->bytesAvailable()) receive();
            endSession(tr("对端已关闭 Telnet 连接。"));
        } else {
            endSession(tr("Telnet 连接出错。%1").arg(socket->errorString()));
        }
    });
    connect(socket, &QTcpSocket::disconnected, this, [this] { endSession(tr("Telnet 连接已断开。")); });
    QTimer::singleShot(8000, socket, [this, socket] {
        if (m_device == socket && !m_connected)
            endSession(tr("连接超时，请检查主机地址、端口和网络。"));
    });
    socket->connectToHost(m_host->text().trimmed(), quint16(m_tcpPort->value()));
}

void TerminalWidget::connected()
{
    m_connected = true;
    m_telnet = {};
    m_received = m_sent = 0;
    updateCounters();
    m_console->resetScreen();
    connect(m_device, &QIODevice::readyRead, this, &TerminalWidget::receive);
    refreshControls();
    if (isVisible()) m_console->setFocus();
    emit sessionChanged(m_modes->currentIndex() == 0
        ? m_port->currentData().toString()
        : tr("Telnet %1:%2").arg(m_host->text().trimmed()).arg(m_tcpPort->value()));
    if (m_device->bytesAvailable()) receive();
}

void TerminalWidget::endSession(const QString &error)
{
    if (m_device) {
        m_device->disconnect(this);
        if (auto *socket = qobject_cast<QTcpSocket *>(m_device))
            socket->abort();
        else if (m_device->isOpen())
            m_device->close();
        m_device->deleteLater();
        m_device = nullptr;
    }
    m_connected = false;
    emit sessionChanged({});
    m_command->clear();
    m_error->setText(error);
    m_error->setVisible(!error.isEmpty());
    refreshControls();
}

void TerminalWidget::receive()
{
    if (!m_connected) return;
    auto data = m_device->readAll();
    if (!m_connected) return;
    if (m_modes->currentIndex() == 1) {
        const auto input = m_telnet.receive(data);
        data = input.text;
        if (!input.reply.isEmpty() && !write(input.reply)) return;
    }
    if (!data.isEmpty()) {
        m_received += data.size();
        m_console->display(data);
        updateCounters();
    }
}

bool TerminalWidget::write(const QByteArray &bytes)
{
    if (!m_connected || bytes.isEmpty()) return false;
    if (m_device->bytesToWrite() + bytes.size() > 65536) {
        m_error->setText(tr("发送缓冲区已满或内容过长，请稍后分段发送。"));
        m_error->show();
        return false;
    }
    if (m_device->write(bytes) != bytes.size()) {
        if (m_device)
            endSession(tr("发送失败。%1").arg(m_device->errorString()));
        return false;
    }
    return m_connected;
}

bool TerminalWidget::send(const QByteArray &bytes)
{
    if (!write(m_modes->currentIndex() == 1 ? TelnetCodec::encode(bytes) : bytes))
        return false;
    m_error->hide();
    m_sent += bytes.size();
    if (m_echo->isChecked()) {
        m_console->display(bytes);
        if (bytes.endsWith('\r')) m_console->display("\n");
    }
    updateCounters();
    return true;
}

void TerminalWidget::updateCounters()
{
    m_counters->setText(tr("<span style='color:#5fdac2'>↓ 接收</span>&nbsp; %1 B &nbsp;&nbsp;&nbsp;"
                           "<span style='color:#83bfff'>↑ 发送</span>&nbsp; %2 B").arg(m_received).arg(m_sent));
}

void TerminalWidget::saveOutput()
{
    const auto path = QFileDialog::getSaveFileName(this, tr("保存终端输出"), "terminal.txt", tr("文本文件 (*.txt)"));
    if (path.isEmpty()) return;
    QSaveFile file(path);
    const auto data = m_console->toPlainText().toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        UiDialogs::warning(this, tr("保存失败"), file.errorString());
}
