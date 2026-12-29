// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QPlainTextEdit>
#include <QStringDecoder>

class TerminalConsole final : public QPlainTextEdit
{
    Q_OBJECT
public:
    explicit TerminalConsole(QWidget *parent);
    void display(const QByteArray &bytes);
    void resetScreen();
    void setFollow(bool follow);
    void setInteractive(bool interactive);

signals:
    void typed(const QByteArray &bytes);
    void enterPressed();

protected:
    void paintEvent(QPaintEvent *event) override;
    bool event(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void applyCsi(QTextCursor &cursor, QChar command);
    QStringDecoder decoder{QStringDecoder::Utf8};
    enum Escape { Normal, Esc, Csi, Osc, OscEsc } escape = Normal;
    QString parameters;
    QTextCharFormat format;
    int column = 0;
    bool following = true;
    bool interactive = false;
};
