// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QApplication>
#include <QAbstractItemView>
#include <QComboBox>
#include <QHelpEvent>
#include <QPainter>
#include <QPainterPath>
#include <cmath>
#include <QPointer>
#include <QStyledItemDelegate>
#include <QToolTip>
#include <QWheelEvent>

namespace FluentUI {

struct ComboColors
{
    QColor surface, ink, muted, hover, chosen, accent, focus, edge, divider;
    // On Windows high contrast these are the real system roles. Ordinary hover
    // must not swap the foreground to HighlightedText.
    QColor hoverInk;
    // Dedicated disabled background so high-contrast Highlight is never reused behind WindowText.
    QColor disabledBg;
    bool highContrast = false;
};

inline ComboColors comboColors;
inline void setComboColors(const QPalette &palette, const QColor &controlBorder, bool highContrast)
{
    ComboColors colors{palette.color(QPalette::Base), palette.color(QPalette::Text),
        palette.color(QPalette::PlaceholderText), palette.color(QPalette::AlternateBase),
        palette.color(QPalette::Window), palette.color(QPalette::Highlight),
        palette.color(QPalette::Highlight), controlBorder, palette.color(QPalette::Mid),
        palette.color(QPalette::Text),
        highContrast ? palette.color(QPalette::Base) : palette.color(QPalette::AlternateBase),
        highContrast};
    if (highContrast) {
        colors.hover = colors.chosen = palette.color(QPalette::Highlight);
        colors.hoverInk = palette.color(QPalette::HighlightedText);
        colors.disabledBg = palette.color(QPalette::Base);
    }
    comboColors = colors;
}

inline QString comboStyleSheet()
{
    const auto &c = comboColors;
    // In a custom Windows contrast theme, take whichever bundled outline has
    // sufficient contrast against the actual surface, not the dark-mode flag.
    const auto arrowTone = [](const QColor &bg) {
        const auto linear = [](double v) {
            return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
        };
        const double y = .2126 * linear(bg.redF()) + .7152 * linear(bg.greenF())
                       + .0722 * linear(bg.blueF());
        return y > .21 ? QStringLiteral("ink") : QStringLiteral("paper");
    };
    const auto neutralArrow = c.ink.lightness() > 128 ? QStringLiteral("paper")
                                                      : QStringLiteral("ink");
    const auto accentArrow = c.ink.lightness() > 128 ? QStringLiteral("accent-dark")
                                                     : QStringLiteral("accent-light");
    const auto restArrow = c.highContrast ? arrowTone(c.surface) : neutralArrow;
    const auto hoverArrow = c.highContrast ? arrowTone(c.hover) : accentArrow;
    QString css = QStringLiteral(R"(
QComboBox { color:%1; padding:4px 28px 4px 8px; border:1px solid %2; border-radius:4px; background:%3; min-height:22px; }
QComboBox:enabled:hover { background:%4; color:%5; }
QComboBox:enabled:on,QComboBox:enabled:focus { border:2px solid %6; padding:3px 27px 3px 7px; }
QComboBox:disabled { color:%9; background:%11; border-color:%10; }
QComboBox::drop-down { subcontrol-origin:padding; subcontrol-position:top right; width:26px; border:0; background:transparent; }
QComboBox::down-arrow { image:url(:/fluent/fluent-icons/arrow-%7.xpm); width:12px; height:8px; }
QComboBox::down-arrow:on { image:url(:/fluent/fluent-icons/arrow-up-%8.xpm); }
QComboBox[fluentComboHover="true"]::down-arrow { image:url(:/fluent/fluent-icons/arrow-%8.xpm); }
QComboBox[fluentComboHover="true"]::down-arrow:on { image:url(:/fluent/fluent-icons/arrow-up-%8.xpm); }
QComboBox QAbstractItemView { color:%1; background:%3; border:1px solid %10; border-radius:8px; padding:3px; outline:0; }
)").arg(c.ink.name(), c.edge.name(), c.surface.name(), c.hover.name(), c.hoverInk.name(),
        c.focus.name(), restArrow, hoverArrow, c.muted.name()).arg(c.divider.name(), c.disabledBg.name());
    if (c.highContrast)
        css += QStringLiteral("QComboBox:disabled { border-style:dashed; }\n");
    return css;
}

class ComboPopupItems final : public QStyledItemDelegate
{
public:
    ComboPopupItems(QComboBox *owner, QAbstractItemView *popup)
        : QStyledItemDelegate(popup), m_owner(owner), m_popup(popup)
    {
        owner->installEventFilter(this);
        popup->installEventFilter(this);
        popup->viewport()->installEventFilter(this);
        connect(owner, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            if (m_popup)
                m_popup->viewport()->update();
        });
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        const auto &c = comboColors;
        const bool committed = m_owner &&
            index == m_owner->model()->index(m_owner->currentIndex(), m_owner->modelColumn(),
                                             m_owner->rootModelIndex());
        const bool available = opt.state.testFlag(QStyle::State_Enabled);
        const bool current = m_popup && m_popup->currentIndex() == index;
        const bool keyboard = available && m_keyboard && current;
        const bool hovered = available && !m_keyboard &&
            (opt.state.testFlag(QStyle::State_MouseOver) || (m_pointing && current));
        const bool active = keyboard || hovered;
        const QColor background = active ? c.hover : committed ? c.chosen : c.surface;
        const QColor foreground = c.highContrast && (active || committed) ? c.hoverInk
                                  : available ? c.ink : c.muted;

        const QRect row = opt.rect.adjusted(2, 1, -2, -1);
        painter->save();
        painter->setClipRect(opt.rect, Qt::IntersectClip);
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(background);
        painter->drawRoundedRect(row, 5, 5);
        if (keyboard) {
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(c.highContrast ? c.hoverInk : c.focus, 2));
            painter->drawRoundedRect(row.adjusted(1, 1, -1, -1), 5, 5);
        }

        QFont font = opt.font;
        if (committed)
            font.setWeight(QFont::DemiBold);
        painter->setFont(font);
        painter->setPen(foreground);
        const QRect label = QStyle::visualRect(opt.direction, row, row.adjusted(9, 0, -31, 0));
        painter->drawText(label, QStyle::visualAlignment(opt.direction, Qt::AlignLeft | Qt::AlignVCenter),
            QFontMetrics(font).elidedText(opt.text, Qt::ElideRight, label.width()));
        if (committed) {
            const QRect mark = QStyle::visualRect(opt.direction, row,
                QRect(row.right() - 22, row.center().y() - 8, 16, 16));
            painter->setPen(QPen(c.highContrast ? c.hoverInk : c.accent, 1.7,
                                 Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPainterPath tick;
            const QPointF origin = mark.topLeft();
            tick.moveTo(origin + QPointF(3, 8));
            tick.lineTo(origin + QPointF(6.5, 11.5));
            tick.lineTo(origin + QPointF(13, 5));
            painter->drawPath(tick);
        }
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QSize regular = QStyledItemDelegate::sizeHint(option, index);
        // The popup stays as wide as its combo. Long options are elided with
        // a full-text tooltip rather than adding a horizontal scrollbar.
        const int width = m_owner ? qMax(1, m_owner->width() - 12) : regular.width() + 33;
        return QSize(qMin(width, regular.width() + 33), qMax(38, regular.height() + 12));
    }

    bool helpEvent(QHelpEvent *event, QAbstractItemView *view, const QStyleOptionViewItem &option,
                   const QModelIndex &index) override
    {
        if (event && event->type() == QEvent::ToolTip && index.isValid()
            && index.data(Qt::ToolTipRole).toString().isEmpty()) {
            const QString label = index.data(Qt::DisplayRole).toString();
            QFont font = option.font;
            font.setWeight(QFont::DemiBold);
            if (QFontMetrics(font).horizontalAdvance(label) > option.rect.width() - 44) {
                QToolTip::showText(event->globalPos(),
                    QStringLiteral("<qt>%1</qt>").arg(label.toHtmlEscaped()), view, option.rect);
                return true;
            }
        }
        return QStyledItemDelegate::helpEvent(event, view, option, index);
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        const bool showing = m_popup && m_popup->isVisible();
        // Qt's :hover on a subcontrol is true only when that subcontrol
        // itself is under the pointer. Update the dynamic property on enter/leave
        // so both normal (neutral -> accent) and high-contrast arrows follow their parent.
        if (m_owner && object == m_owner.data()
            && (event->type() == QEvent::Enter || event->type() == QEvent::Leave)) {
            const bool hovered = event->type() == QEvent::Enter && m_owner->isEnabled();
            if (m_owner->property("fluentComboHover").toBool() != hovered) {
                m_owner->setProperty("fluentComboHover", hovered);
                m_owner->style()->unpolish(m_owner);
                m_owner->style()->polish(m_owner);
                m_owner->update();
            }
        }
        switch (event->type()) {
        case QEvent::ToolTip:
            if (m_owner && object == m_owner.data() && !m_owner->isEditable()
                && m_owner->toolTip().isEmpty()) {
                QStyleOptionComboBox option;
                option.initFrom(m_owner);
                option.frame = m_owner->hasFrame();
                option.currentIcon = m_owner->itemIcon(m_owner->currentIndex());
                const QRect field = m_owner->style()->subControlRect(QStyle::CC_ComboBox, &option,
                    QStyle::SC_ComboBoxEditField, m_owner);
                const int iconWidth = option.currentIcon.isNull() ? 0 : m_owner->iconSize().width() + 6;
                const QString label = m_owner->currentText();
                if (m_owner->fontMetrics().horizontalAdvance(label) > field.width() - iconWidth) {
                    const auto *help = static_cast<QHelpEvent *>(event);
                    QToolTip::showText(help->globalPos(),
                        QStringLiteral("<qt>%1</qt>").arg(label.toHtmlEscaped()), m_owner);
                    return true;
                }
            }
            return false;
        case QEvent::KeyPress:
            m_keyboard = true;
            m_pointing = false;
            break;
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
            m_keyboard = false;
            m_pointing = showing && object != m_owner.data();
            break;
        case QEvent::Leave:
            if (m_popup && object == m_popup->viewport())
                m_pointing = false;
            break;
        default:
            return false;
        }
        if (showing)
            m_popup->viewport()->update();
        // Do not retire keyboard and mouse events from the native widget.
        return false;
    }

private:
    QPointer<QComboBox> m_owner;
    QPointer<QAbstractItemView> m_popup;
    bool m_keyboard = false;
    bool m_pointing = false;
};

class ClosedComboWheel final : public QObject
{
public:
    explicit ClosedComboWheel(QComboBox *combo) : QObject(combo), m_combo(combo) {}

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object != m_combo || event->type() != QEvent::Wheel || m_forwarding)
            return QObject::eventFilter(object, event);
        if (m_combo->view()->isVisible())
            return false;
        // Returning true from an event filter stops QApplication::notify from
        // propagating the wheel event, so forward it manually to ancestors
        // while still blocking the closed combo from changing its value.
        auto *wheel = static_cast<QWheelEvent *>(event);
        bool accepted = false;
        m_forwarding = true;
        for (QWidget *target = m_combo->parentWidget(); target; target = target->parentWidget()) {
            QWheelEvent forwarded(
                m_combo->mapTo(target, wheel->position()),
                wheel->globalPosition(),
                wheel->pixelDelta(),
                wheel->angleDelta(),
                wheel->buttons(),
                wheel->modifiers(),
                wheel->phase(),
                wheel->inverted(),
                wheel->source());
            forwarded.ignore();
            QCoreApplication::sendEvent(target, &forwarded);
            if (forwarded.isAccepted()) {
                accepted = true;
                break;
            }
            if (target->isWindow())
                break;
        }
        m_forwarding = false;
        event->setAccepted(accepted);
        return true;
    }

private:
    QComboBox *m_combo;
    bool m_forwarding = false;
};

inline void installComboPopup(QComboBox &combo)
{
    auto *view = combo.view();
    if (!dynamic_cast<ComboPopupItems *>(view->itemDelegate())) {
        view->setMouseTracking(true);
        view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        combo.setItemDelegate(new ComboPopupItems(&combo, view));
    }
    if (!combo.property("fluentClosedWheelInstalled").toBool()) {
        combo.setProperty("fluentClosedWheelInstalled", true);
        combo.installEventFilter(new ClosedComboWheel(&combo));
    }
}

} // namespace FluentUI
