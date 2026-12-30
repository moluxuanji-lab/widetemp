// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QApplication>
#include <QColor>
#include <QFrame>
#include <QFormLayout>
#include <QEvent>
#include <QListWidget>
#include <QMessageBox>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <functional>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QProxyStyle>
#include <QPushButton>
#include <QSpinBox>
#include <QLineEdit>
#include <QKeyEvent>
#include <QIntValidator>
#include <QSignalBlocker>
#include <QStyle>
#include <QOperatingSystemVersion>
#include "localpreferences.h"
#include "fluentcombobox.h"
#include <QStyleHints>
#include <QVBoxLayout>
#if QT_VERSION >= QT_VERSION_CHECK(6,10,0)
#include <QAccessibilityHints>
#endif
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <dwmapi.h>
#endif

namespace FluentUI {

inline constexpr int ControlHeight = 32;
inline constexpr int NarrowPageMaxWidth = 760;
inline constexpr int WidePageMaxWidth = 1120;

class WidgetStyle final : public QProxyStyle
{
public:
    WidgetStyle() : QProxyStyle(QStringLiteral("Fusion")) {}
    void polish(QWidget *widget) override
    {
        QProxyStyle::polish(widget);
        if (auto *combo = qobject_cast<QComboBox *>(widget))
            installComboPopup(*combo);
    }
    int styleHint(StyleHint hint, const QStyleOption *option = nullptr,
                  const QWidget *widget = nullptr, QStyleHintReturn *result = nullptr) const override
    {
        // Use an item-view popup rather than the menu delegate for combo boxes.
        if (hint == SH_ComboBox_Popup)
            return 0;
        return QProxyStyle::styleHint(hint, option, widget, result);
    }
};

class NumberEdit final : public QLineEdit
{
public:
    explicit NumberEdit(QSpinBox *model, QWidget *parent)
        : QLineEdit(parent), m_model(model),
          m_validator(new QIntValidator(model->minimum(), model->maximum(), this))
    {
        setAlignment(Qt::AlignHCenter);
        setMinimumWidth(48);
        setMinimumHeight(ControlHeight - 4);
        setObjectName(model->objectName());
        setValidator(m_validator);
        syncFromModel();
        connect(model, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
            syncFromModel();
        });
        connect(this, &QLineEdit::textChanged, this, [this](const QString &text) {
            bool ok = false;
            const int value = text.toInt(&ok);
            if (ok && value >= m_model->minimum() && value <= m_model->maximum() && m_model->value() != value)
                m_model->setValue(value);
        });
    }

    void setStepButtons(QPushButton *less, QPushButton *more)
    {
        m_less = less;
        m_more = more;
        syncFromModel();
    }

    void syncFromModel()
    {
        const int minValue = m_model->minimum();
        const int maxValue = m_model->maximum();
        const int value = m_model->value();
        m_validator->setRange(minValue, maxValue);
        const QString expected = QString::number(value);
        if (text() != expected) {
            const QSignalBlocker blocker(this);
            setText(expected);
        }
        if (m_less)
            m_less->setEnabled(value > minValue);
        if (m_more)
            m_more->setEnabled(value < maxValue);
    }

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) {
            if (event->key() == Qt::Key_Up)
                m_model->stepUp();
            else
                m_model->stepDown();
            syncFromModel();
            event->accept();
            return;
        }
        QLineEdit::keyPressEvent(event);
    }

    void focusOutEvent(QFocusEvent *event) override
    {
        syncFromModel();
        QLineEdit::focusOutEvent(event);
    }

private:
    QSpinBox *m_model;
    QIntValidator *m_validator;
    QPushButton *m_less = nullptr;
    QPushButton *m_more = nullptr;
};

class NumberBoxFocusSync final : public QObject
{
public:
    NumberBoxFocusSync(QFrame *box, QWidget *less, QWidget *edit, QWidget *more)
        : QObject(box), m_box(box), m_less(less), m_edit(edit), m_more(more)
    {
        box->installEventFilter(this);
        less->installEventFilter(this);
        edit->installEventFilter(this);
        more->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
            const bool focused = (event->type() == QEvent::FocusIn)
                || (m_less->hasFocus() && watched != m_less)
                || (m_edit->hasFocus() && watched != m_edit)
                || (m_more->hasFocus() && watched != m_more);
            if (m_box->property("focused").toBool() != focused) {
                m_box->setProperty("focused", focused);
                m_box->style()->unpolish(m_box);
                m_box->style()->polish(m_box);
                m_box->update();
            }
        } else if (watched == m_box && event->type() == QEvent::EnabledChange) {
            m_box->style()->unpolish(m_box);
            m_box->style()->polish(m_box);
            m_box->update();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QFrame *m_box;
    QWidget *m_less;
    QWidget *m_edit;
    QWidget *m_more;
};

inline QWidget *numberBox(QSpinBox *input, const QString &lessName, const QString &moreName,
                          const QString &controlPrefix)
{
    auto *box = new QFrame(input->parentWidget());
    box->setProperty("numberBox", true);
    box->setFixedHeight(ControlHeight);
    auto *row = new QHBoxLayout(box);
    row->setContentsMargins(1, 1, 1, 1);
    row->setSpacing(0);
    input->setParent(box);
    input->hide();
    input->setFocusPolicy(Qt::NoFocus);
    // Use a standalone line edit inside a unified compound frame.
    auto *edit = new NumberEdit(input, box);
    if (edit->objectName().isEmpty() && !controlPrefix.isEmpty())
        edit->setObjectName(controlPrefix);
    box->setFocusProxy(edit);
    const auto stepButton = [box, &controlPrefix](const QString &sign,
                                                  const QString &name,
                                                  const QString &suffix,
                                                  const char *role) {
        auto *button = new QPushButton(sign, box);
        button->setObjectName(controlPrefix + suffix);
        button->setProperty("stepRole", QLatin1String(role));
        button->setAccessibleName(name);
        button->setToolTip(name);
        button->setFixedSize(30, ControlHeight - 2);
        return button;
    };
    auto *less = stepButton(QStringLiteral("−"), lessName, QStringLiteral("Decrease"), "dec");
    auto *more = stepButton(QStringLiteral("+"), moreName, QStringLiteral("Increase"), "inc");
    row->addWidget(less);
    row->addWidget(edit, 1);
    row->addWidget(more);
    new NumberBoxFocusSync(box, less, edit, more);
    QWidget::setTabOrder(less, edit);
    QWidget::setTabOrder(edit, more);
    QObject::connect(less, &QPushButton::clicked, input, &QSpinBox::stepDown);
    QObject::connect(more, &QPushButton::clicked, input, &QSpinBox::stepUp);
    edit->setStepButtons(less, more);
    return box;
}

inline void syncNumberBox(QSpinBox *input)
{
    if (!input || !input->parentWidget())
        return;
    for (auto *child : input->parentWidget()->children()) {
        if (auto *edit = dynamic_cast<NumberEdit *>(child))
            edit->syncFromModel();
    }
}

inline void setNumberBoxRange(QSpinBox *input, int minimum, int maximum)
{
    if (!input)
        return;
    input->setRange(minimum, maximum);
    syncNumberBox(input);
}

inline QLabel *title(const QString &value, const char *role, QWidget *parent)
{
    auto *label = new QLabel(value, parent);
    label->setProperty("typeRole", role);
    const QByteArray kind(role);
    // Semantic type ramp built additively from the system font size.
    qreal ptDelta = 0.0;
    int pxDelta = 0;
    bool demiBold = false;
    if (kind == "page")         { ptDelta = 6.5; pxDelta = 8; demiBold = true; }
    else if (kind == "card")    { ptDelta = 2.5; pxDelta = 3; demiBold = true; }
    else if (kind == "brand")   { ptDelta = 1.0; pxDelta = 1; demiBold = true; }
    else if (kind == "section") { ptDelta = 0.0; pxDelta = 0; demiBold = true; }
    else if (kind == "caption") { ptDelta = -0.5; pxDelta = -1; }
    if (ptDelta != 0.0 || pxDelta != 0 || demiBold) {
        auto f = label->font();
        if (f.pointSizeF() > 0 && ptDelta != 0.0)
            f.setPointSizeF(qMax(8.5, f.pointSizeF() + ptDelta));
        else if (f.pixelSize() > 0 && pxDelta != 0)
            f.setPixelSize(qMax(11, f.pixelSize() + pxDelta));
        if (demiBold)
            f.setWeight(QFont::DemiBold);
        label->setFont(f);
    }
    label->setWordWrap(true);
    return label;
}

inline void addFormRow(QFormLayout *form, QLabel *label, QWidget *field, QWidget *alignTarget = nullptr)
{
    QWidget *target = alignTarget ? alignTarget : field;
    label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    if (target) {
        target->ensurePolished();
        label->setMinimumHeight(qMax(label->sizeHint().height(), target->sizeHint().height()));
    }
    form->addRow(label, field);
}

inline QLabel *addFormRow(QFormLayout *form, const QString &text, QWidget *field, QWidget *alignTarget = nullptr)
{
    auto *label = new QLabel(text, form->parentWidget());
    addFormRow(form, label, field, alignTarget);
    return label;
}

inline QVBoxLayout *card(const QString &caption, QWidget *parent)
{
    auto *frame = new QFrame(parent);
    frame->setProperty("card", true);
    auto *layout = new QVBoxLayout(frame);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(8);
    layout->addWidget(title(caption, "card", frame));
    return layout;
}

inline QIcon gear(const QColor &color)
{
    QPixmap pixmap(36, 36);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.25, Qt::SolidLine, Qt::RoundCap));
    p.drawEllipse(QPointF(9, 9), 2.5, 2.5);
    p.drawEllipse(QPointF(9, 9), 5.8, 5.8);
    for (int i = 0; i < 8; ++i) {
        p.save();
        p.translate(9, 9);
        p.rotate(i * 45);
        p.drawLine(QPointF(0, 5.8), QPointF(0, 7.9));
        p.restore();
    }
    return QIcon(pixmap);
}

enum PageIconId : int {
    IconMonitor = 0,
    IconCanCommunication = 1,
    IconCanSend = 2,
    IconWarning = 3,
    IconFileTransfer = 4,
    IconCanGateway = 5,
    IconClock = 6,
    IconDeviceConnection = 7,
    IconSliders = 8,
    IconFlasher = 9,
    IconMaintenance = 10,
    IconCanReceive = 11,
    IconDetectorEncoding = 12,
    IconTerminal = 13,
    IconMenu,
    IconBack,
};

inline QIcon pageIcon(int page, const QColor &color)
{
    QPixmap pixmap(72, 72);
    pixmap.setDevicePixelRatio(4);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    switch (page) {
        case IconMonitor:
            p.drawRoundedRect(QRectF(2.5, 3, 13, 10), 1.5, 1.5);
            p.drawLine(9, 13, 9, 15);
            p.drawLine(6, 15, 12, 15);
            break;
        case IconCanCommunication: // Distributed nodes on a shared CAN bus.
            p.drawLine(QPointF(2.4, 5.1), QPointF(15.6, 5.1));
            for (const qreal x : {4.1, 9.0, 13.9}) {
                p.drawLine(QPointF(x, 5.1), QPointF(x, 8.9));
                p.drawEllipse(QPointF(x, 10.65), 1.65, 1.65);
            }
            break;
        case IconCanSend: // Paper plane: send telemetry away from the host.
            p.drawPolygon(QPolygonF({QPointF(2.5, 8.9), QPointF(15.4, 3.0), QPointF(11.3, 15.0),
                                     QPointF(8.3, 10.2)}));
            p.drawLine(QPointF(8.3, 10.2), QPointF(15.4, 3.0));
            break;
        case IconWarning:
            p.drawPolygon(QPolygonF({QPointF(9, 2.5), QPointF(16, 15), QPointF(2, 15)}));
            p.drawLine(9, 7, 9, 10);
            p.drawPoint(9, 12.5);
            break;
        case IconFileTransfer: { // Folder carrying files in both directions.
            QPainterPath folder;
            folder.moveTo(2.4, 4.8);
            folder.lineTo(6.8, 4.8);
            folder.lineTo(8.4, 6.4);
            folder.lineTo(15.6, 6.4);
            folder.lineTo(15.6, 15.0);
            folder.lineTo(2.4, 15.0);
            folder.closeSubpath();
            p.drawPath(folder);
            p.drawLine(QPointF(5.6, 8.9), QPointF(12.1, 8.9));
            p.drawPolyline(QPolygonF({QPointF(10.4, 7.8), QPointF(12.2, 8.9), QPointF(10.4, 10.0)}));
            p.drawLine(QPointF(12.4, 12.8), QPointF(5.9, 12.8));
            p.drawPolyline(QPolygonF({QPointF(7.6, 11.7), QPointF(5.8, 12.8), QPointF(7.6, 13.9)}));
            break;
        }
        case IconCanGateway: // Router with two antennas and status LEDs.
            p.drawRoundedRect(QRectF(2.5, 8.1, 13, 6.6), 1.5, 1.5);
            p.drawLine(QPointF(5.1, 8.1), QPointF(3.6, 4.2));
            p.drawLine(QPointF(12.9, 8.1), QPointF(14.4, 4.2));
            p.drawEllipse(QPointF(3.6, 4.2), 0.75, 0.75);
            p.drawEllipse(QPointF(14.4, 4.2), 0.75, 0.75);
            p.drawLine(QPointF(5.2, 11.5), QPointF(6.7, 11.5));
            p.drawLine(QPointF(8.25, 11.5), QPointF(9.75, 11.5));
            p.drawLine(QPointF(11.3, 11.5), QPointF(12.8, 11.5));
            break;
        case IconClock:
            p.drawEllipse(QRectF(2.5, 2.5, 13, 13));
            p.drawLine(9, 6, 9, 9);
            p.drawLine(QPointF(9, 9), QPointF(11.5, 10.5));
            break;
        case IconDeviceConnection: { // Interlocking chain links: connect to the controller.
            p.save();
            p.translate(9.0, 9.0);
            p.rotate(-45.0);
            QPainterPath rear;
            rear.addRoundedRect(QRectF(-6.3, -2.6, 7.25, 5.2), 2.6, 2.6);
            QPainterPath front;
            front.addRoundedRect(QRectF(-0.95, -2.6, 7.25, 5.2), 2.6, 2.6);
            p.drawPath(rear);
            p.save();
            p.setCompositionMode(QPainter::CompositionMode_Clear);
            p.setPen(QPen(Qt::transparent, 3.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPath(front);
            p.restore();
            p.drawPath(front);
            p.restore();
            break;
        }
        case IconSliders: // Device configuration (separate from the application settings gear).
            p.drawLine(QPointF(3, 5), QPointF(7, 5));
            p.drawLine(QPointF(10, 5), QPointF(15, 5));
            p.drawEllipse(QPointF(8.5, 5), 1.5, 1.5);
            p.drawLine(QPointF(3, 9), QPointF(10, 9));
            p.drawLine(QPointF(13, 9), QPointF(15, 9));
            p.drawEllipse(QPointF(11.5, 9), 1.5, 1.5);
            p.drawLine(QPointF(3, 13), QPointF(5, 13));
            p.drawLine(QPointF(8, 13), QPointF(15, 13));
            p.drawEllipse(QPointF(6.5, 13), 1.5, 1.5);
            break;
        case IconFlasher: // J-Link program flasher (microcontroller chip with flash bolt).
            p.drawRoundedRect(QRectF(4.5, 4.5, 9, 9), 1.4, 1.4);
            for (qreal x : {7.0, 11.0}) {
                p.drawLine(QPointF(x, 2.0), QPointF(x, 4.5));
                p.drawLine(QPointF(x, 13.5), QPointF(x, 16.0));
            }
            for (qreal y : {7.0, 11.0}) {
                p.drawLine(QPointF(2.0, y), QPointF(4.5, y));
                p.drawLine(QPointF(13.5, y), QPointF(16.0, y));
            }
            p.drawPolyline(QPolygonF({QPointF(9.6, 6.7), QPointF(7.6, 9.6), QPointF(9.2, 9.6),
                                      QPointF(8.4, 11.4), QPointF(10.5, 8.6), QPointF(8.9, 8.6)}));
            break;
        case IconMaintenance: { // Toolbox for the maintenance workbench.
            p.drawRoundedRect(QRectF(2.4, 6.0, 13.2, 9.3), 1.6, 1.6);
            QPainterPath handle;
            handle.moveTo(6.0, 6.0);
            handle.lineTo(6.0, 4.7);
            handle.quadTo(6.0, 3.6, 7.1, 3.6);
            handle.lineTo(10.9, 3.6);
            handle.quadTo(12.0, 3.6, 12.0, 4.7);
            handle.lineTo(12.0, 6.0);
            p.drawPath(handle);
            p.drawRoundedRect(QRectF(7.35, 8.65, 3.3, 2.55), 0.75, 0.75);
            break;
        }
        case IconCanReceive: // Incoming telemetry settling into the local tray.
            p.drawLine(QPointF(9.0, 2.4), QPointF(9.0, 11.2));
            p.drawPolyline(QPolygonF({QPointF(5.7, 8.0), QPointF(9.0, 11.3), QPointF(12.3, 8.0)}));
            p.drawPolyline(QPolygonF({QPointF(3.0, 10.7), QPointF(3.0, 14.4), QPointF(15.0, 14.4),
                                      QPointF(15.0, 10.7)}));
            break;
        case IconDetectorEncoding: // Address tag and its identification mark.
            p.drawPolygon(QPolygonF({QPointF(2.3, 9.0), QPointF(6.2, 5.1), QPointF(15.6, 5.1),
                                     QPointF(15.6, 12.9), QPointF(6.2, 12.9)}));
            p.drawEllipse(QPointF(6.15, 9.0), 1.15, 1.15);
            p.drawLine(QPointF(9.6, 8.15), QPointF(13.2, 8.15));
            p.drawLine(QPointF(9.6, 10.35), QPointF(12.1, 10.35));
            break;
        case IconMenu:
            for (int y : {5, 9, 13})
                p.drawLine(QPointF(2.5, y), QPointF(15.5, y));
            break;
        case IconBack:
            p.drawLine(QPointF(2.5, 9), QPointF(15.5, 9));
            p.drawPolyline(QPolygonF({QPointF(8, 3.5), QPointF(2.5, 9), QPointF(8, 14.5)}));
            break;
        case IconTerminal:
            p.drawRoundedRect(QRectF(1.5, 3, 15, 12), 1.5, 1.5);
            p.drawPolyline(QPolygonF({QPointF(5, 6.5), QPointF(7.5, 9), QPointF(5, 11.5)}));
            p.drawLine(QPointF(9.5, 11.5), QPointF(13, 11.5));
            break;
        default: break;
    }
    return QIcon(pixmap);
}

inline bool highContrast();

struct StatusColors {
    QColor alert, warning, success, alertFill, warningFill, successFill;
};

inline StatusColors statusColors(bool dark)
{
    return {QColor(dark ? "#ff99a4" : "#a4262c"), QColor(dark ? "#ffdb75" : "#785500"),
            QColor(dark ? "#6ccb5f" : "#126319"), QColor(dark ? "#46282f" : "#fdebed"),
            QColor(dark ? "#40351d" : "#fff4ce"), QColor(dark ? "#193b24" : "#e5f4e7")};
}

inline QPixmap statusIcon(QMessageBox::Icon icon, const QPalette &pal, bool dark)
{
    QPixmap pixmap(64, 64);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);

    const bool contrast = highContrast();
    const auto sc = statusColors(dark);
    QColor fg = pal.color(QPalette::Highlight);
    QColor bg = dark ? QColor("#1a3c57") : QColor("#dcebfc");
    if (icon == QMessageBox::Warning) {
        fg = contrast ? pal.color(QPalette::WindowText) : sc.warning;
        bg = contrast ? pal.color(QPalette::Base) : sc.warningFill;
    } else if (icon == QMessageBox::Critical) {
        fg = contrast ? pal.color(QPalette::WindowText) : sc.alert;
        bg = contrast ? pal.color(QPalette::Base) : sc.alertFill;
    } else if (contrast) {
        fg = pal.color(QPalette::WindowText);
        bg = pal.color(QPalette::Base);
    }

    p.setPen(contrast ? QPen(fg, 1.5) : Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(QRectF(1, 1, 30, 30), 15, 15);

    p.setPen(QPen(fg, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    if (icon == QMessageBox::Warning) {
        QPainterPath tri;
        tri.moveTo(16.0, 7.5);
        tri.lineTo(24.5, 22.5);
        tri.lineTo(7.5, 22.5);
        tri.closeSubpath();
        p.drawPath(tri);
        p.drawLine(QPointF(16.0, 12.8), QPointF(16.0, 17.4));
        p.setPen(Qt::NoPen);
        p.setBrush(fg);
        p.drawEllipse(QPointF(16.0, 20.1), 1.2, 1.2);
    } else if (icon == QMessageBox::Critical) {
        p.drawEllipse(QRectF(7.5, 7.5, 17, 17));
        p.drawLine(QPointF(12.2, 12.2), QPointF(19.8, 19.8));
        p.drawLine(QPointF(19.8, 12.2), QPointF(12.2, 19.8));
    } else if (icon == QMessageBox::Question) {
        p.drawEllipse(QRectF(7.5, 7.5, 17, 17));
        QPainterPath qm;
        qm.moveTo(13.3, 13.0);
        qm.cubicTo(13.3, 10.7, 18.8, 10.7, 18.8, 13.4);
        qm.cubicTo(18.8, 15.2, 16.0, 15.5, 16.0, 17.5);
        p.drawPath(qm);
        p.setPen(Qt::NoPen);
        p.setBrush(fg);
        p.drawEllipse(QPointF(16.0, 20.5), 1.2, 1.2);
    } else {
        p.drawEllipse(QRectF(7.5, 7.5, 17, 17));
        p.drawLine(QPointF(16.0, 14.8), QPointF(16.0, 20.6));
        p.setPen(Qt::NoPen);
        p.setBrush(fg);
        p.drawEllipse(QPointF(16.0, 11.4), 1.2, 1.2);
    }
    return pixmap;
}

class NavigationLabels final : public QStyledItemDelegate
{
public:
    explicit NavigationLabels(QListWidget *list) : QStyledItemDelegate(list), m_list(list) {}
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::paint(painter, option, index);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const bool contrast = highContrast();
        const auto foreground = option.palette.color(contrast && selected ? QPalette::HighlightedText : QPalette::Text);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (selected) {
            const QColor marker = contrast ? foreground : option.palette.color(QPalette::Highlight);
            const qreal height = qMin(18, option.rect.height() - 8);
            if (height > 0) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(marker);
                painter->drawRoundedRect(QRectF(option.rect.left() + 3,
                                                option.rect.center().y() - height / 2.0, 3, height), 1.5, 1.5);
            }
        }
        if (option.state.testFlag(QStyle::State_HasFocus) &&
            (option.state.testFlag(QStyle::State_KeyboardFocusChange) ||
             m_list->testAttribute(Qt::WA_KeyboardFocusChange))) {
            painter->setPen(QPen(foreground, 2, Qt::SolidLine));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(option.rect.adjusted(1, 1, -2, -2), 4, 4);
        }
        painter->restore();
    }
    void initStyleOption(QStyleOptionViewItem *opt, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(opt, index);
        if (m_list->property("compact").toBool()) {
            opt->text.clear();
            opt->decorationPosition = QStyleOptionViewItem::Top;
            opt->decorationAlignment = Qt::AlignCenter;
        }
    }
private:
    QListWidget *m_list;
};

class ResizeObserver final : public QObject
{
public:
    ResizeObserver(QWidget *parent, std::function<void()> action) : QObject(parent), m_action(std::move(action))
    { parent->installEventFilter(this); }
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() == QEvent::Resize) m_action();
        return QObject::eventFilter(object, event);
    }
private:
    std::function<void()> m_action;
};

inline int choice()
{
    return LocalPreferences::themeChoice();
}

inline bool useDark(int choice)
{
#if QT_VERSION >= QT_VERSION_CHECK(6,5,0)
    if (choice == 2) return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#endif
    return choice == 1;
}

inline bool highContrast()
{
#ifdef Q_OS_WIN
    HIGHCONTRASTW settings{};
    settings.cbSize = sizeof(settings);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(settings), &settings, 0))
        return (settings.dwFlags & HCF_HIGHCONTRASTON) != 0;
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6,10,0)
    return QGuiApplication::styleHints()->accessibility()->contrastPreference() == Qt::ContrastPreference::HighContrast;
#else
    return false;
#endif
}

// Qt's Windows platform also updates the native frame when the system palette changes.
// Keep that request in step with the app choice, without ever replacing window flags.
inline void requestNativeScheme(int choice)
{
#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6,8,0)
    const auto scheme = choice == 2 || highContrast() ? Qt::ColorScheme::Unknown
        : choice == 1 ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light;
    const auto previous = qApp->property("widetempNativeScheme");
    if (!previous.isValid() || previous.toInt() != static_cast<int>(scheme)) {
        qApp->setProperty("widetempNativeScheme", static_cast<int>(scheme));
        QGuiApplication::styleHints()->setColorScheme(scheme);
    }
#else
    Q_UNUSED(choice);
#endif
}

// Always keep the real Windows caption. Toggling Qt's extended-client hints on a
// visible Windows 10 window can remove its title and buttons on a contrast change.
inline void applyNativeTitleBar(QWidget &window, bool dark)
{
#ifdef Q_OS_WIN
    const auto handle = reinterpret_cast<HWND>(window.winId());
    const bool contrast = highContrast();
    // Public DWM attributes, expressed numerically for older Windows SDKs.
    constexpr DWORD immersiveDark = 20;
    constexpr DWORD borderColor = 34;
    constexpr DWORD captionColor = 35;
    constexpr DWORD textColor = 36;
    constexpr COLORREF systemDefault = 0xffffffffUL;
    const BOOL useDark = dark && !contrast;

    const auto rgb = [](const QColor &color) {
        return RGB(color.red(), color.green(), color.blue());
    };
    const auto palette = qApp->palette();
    const COLORREF caption = contrast ? systemDefault : rgb(palette.color(QPalette::Window));
    const COLORREF text = contrast ? systemDefault : rgb(palette.color(QPalette::WindowText));
    const COLORREF border = contrast ? systemDefault : rgb(palette.color(QPalette::Mid));
    // Windows 10 may reject custom colors and then retains the native frame.
    DwmSetWindowAttribute(handle, borderColor, &border, sizeof(border));
    DwmSetWindowAttribute(handle, captionColor, &caption, sizeof(caption));
    DwmSetWindowAttribute(handle, textColor, &text, sizeof(text));
    DwmSetWindowAttribute(handle, immersiveDark, &useDark, sizeof(useDark));
    const auto previous = window.property("widetempFrameDark");
    window.setProperty("widetempFrameDark", bool(useDark));
    // On Windows 10 DWM caches the active caption even after accepting the new
    // attribute. Redraw both non-client states; do not activate/hide the window
    // or modify its flags, normal placement, active page or keyboard focus.
    if (previous.isValid() && previous.toBool() != bool(useDark) && !contrast &&
        IsWindowVisible(handle) && !IsIconic(handle) &&
        QOperatingSystemVersion::current() < QOperatingSystemVersion::Windows11) {
        const BOOL active = GetActiveWindow() == handle;
        SendMessageW(handle, WM_NCACTIVATE, !active, 0);
        SendMessageW(handle, WM_NCACTIVATE, active, 0);
    }
    RedrawWindow(handle, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
#else
    Q_UNUSED(window);
    Q_UNUSED(dark);
#endif
}

inline void applyTheme(bool dark)
{
    const bool contrast = highContrast();
    QColor bg(dark ? "#1b2027" : "#f5f7fa");
    QColor pane(dark ? "#232a33" : "#eaf0f6");
    QColor surface(dark ? "#262d37" : "#ffffff");
    QColor text(dark ? "#f1f5fb" : "#192535");
    QColor muted(dark ? "#b8c5d6" : "#536378");
    QColor border(dark ? "#394352" : "#d8e0ea");
    QColor controlBorder(dark ? "#8290a3" : "#7c8a9b");
    QColor controlBottom(dark ? "#96a5b8" : "#5f6e80");
    QColor accent(dark ? "#60cdff" : "#005fb8");
    QColor onAccent(dark ? "#102030" : "#ffffff");
    auto [alert, warning, success, alertFill, warningFill, successFill] = statusColors(dark);
    QColor field(dark ? "#2d3643" : "#ffffff"), disabled(dark ? "#9aa8ba" : "#586678");
    QColor hover(dark ? "#35414f" : "#eef4fa"), press(dark ? "#3f4d5e" : "#dce8f4");
    QColor over(dark ? "#92d9ff" : "#0059a5"), down(dark ? "#53afe5" : "#004987");
    QColor selected(dark ? "#1a3c57" : "#dcebfc"), focus(dark ? "#e0f6ff" : "#183d66");
    QColor dangerBtn(dark ? "#e0535e" : "#c42b1c");
    QColor dangerHover(dark ? "#ea6c75" : "#a62317");
    QColor dangerPress(dark ? "#c7414b" : "#8c1d13");
    QColor onDanger(dark ? "#141414" : "#ffffff");
    if (contrast) {
#ifdef Q_OS_WIN
        const auto systemColor = [](int index) {
            const auto rgb = GetSysColor(index);
            return QColor(GetRValue(rgb), GetGValue(rgb), GetBValue(rgb));
        };
        bg = pane = surface = systemColor(COLOR_WINDOW);
        text = muted = border = controlBorder = controlBottom = alert = success = warning = systemColor(COLOR_WINDOWTEXT);
        accent = systemColor(COLOR_HIGHLIGHT);
        onAccent = systemColor(COLOR_HIGHLIGHTTEXT);
#else
        bg = pane = surface = QColor(dark ? Qt::black : Qt::white);
        text = muted = border = controlBorder = controlBottom = alert = success = warning = QColor(dark ? Qt::white : Qt::black);
        accent = text;
        onAccent = surface;
#endif
        field = hover = press = selected = alertFill = warningFill = successFill = surface;
        disabled = focus = text;
        over = down = dangerBtn = dangerHover = dangerPress = accent;
        onDanger = onAccent;
    }
    QPalette palette;
    palette.setColor(QPalette::Window, bg);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Base, surface);
    palette.setColor(QPalette::AlternateBase, pane);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::Button, surface);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::ToolTipBase, surface);
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::PlaceholderText, muted);
    palette.setColor(QPalette::Highlight, accent);
    palette.setColor(QPalette::HighlightedText, onAccent);
    palette.setColor(QPalette::Mid, border);
    palette.setColor(QPalette::Link, accent);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        palette.setColor(QPalette::Disabled, role, disabled);
    setComboColors(palette, controlBorder, contrast);
    if (!contrast) {
        comboColors.surface = field;
        comboColors.hover = hover;
        comboColors.chosen = selected;
        comboColors.muted = disabled;
        comboColors.disabledBg = pane;
    }
    qApp->setPalette(palette);
    auto css = QStringLiteral(R"(
QMainWindow, QWidget#workbench, QTabWidget#workbenchPages::pane, QDialog, QStatusBar { background:%1; }
QStatusBar::item { border:0; }
QStatusBar QLabel { color:%5; padding:2px 8px; }
QToolTip { background:%3; color:%4; border:1px solid %6; padding:4px 8px; }
QProgressBar { background:%2; color:%4; border:1px solid %12; border-radius:4px; min-height:18px; }
QProgressBar[textVisible="true"] { text-align:right; margin-right:42px; }
QProgressBar::chunk { background:%7; border-radius:3px; }
QFrame#rail { background:%2; border-right:1px solid %6; }
QFrame[card="true"], QFrame[maintenanceCard="true"], QGroupBox { background:%3; border:1px solid %6; border-radius:8px; }
QGroupBox { margin-top:12px; padding:12px 8px 8px; }
QGroupBox::title { subcontrol-origin:margin; left:10px; padding:0 4px; font-weight:600; }
QScrollArea#canReadings,QWidget#canTable { background:%3; }
QScrollArea#canReadings:focus { border-bottom:2px solid %7; }
QLabel[typeRole="bodyQuiet"], QLabel[tone="muted"] { color:%5; }
QLabel[typeRole="section"] { color:%5; padding-top:4px; }
QLabel[tone="danger"] { color:%9; font-weight:600; }
QLabel[tone="ok"] { color:%10; font-weight:600; }
QLabel[tone="warning"] { color:%11; font-weight:600; }
QLabel[tone="accent"] { color:%7; font-weight:600; }
QLabel[connectionValue="true"] { padding:3px 8px; font-weight:600; }
QFrame[canGroup="true"], QFrame[formGroup="true"] { background:%1; border:0; border-radius:6px; }
QLabel[canReading="true"] { padding:2px 8px; font-weight:600; border-radius:4px; }
QLabel[canReading="true"][tone="danger"] { background:%22; color:%9; }
QLabel[canReading="true"][tone="warning"] { background:%23; color:%11; }
QLabel[canReading="true"][tone="ok"] { background:%24; color:%10; }
QLabel[detectorHeading="true"] { background:%2; color:%5; font-weight:600; padding:4px; }
QLabel[detectorRow="true"] { border-bottom:1px solid %6; }
QLabel[detectorRow="true"][alternate="true"][tone="normal"] { background:%1; }
QLabel[detectorRow="true"][tone="danger"] { background:%22; color:%9; border-bottom-color:%22; border-radius:4px; margin:2px 3px; }
QLabel[detectorRow="true"][tone="warning"] { background:%23; color:%11; border-bottom-color:%23; border-radius:4px; margin:2px 3px; }
QLabel[channelId="true"] { color:%4; background:%2; font-weight:600; }
QLabel[measurement="true"] { font-weight:600; }
QLabel[detectorRow="true"][measurement="false"][tone="normal"] { color:%5; font-weight:400; }
QLabel[canReading="true"][tone="normal"][healthy="true"] { color:%10; }
QFrame[canStatusRow="true"] { border-bottom:1px solid %6; }
QLabel#modbusUptimeState,QLabel#modbusDetectorState,QLabel#label_status,QLabel#lblSendStatus,QLabel#label_result {
    background:%2; color:%5; border-radius:10px; padding:3px 10px;
}
QLabel#modbusUptimeState[tone="ok"],QLabel#label_status[tone="ok"],QLabel#lblSendStatus[tone="ok"],QLabel#label_result[tone="ok"] {
    color:%10; background:%24;
}
QLabel#label_status[tone="warning"],QLabel#lblSendStatus[tone="warning"],QLabel#label_result[tone="warning"] {
    color:%11; background:%23;
}
QLabel#label_status[tone="danger"],QLabel#lblSendStatus[tone="danger"],QLabel#label_result[tone="danger"] {
    color:%9; background:%22;
}
QLabel[emptyHint="true"] {
    color:%5; background:%1; border:1px dashed %6; border-radius:6px; padding:10px 12px;
}
QLabel[infoBar="true"],QLabel#settingsSaveMessage,QLabel#uploadError,QLabel#canGatewayError,QLabel#terminalError,
QLabel#modbusBoardStatus[tone="danger"],QLabel#modbusBoardFaults[tone="danger"] {
    background:%25; color:%4; border:1px solid %6; border-left:3px solid %7; border-radius:4px; padding:6px 10px;
}
QLabel[infoBar="true"][tone="danger"],QLabel#settingsSaveMessage[tone="danger"],QLabel#uploadError,QLabel#canGatewayError,QLabel#terminalError,
QLabel#modbusBoardStatus[tone="danger"],QLabel#modbusBoardFaults[tone="danger"] {
    color:%9; background:%22; border-color:%22; border-left:3px solid %9;
}
QLabel[infoBar="true"][tone="warning"],QLabel#settingsSaveMessage[tone="warning"] {
    color:%11; background:%23; border-color:%23; border-left:3px solid %11;
}
QLabel[infoBar="true"][tone="ok"],QLabel#settingsSaveMessage[tone="ok"] {
    color:%10; background:%24; border-color:%24; border-left:3px solid %10;
}
QListWidget#primaryNav { background:transparent; border:0; outline:none; }
QListWidget#primaryNav::item { padding:6px 10px; border:1px solid transparent; border-radius:6px; margin:2px 0; }
QListWidget#primaryNav::item:hover { background:%16; }
QListWidget#primaryNav::item:selected { background:%3; color:%4; font-weight:600; }
QTabWidget#workbenchPages::pane { border:0; }
QTabWidget::pane { background:%3; border:1px solid %6; border-radius:5px; }
QTabBar::tab { padding:6px 12px; border:1px solid transparent; border-bottom:2px solid transparent; }
QTabBar::tab:selected { border-bottom-color:%7; font-weight:600; }
QTabBar::tab:focus { border-top-color:%7; }
QPushButton,QToolButton { background:%15; border:1px solid %12; border-bottom-color:%26; color:%4; border-radius:4px; min-height:24px; padding:3px 10px; }
QPushButton:enabled:hover,QToolButton:enabled:hover { background:%16; }
QPushButton:enabled:pressed,QToolButton:enabled:pressed { background:%17; }
QPushButton[primary="true"]:enabled { background:%7; color:%8; border-color:%7; }
QPushButton[primary="true"]:enabled:hover { background:%18; border-color:%18; }
QPushButton[primary="true"]:enabled:pressed { background:%19; border-color:%19; }
QPushButton[destructivePrimary="true"]:enabled { background:%27; color:%30; border-color:%27; font-weight:600; }
QPushButton[destructivePrimary="true"]:enabled:hover { background:%28; border-color:%28; }
QPushButton[destructivePrimary="true"]:enabled:pressed { background:%29; border-color:%29; }
QPushButton[destructivePrimary="true"]:enabled:focus { border:2px solid %20; padding:2px 9px; }
QPushButton:disabled,QToolButton:disabled { background:%2; color:%21; border-color:%6; }
QMessageBox { background:%3; }
QMessageBox QLabel#qt_msgbox_label { padding:6px 8px 6px 0; font-weight:600; }
QMessageBox QLabel#qt_msgbox_informativelabel { color:%5; padding-bottom:8px; }
QDialogButtonBox QPushButton, QMessageBox QPushButton { min-width:76px; }
QDialogButtonBox { padding-top:8px; }
QMessageBox QPushButton:default { font-weight:600; }
QDialog QListWidget { background:%3; border:1px solid %6; border-radius:6px; padding:4px; }
QDialog QListWidget::item { min-height:30px; padding:0 8px; border-radius:4px; }
QDialog QListWidget::item:hover { background:%16; }
QDialog QListWidget::item:selected { background:%25; color:%4; font-weight:600; }
QRadioButton { spacing:8px; padding:3px 6px; border:1px solid transparent; border-radius:4px; }
QRadioButton:focus { border:2px solid %7; padding:2px 5px; }
QRadioButton::indicator { width:16px; height:16px; border-radius:9px; background:%15; border:1px solid %12; }
QRadioButton::indicator:checked { width:8px; height:8px; background:%8; border:5px solid %7; }
QRadioButton::indicator:unchecked:disabled { width:16px; height:16px; background:%2; border:1px solid %12; }
QRadioButton::indicator:checked:disabled { width:8px; height:8px; background:%3; border:5px solid %21; }
QRadioButton::indicator:enabled:hover { border-color:%18; }
QPushButton[destructive="true"]:enabled { color:%9; }
QPushButton[destructive="true"]:enabled:hover { background:%22; border-color:%9; }
QPushButton[maintenanceEntry="true"] { background:transparent; border:0; border-radius:8px; padding:0; }
QPushButton[maintenanceEntry="true"]:enabled:hover { background:transparent; }
QPushButton[maintenanceEntry="true"]:enabled:pressed { background:transparent; }
QPushButton[maintenanceEntry="true"]:enabled:focus { background:transparent; border:0; padding:0; }
QLabel[maintenanceIcon] { background:transparent; border-radius:8px; }
QPushButton#settingsNav,QToolButton#navigationToggle { background:transparent; border-color:transparent; }
QPushButton#settingsNav:hover,QToolButton#navigationToggle:hover { background:%16; color:%4; }
QPushButton#settingsNav:pressed,QToolButton#navigationToggle:pressed { background:%17; }
QPushButton#settingsNav { text-align:left; }
QPushButton#settingsNav[compact="true"] { text-align:center; padding:3px; }
QPushButton#settingsNav:checked { background:%3; color:%4; font-weight:600; }
QPushButton[navigationBack="true"] { background:transparent; border:1px solid transparent; border-radius:6px; color:%5; padding:4px 8px; min-height:24px; }
QPushButton[navigationBack="true"]:enabled:hover { background:%16; color:%4; }
QPushButton[navigationBack="true"]:enabled:pressed { background:%17; color:%4; }
QPushButton[navigationBack="true"]:enabled:focus { border:1px solid transparent; color:%5; padding:4px 8px; }
QPushButton[navigationBack="true"][keyboardFocus="true"]:enabled:focus { border:2px solid %7; color:%7; background:%16; padding:3px 7px; }
QPushButton[temperaturePreset="true"]:enabled:checked { border:2px solid %7; color:%7; background:%25; font-weight:600; }
QPushButton[temperaturePreset="true"]:checked:disabled { border:2px solid %12; color:%21; background:%2; font-weight:600; }
QToolButton#navigationToggle { padding:3px; }
QPushButton:enabled:focus,QToolButton:enabled:focus { border:2px solid %7; padding:2px 9px; }
QPushButton#settingsNav:checked:enabled:focus { border:2px solid %7; padding:2px 9px; }
QPushButton#settingsNav[compact="true"]:enabled:focus,QToolButton#navigationToggle:enabled:focus { border:2px solid %7; padding:2px; }
QPushButton[primary="true"]:enabled:focus { border:2px solid %20; padding:2px 9px; }
QPushButton[primary="true"]:enabled:hover:focus { background:%18; border:2px solid %20; padding:2px 9px; }
QPushButton[primary="true"]:enabled:pressed:focus { background:%19; border:2px solid %20; padding:2px 9px; }
QFrame[numberBox="true"] { background:%15; border:1px solid %12; border-bottom-color:%26; border-radius:4px; }
QFrame[numberBox="true"][focused="true"] { border-color:%7; border-bottom:2px solid %7; }
QFrame[numberBox="true"]:disabled { background:%2; border-color:%6; }
QFrame[numberBox="true"] QLineEdit { border:0; border-radius:0; background:transparent; padding:2px 4px; min-height:0; }
QFrame[numberBox="true"] QLineEdit:focus { border:0; padding:2px 4px; }
QFrame[numberBox="true"] QPushButton { background:transparent; border:0; border-radius:0; min-height:0; padding:0; }
QFrame[numberBox="true"] QPushButton[stepRole="dec"] { border-right:1px solid %6; border-top-left-radius:3px; border-bottom-left-radius:3px; }
QFrame[numberBox="true"] QPushButton[stepRole="inc"] { border-left:1px solid %6; border-top-right-radius:3px; border-bottom-right-radius:3px; }
QFrame[numberBox="true"] QPushButton:enabled:hover { background:%16; }
QFrame[numberBox="true"] QPushButton:enabled:pressed { background:%17; }
QFrame[numberBox="true"] QPushButton:enabled:focus { border:2px solid %7; padding:0; }
QFrame[numberBox="true"] QPushButton:disabled { background:transparent; color:%21; border-color:%6; }
QLineEdit,QTextEdit,QPlainTextEdit,QDateTimeEdit { border:1px solid %12; border-bottom-color:%26; border-radius:4px; padding:4px 8px; background:%15; }
QLineEdit { min-height:22px; }
QLineEdit:enabled:hover,QTextEdit:enabled:hover,QPlainTextEdit:enabled:hover { border-color:%26; }
QLineEdit:disabled,QTextEdit:disabled,QPlainTextEdit:disabled,QSpinBox:disabled { background:%2; color:%21; border-color:%6; }
QSpinBox { border:1px solid %12; border-radius:4px; padding:4px 24px 4px 6px; background:%15; }
QAbstractSpinBox { min-height:20px; color:%4; selection-background-color:%7; selection-color:%8; }
QAbstractSpinBox QLineEdit, QComboBox QLineEdit { min-height:0; margin:0; border:0; padding:0; background:transparent; color:%4; selection-background-color:%7; selection-color:%8; }
QAbstractSpinBox QLineEdit:disabled { color:%21; }
QAbstractSpinBox::up-button { subcontrol-origin:border; subcontrol-position:top right; width:22px; border-left:1px solid %6; border-bottom:1px solid %6; border-top-right-radius:4px; background:transparent; }
QAbstractSpinBox::down-button { subcontrol-origin:border; subcontrol-position:bottom right; width:22px; border-left:1px solid %6; border-bottom-right-radius:4px; background:transparent; }
QAbstractSpinBox::up-button:hover,QAbstractSpinBox::down-button:hover { background:%2; }
QAbstractSpinBox::up-button:pressed,QAbstractSpinBox::down-button:pressed { background:%1; }
QAbstractSpinBox::up-button:disabled,QAbstractSpinBox::down-button:disabled { background:transparent; }
QAbstractSpinBox::up-arrow { image:url(:/fluent/fluent-icons/arrow-up-%14.xpm); width:10px; height:6px; }
QAbstractSpinBox::down-arrow { image:url(:/fluent/fluent-icons/arrow-%14.xpm); width:10px; height:6px; }
QAbstractSpinBox::up-arrow:hover { image:url(:/fluent/fluent-icons/arrow-up-%31.xpm); }
QAbstractSpinBox::down-arrow:hover { image:url(:/fluent/fluent-icons/arrow-%31.xpm); }
QLineEdit:focus,QSpinBox:focus,QTextEdit:focus,QPlainTextEdit:focus,QDateTimeEdit:focus,QTableView:focus { border-color:%7; }
QLineEdit:focus,QSpinBox:focus { border-bottom:2px solid %7; padding-bottom:3px; }
QLineEdit[invalid="true"],QLineEdit[invalid="true"]:focus { border:2px solid %9; padding:3px 7px; }
QCheckBox { spacing:8px; border:1px solid transparent; border-radius:4px; padding:2px; }
QCheckBox:focus { border-color:%7; }
QCheckBox::indicator { width:15px; height:15px; border-radius:3px; border:1px solid %12; background:%3; }
QCheckBox::indicator:enabled:hover { border-color:%4; }
QCheckBox::indicator:checked { border-color:%7; background:%7; image:url(:/fluent/fluent-icons/check-%13.xpm); }
QCheckBox::indicator:disabled { border-color:%6; }
QCheckBox::indicator:disabled:checked { background:%5; }
QTableView { background:%3; alternate-background-color:%1; border:1px solid %6; gridline-color:%6; selection-background-color:%7; selection-color:%8; }
QSlider:horizontal { min-height:24px; }
QSlider::groove:horizontal { background:%12; height:4px; border-radius:2px; }
QSlider::sub-page:horizontal { background:%7; border-radius:2px; }
QSlider::handle:horizontal { width:12px; margin:-7px 0; border:3px solid %15; border-radius:9px; background:%7; }
QSlider::handle:horizontal:hover { background:%18; }
QSlider::handle:horizontal:focus { border-color:%20; }
QSlider::handle:horizontal:disabled { background:%21; }
QHeaderView::section { background:%2; border:0; border-bottom:1px solid %6; padding:6px; }
QScrollBar:vertical { width:10px; background:transparent; }
QScrollBar:horizontal { height:10px; background:transparent; }
QScrollBar::handle:vertical { min-height:28px; margin:2px; border-radius:3px; background:%5; }
QScrollBar::handle:horizontal { min-width:28px; margin:2px; border-radius:3px; background:%5; }
QScrollBar::handle:hover { background:%7; }
QScrollBar::add-line,QScrollBar::sub-line { width:0; height:0; }
QScrollBar::add-page,QScrollBar::sub-page { background:transparent; }
)");
    if (contrast) css += QStringLiteral(R"(
QFrame[canGroup="true"], QFrame[formGroup="true"] { background:%1; border:1px solid %6; }
QProgressBar { border:1px solid %6; }
QProgressBar::chunk { background:%7; border-bottom:0; }
QListWidget#primaryNav::item:selected,QPushButton#settingsNav:checked,QDialog QListWidget::item:selected { background:%7; color:%8; }
QPushButton:focus:enabled,QToolButton:focus:enabled,QCheckBox:focus,QRadioButton:focus { border:2px solid %4; }
QPushButton:disabled { border-style:dashed; }
)");
    for (const auto &c : {bg, pane, surface, text, muted, border, accent, onAccent, alert, success, warning, controlBorder})
        css = css.arg(c.name());
    // Use the palette luminance to keep small glyphs readable in custom contrast themes.
    const auto glyphTone = [](const QColor &background) {
        return qGray(background.rgb()) > 130 ? QStringLiteral("ink") : QStringLiteral("paper");
    };
    const auto spinArrow = glyphTone(field);
    const auto spinArrowHover = contrast ? glyphTone(surface)
        : (text.lightness() > 128 ? QStringLiteral("accent-dark") : QStringLiteral("accent-light"));
    css = css.arg(glyphTone(accent)).arg(spinArrow);
    for (const auto &c : {field, hover, press, over, down, focus, disabled, alertFill, warningFill, successFill,
                          selected, controlBottom, dangerBtn, dangerHover, dangerPress, onDanger})
        css = css.arg(c.name());
    css = css.arg(spinArrowHover);
    qApp->setStyleSheet(css + comboStyleSheet());
}

} // namespace FluentUI
