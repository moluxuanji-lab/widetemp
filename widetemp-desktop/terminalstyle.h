// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QIcon>
#include <QPainter>

namespace TerminalStyle {
enum Symbol { Serial, Network, Refresh, Power, Save, Clear, Send };

inline QIcon icon(Symbol symbol, QColor color)
{
    QPixmap pixmap(36, 36);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    switch (symbol) {
    case Serial:
        p.drawPolygon(QPolygonF{{2, 5}, {16, 5}, {14, 13}, {4, 13}});
        for (int x : {6, 9, 12}) p.drawPoint(QPointF(x, 7.75));
        for (qreal x : {7.5, 10.5}) p.drawPoint(QPointF(x, 10.25));
        break;
    case Network:
        p.drawEllipse(QRectF(2, 2, 14, 14));
        p.drawEllipse(QRectF(6, 2, 6, 14));
        p.drawLine(2, 9, 16, 9);
        break;
    case Refresh:
        p.drawArc(QRectF(2.5, 2.5, 13, 13), 35 * 16, 294 * 16);
        p.drawPolyline(QPolygonF{{11, 5.5}, {15, 5.5}, {15, 1.5}});
        break;
    case Power:
        p.drawArc(QRectF(2.5, 3, 13, 13), 128 * 16, 284 * 16);
        p.drawLine(9, 1, 9, 8);
        break;
    case Save:
        p.drawLine(9, 2, 9, 11);
        p.drawPolyline(QPolygonF{{5.5, 7.5}, {9, 11}, {12.5, 7.5}});
        p.drawPolyline(QPolygonF{{2.5, 11}, {2.5, 15}, {15.5, 15}, {15.5, 11}});
        break;
    case Clear:
        p.drawPolygon(QPolygonF{{2, 11}, {10.5, 2.5}, {16, 8}, {9, 15}, {6, 15}});
        p.drawLine(6, 7, 12, 13);
        p.drawLine(9, 15, 16, 15);
        break;
    case Send:
        p.drawPolygon(QPolygonF{{2, 8}, {16, 2}, {10, 16}, {8, 10}});
        p.drawLine(8, 10, 16, 2);
        break;
    }
    return QIcon(pixmap);
}

inline QString connectionStyle()
{
    return QStringLiteral(R"(
        QLabel#terminalStatus { padding:4px 10px; border-radius:11px; }
        QLabel#terminalStatus[tone="muted"] { background:palette(alternate-base); }
        QFrame#terminalSwitch { background:palette(alternate-base); border-radius:8px; }
        QTabBar#terminalMode::tab {
            padding:6px 13px; border:1px solid transparent; border-radius:6px;
            color:palette(window-text); background:transparent;
        }
        QTabBar#terminalMode::tab:enabled:hover { background:palette(window); }
        QTabBar#terminalMode::tab:selected {
            background:palette(base); color:palette(highlight); border-color:palette(mid); font-weight:600;
        }
        QTabBar#terminalMode::tab:selected:focus { border-color:palette(highlight); }
        QFrame#terminalSettings QComboBox, QLineEdit#terminalHost, QSpinBox#terminalTcpPort,
        QFrame#terminalSettings QPushButton { border-radius:6px; }
        QFrame#terminalSettings QComboBox { padding-right:8px; }
        QFrame#terminalSettings QComboBox:focus, QFrame#terminalSettings QComboBox:on { padding-right:7px; }
        QFrame#terminalSettings QPushButton:checked { background:palette(alternate-base); color:palette(highlight); }
        QPushButton#terminalConnect { font-weight:600; }
    )");
}

// Cohesive slate terminal canvas that sits harmoniously inside both light and dark themes.
inline QString panelStyle(bool dark = true)
{
    const QString outerBorder = dark ? QStringLiteral("#394352") : QStringLiteral("#8a97a8");
    return QStringLiteral(R"(
        QFrame#terminalPanel { background:#1c2128; border:1px solid %1; border-radius:10px; }
        QFrame#terminalTools {
            background:#252c35; border-top-left-radius:9px; border-top-right-radius:9px;
            border-bottom:1px solid #374151;
        }
        QLabel#terminalCounters { color:#d6e1ee; }
        QFrame#terminalDivider { background:#4b5563; border:0; }
        QFrame#terminalTools QCheckBox { color:#d6e1ee; spacing:6px; }
        QFrame#terminalTools QCheckBox:focus { border-color:#7fc6ff; }
        QFrame#terminalTools QCheckBox::indicator { width:14px; height:14px; background:#1c2128; border:1px solid #7d91a9; }
        QFrame#terminalTools QCheckBox::indicator:checked {
            background:#1976d2; border-color:#499af1; image:url(:/fluent/fluent-icons/check-paper.xpm);
        }
        QFrame#terminalTools QCheckBox::indicator:hover { border-color:#b0dcff; }
        QFrame#terminalTools QPushButton {
            color:#d6e1ee; background:transparent; border:1px solid transparent;
            border-radius:5px; padding:2px 7px;
        }
        QFrame#terminalTools QPushButton:hover { background:#333c47; color:white; }
        QFrame#terminalTools QPushButton:pressed { background:#3f4a57; }
        QFrame#terminalTools QPushButton:focus { border-color:#7fc6ff; }
        QPlainTextEdit#terminalConsole {
            background:#1c2128; color:#e6edf3; border:0; border-left:2px solid transparent;
            border-radius:0; padding:12px; selection-background-color:#31587c; selection-color:white;
            placeholder-text-color:#9badc3;
        }
        QPlainTextEdit#terminalConsole:focus { border-left-color:#60b9ff; }
        QPlainTextEdit#terminalConsole QScrollBar::handle:vertical { background:#526072; }
        QFrame#terminalInput {
            background:#202730; border-top:1px solid #374151;
            border-bottom-left-radius:9px; border-bottom-right-radius:9px;
        }
        QLabel#terminalPrompt { color:#72c8ff; font-weight:600; }
        QLineEdit#terminalCommand {
            background:transparent; border:1px solid transparent; color:#f1f6ff;
            placeholder-text-color:#9badc3; padding:4px;
        }
        QLineEdit#terminalCommand:focus { border-bottom-color:#72c8ff; }
        QComboBox#terminalEnding {
            color:#deebfa; background:#2b333e; border:1px solid #475569; border-radius:6px;
        }
        QComboBox#terminalEnding:focus, QComboBox#terminalEnding:hover { border-color:#72c8ff; }
        QComboBox#terminalEnding::down-arrow { image:url(:/fluent/fluent-icons/arrow-paper.xpm); }
        QComboBox#terminalEnding::down-arrow:on { image:url(:/fluent/fluent-icons/arrow-up-paper.xpm); }
        QPushButton#terminalSend { border-radius:6px; font-weight:600; }
        QPushButton#terminalSend:enabled { background:#146ac9; color:white; border-color:#3487df; }
        QPushButton#terminalSend:enabled:hover { background:#237be0; }
        QPushButton#terminalSend:enabled:pressed { background:#0c5bb1; }
        QPushButton#terminalSend:focus { border-color:#96d6ff; }
        QPushButton#terminalSend:disabled { background:#2b333e; border-color:#3a4554; color:#9fb1c9; }
    )").arg(outerBorder);
}
}
