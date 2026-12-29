// SPDX-License-Identifier: GPL-3.0-or-later
#include "terminalconsole.h"

#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>
#include <QTextBlock>

TerminalConsole::TerminalConsole(QWidget *parent) : QPlainTextEdit(parent)
{
    setObjectName("terminalConsole");
    setAccessibleName(tr("终端输出与键盘输入"));
    setReadOnly(true);
    setTextInteractionFlags(Qt::TextSelectableByKeyboard | Qt::TextSelectableByMouse);
    setCursorWidth(2);
    setUndoRedoEnabled(false);
    setMaximumBlockCount(5000);
    setMinimumHeight(160);
    auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
#ifdef Q_OS_WIN
    font.setFamilies({"Cascadia Mono", "Consolas", font.family()});
#endif
    font.setStyleHint(QFont::Monospace);
    font.setPointSizeF(qMax(11.5, font.pointSizeF()));
    setFont(font);
}

void TerminalConsole::paintEvent(QPaintEvent *event)
{
    QPlainTextEdit::paintEvent(event);
    if (interactive || !document()->isEmpty()) return;

    // Draw the idle state outside the document so it cannot be copied or exported.
    QPainter p(viewport());
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(viewport()->rect().center());
    auto ink = palette().text().color();
    ink.setAlpha(90);
    p.setPen(QPen(ink, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawRoundedRect(QRectF(-25, -37, 50, 36), 6, 6);
    p.drawLine(-45, -19, -33, -19);
    p.drawLine(33, -19, 45, -19);
    ink.setAlpha(185);
    p.setPen(QPen(ink, 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(QPolygonF{{-12, -25}, {-6, -19}, {-12, -13}});
    p.drawLine(0, -13, 11, -13);
    p.setFont(QApplication::font());
    const int w = viewport()->width();
    p.drawText(QRect(-w / 2, 12, w, p.fontMetrics().height()), Qt::AlignCenter,
               tr("等待连接"));
}

void TerminalConsole::setInteractive(bool enabled)
{
    if (interactive == enabled) return;
    interactive = enabled;
    setPlaceholderText(enabled ? tr("等待设备输出，可在此直接键入命令…") : QString{});
    viewport()->update();
}

void TerminalConsole::setFollow(bool follow)
{
    following = follow;
    if (following)
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
}

void TerminalConsole::resetScreen()
{
    clear();
    column = 0;
    format = {};
    decoder = QStringDecoder(QStringDecoder::Utf8);
    escape = Normal;
    parameters.clear();
}

// Only interpret the line editing and formatting used by embedded shells.
// Never execute terminal escape sequences or pass remote output to a rich text parser.
void TerminalConsole::applyCsi(QTextCursor &cursor, QChar command)
{
    const int n = parameters.toInt();
    switch (command.unicode()) {
    case 'm': {
        static constexpr QRgb colors[] = {
            0x8995a5, 0xff8484, 0x78dfad, 0xf6cf76, 0x80baff, 0xd8a6ff, 0x6edce8, 0xe4edf6
        };
        for (const QString &arg : parameters.split(';')) {
            int code = arg.toInt();
            if (code == 0) format = {};
            else if (code == 1) format.setFontWeight(QFont::Bold);
            else if (code == 22) format.clearProperty(QTextFormat::FontWeight);
            else if (code == 39) format.clearForeground();
            else if ((code >= 30 && code <= 37) || (code >= 90 && code <= 97))
                format.setForeground(QColor::fromRgb(colors[code % 10]));
        }
        break;
    }
    case 'K':
        if (n == 2) cursor.movePosition(QTextCursor::StartOfBlock);
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
        break;
    case 'J':
        if (n == 2) {
            cursor.select(QTextCursor::Document);
            cursor.removeSelectedText();
        }
        break;
    case 'C':
    case 'D': {
        const int delta = (command == 'C' ? 1 : -1) * qBound(1, n, 8192);
        const auto line = cursor.block();
        cursor.setPosition(line.position() + qBound(0, cursor.positionInBlock() + delta, line.length() - 1));
        break;
    }
    }
}

void TerminalConsole::display(const QByteArray &bytes)
{
    const QString text = decoder(bytes);
    QTextCursor cursor(document()->lastBlock());
    cursor.setPosition(cursor.position() + qMin(column, cursor.block().length() - 1));
    cursor.beginEditBlock();
    for (qsizetype i = 0; i < text.size();) {
        const QChar ch = text.at(i++);
        if (escape == Osc || escape == OscEsc) {
            if (ch == '\a' || (escape == OscEsc && ch == '\\')) escape = Normal;
            else escape = ch == '\x1b' ? OscEsc : Osc;
        } else if (escape == Esc) {
            escape = ch == '[' ? Csi : ch == ']' ? Osc : Normal;
            parameters.clear();
        } else if (escape == Csi) {
            if (ch >= '@' && ch <= '~') {
                applyCsi(cursor, ch);
                escape = Normal;
            } else if (parameters.size() < 64) {
                parameters += ch;
            } else {
                escape = Normal;
            }
        } else if (ch == '\x1b') {
            escape = Esc;
        } else if (ch == '\r') {
            cursor.movePosition(QTextCursor::StartOfBlock);
        } else if (ch == '\n') {
            cursor.movePosition(QTextCursor::EndOfBlock);
            cursor.insertBlock();
        } else if (ch == '\b') {
            if (cursor.positionInBlock()) cursor.movePosition(QTextCursor::PreviousCharacter);
        } else if (ch >= ' ' || ch == '\t') {
            // Batch ordinary text. Limit even unterminated serial lines.
            if (cursor.positionInBlock() >= 8192) cursor.insertBlock();
            const auto start = i - 1;
            const auto end = qMin(text.size(), start + 8192 - cursor.positionInBlock());
            while (i < end && text.at(i) >= ' ') ++i;
            const int overwrite = qMin<int>(i - start, cursor.block().length() - 1 - cursor.positionInBlock());
            if (overwrite)
                cursor.setPosition(cursor.position() + overwrite, QTextCursor::KeepAnchor);
            cursor.insertText(text.mid(start, i - start), format);
        }
    }
    cursor.endEditBlock();
    column = cursor.positionInBlock();
    if (following) {
        if (!textCursor().hasSelection())
            setTextCursor(cursor);
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    }
}

bool TerminalConsole::event(QEvent *event)
{
    // QWidget normally consumes Tab for focus traversal. Shift+Tab still leaves the console.
    if (interactive && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Tab && key->modifiers() == Qt::NoModifier) {
            emit typed("\t");
            return true;
        }
    }
    return QPlainTextEdit::event(event);
}

void TerminalConsole::keyPressEvent(QKeyEvent *event)
{
    if (!interactive || (event->matches(QKeySequence::Copy) && textCursor().hasSelection())) {
        QPlainTextEdit::keyPressEvent(event);
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        // Do not execute newlines embedded in clipboard data.
        emit typed(QApplication::clipboard()->text().section('\n', 0, 0).section('\r', 0, 0).toUtf8());
        return;
    }
    if (event->modifiers() == Qt::ControlModifier && event->key() >= Qt::Key_A && event->key() <= Qt::Key_Z) {
        emit typed(QByteArray(1, char(event->key() - Qt::Key_A + 1)));
        return;
    }
    switch (event->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter: emit enterPressed(); break;
    case Qt::Key_Backspace: emit typed("\b"); break;
    case Qt::Key_Escape: emit typed("\x1b"); break;
    case Qt::Key_Up: emit typed("\x1b[A"); break;
    case Qt::Key_Down: emit typed("\x1b[B"); break;
    case Qt::Key_Right: emit typed("\x1b[C"); break;
    case Qt::Key_Left: emit typed("\x1b[D"); break;
    default:
        if (!event->text().isEmpty() && event->text().front().isPrint())
            emit typed(event->text().toUtf8());
        else
            QPlainTextEdit::keyPressEvent(event);
    }
}
