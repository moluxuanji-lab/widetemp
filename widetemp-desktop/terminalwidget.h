// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "telnetcodec.h"
#include <QWidget>

class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QIODevice;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTabBar;
class TerminalConsole;

class TerminalWidget final : public QWidget
{
    Q_OBJECT
public:
    explicit TerminalWidget(QWidget *parent = nullptr);
    ~TerminalWidget() override;
    void refreshMaintenanceTarget();
    void insertLeadingHeaderWidget(QWidget *widget);

signals:
    void sessionChanged(const QString &endpoint);

private:
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;
    QWidget *serialSettings();
    QWidget *telnetSettings();
    void updateIcons();
    void refreshPorts();
    void connectTerminal();
    void connected();
    void endSession(const QString &error = {});
    void refreshControls();
    void updateConnectEnabled();
    void receive();
    bool write(const QByteArray &bytes);
    bool send(const QByteArray &bytes);
    void updateCounters();
    void saveOutput();

    QTabBar *m_modes;
    QWidget *m_settings, *m_extra;
    QComboBox *m_port, *m_baud, *m_bits, *m_parity, *m_stop, *m_flow;
    QLineEdit *m_host, *m_command;
    QSpinBox *m_tcpPort;
    QComboBox *m_ending;
    QCheckBox *m_echo;
    QPushButton *m_connect = nullptr, *m_send, *m_refresh;
    QLabel *m_status, *m_error, *m_counters;
    QHBoxLayout *m_titleRow = nullptr;
    TerminalConsole *m_console;
    QString m_defaultHost;
    QIODevice *m_device = nullptr;
    TelnetCodec m_telnet;
    bool m_connected = false;
    qint64 m_received = 0, m_sent = 0;
};
