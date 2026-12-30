// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fluentmotion.h"
#include "fluentui.h"
#include <QEnterEvent>
#include <QFocusEvent>
#include <QGridLayout>
#include <QMouseEvent>
#include <QVariantAnimation>

namespace WorkbenchUi {

inline QColor lerpColor(const QColor &a, const QColor &b, qreal t)
{
    const qreal k = qBound<qreal>(0.0, t, 1.0);
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * k,
                            a.greenF() + (b.greenF() - a.greenF()) * k,
                            a.blueF() + (b.blueF() - a.blueF()) * k,
                            a.alphaF() + (b.alphaF() - a.alphaF()) * k);
}

// clicked() runs inside the release event, after Qt has cleared mouseButtons().
class NavigationButton : public QPushButton
{
public:
    using QPushButton::QPushButton;
    bool keyboardActivation() const { return m_keyboardActivation; }

    void focusFromNavigation(bool keyboard)
    {
        setFocus(keyboard ? Qt::TabFocusReason : Qt::OtherFocusReason);
        // QStackedWidget can already have assigned focus during the switch.
        // In that case setFocus() alone won't send another FocusIn event.
        setKeyboardFocus(keyboard);
    }

protected:
    bool m_keyboardFocus = false;
    virtual void keyboardFocusChanged() { update(); }

    void focusInEvent(QFocusEvent *event) override
    {
        QPushButton::focusInEvent(event);
        const auto reason = event->reason();
        setKeyboardFocus(reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason
                         || reason == Qt::ShortcutFocusReason);
    }

    void focusOutEvent(QFocusEvent *event) override
    {
        QPushButton::focusOutEvent(event);
        setKeyboardFocus(false);
    }

    bool event(QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::KeyPress:
        case QEvent::KeyRelease:
        case QEvent::Shortcut:
            m_keyboardActivation = true;
            break;
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
            m_keyboardActivation = false;
            break;
        default:
            break;
        }
        return QPushButton::event(event);
    }

private:
    void setKeyboardFocus(bool keyboard)
    {
        m_keyboardFocus = keyboard;
        keyboardFocusChanged();
    }

    bool m_keyboardActivation = false;
};

class BackButton final : public NavigationButton
{
public:
    explicit BackButton(const QString &text, QWidget *parent = nullptr) : NavigationButton(text, parent)
    {
        setProperty("navigationBack", true);
        setIconSize(QSize(15, 15));
        syncIcon();
    }

    void syncIcon()
    {
        const auto pal = qApp->palette();
        const bool contrast = FluentUI::highContrast();
        QColor ink = contrast ? pal.color(QPalette::WindowText)
                   : (m_keyboardFocus && hasFocus()) ? pal.color(QPalette::Highlight)
                   : (m_hovered || m_pressed) ? pal.color(QPalette::WindowText)
                   : pal.color(QPalette::PlaceholderText);
        if (!isEnabled())
            ink = pal.color(QPalette::Disabled, QPalette::ButtonText);
        setIcon(FluentUI::pageIcon(FluentUI::IconBack, ink));
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        m_hovered = true;
        QPushButton::enterEvent(event);
        syncIcon();
    }
    void leaveEvent(QEvent *event) override
    {
        m_hovered = false;
        m_pressed = false;
        QPushButton::leaveEvent(event);
        syncIcon();
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        m_pressed = true;
        QPushButton::mousePressEvent(event);
        syncIcon();
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        m_pressed = false;
        QPushButton::mouseReleaseEvent(event);
        syncIcon();
    }
    void keyboardFocusChanged() override
    {
        setProperty("keyboardFocus", m_keyboardFocus);
        style()->unpolish(this);
        style()->polish(this);
        syncIcon();
    }
    void changeEvent(QEvent *event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::PaletteChange
            || event->type() == QEvent::StyleChange
            || event->type() == QEvent::EnabledChange)
            syncIcon();
    }

private:
    bool m_hovered = false;
    bool m_pressed = false;
};

class ToolEntry final : public NavigationButton
{
public:
    explicit ToolEntry(QWidget *parent) : NavigationButton(parent)
    {
        setProperty("maintenanceEntry", true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

        m_hoverAnim.setDuration(150);
        m_hoverAnim.setEasingCurve(FluentMotion::easeOut());
        connect(&m_hoverAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_hover = v.toReal();
            refreshIconPixmap();
            update();
        });

        m_pressAnim.setDuration(120);
        m_pressAnim.setEasingCurve(FluentMotion::easeOut());
        connect(&m_pressAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_press = v.toReal();
            update();
        });
    }

    void setIconBadge(QLabel *icon, int iconId)
    {
        m_iconLabel = icon;
        m_iconId = iconId;
        refreshIconPixmap();
    }

    void refreshIconPixmap()
    {
        if (!m_iconLabel || m_iconId < 0) return;
        const auto pal = qApp->palette();
        const QColor ink = lerpColor(pal.color(QPalette::WindowText), pal.color(QPalette::Highlight),
                                     FluentUI::highContrast() ? 0.0 : m_hover);
        m_iconLabel->setPixmap(FluentUI::pageIcon(m_iconId, ink)
                                   .pixmap(QSize(24, 24), devicePixelRatioF()));
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        QPushButton::enterEvent(event);
        retarget(m_hoverAnim, m_hover, 1.0, 150);
    }
    void leaveEvent(QEvent *event) override
    {
        QPushButton::leaveEvent(event);
        retarget(m_hoverAnim, m_hover, 0.0, 150);
        retarget(m_pressAnim, m_press, 0.0, 120);
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        QPushButton::mousePressEvent(event);
        if (isEnabled() && event->button() == Qt::LeftButton)
            retarget(m_pressAnim, m_press, 1.0, 120);
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        QPushButton::mouseReleaseEvent(event);
        retarget(m_pressAnim, m_press, 0.0, 120);
    }
    void changeEvent(QEvent *event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
            refreshIconPixmap();
            update();
        }
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto pal = qApp->palette();
        const bool contrast = FluentUI::highContrast();
        const bool reduced = FluentMotion::reducedMotion(this);
        const bool dark = qGray(pal.color(QPalette::Base).rgb()) < 128;

        const qreal t = qBound<qreal>(0.0, m_hover, 1.0);
        const qreal pr = reduced ? 0.0 : qBound<qreal>(0.0, m_press, 1.0);

        const QColor surface = pal.color(QPalette::Base);
        const QColor pane = pal.color(QPalette::AlternateBase);
        const QColor border = pal.color(QPalette::Mid);
        const QColor accent = pal.color(QPalette::Highlight);
        const QColor muted = pal.color(QPalette::PlaceholderText);
        const QColor selected = contrast ? surface : QColor(dark ? "#1a3c57" : "#dcebfc");
        const QColor hoverFill = contrast ? surface : QColor(dark ? "#2c3542" : "#f7fafd");
        const QColor pressFill = contrast ? surface : QColor(dark ? "#35414f" : "#eaf1f8");

        QColor bg = lerpColor(surface, hoverFill, t);
        if (m_press > 0.0)
            bg = lerpColor(bg, pressFill, m_press);

        const bool focused = m_keyboardFocus && hasFocus();
        const qreal inset = 0.5 + pr;
        const QRectF cardRect = QRectF(rect()).adjusted(inset, inset, -inset, -inset);
        const QColor borderColor = focused ? accent
                                 : contrast ? pal.color(QPalette::WindowText)
                                 : lerpColor(border, accent, t * 0.75);
        p.setPen(QPen(borderColor, focused ? 2.0 : 1.0));
        p.setBrush(bg);
        p.drawRoundedRect(cardRect, 8.0, 8.0);

        if (m_iconLabel && m_iconLabel->isVisible()) {
            const QRectF iconRect(m_iconLabel->mapTo(this, QPoint(0, 0)), m_iconLabel->size());
            const QColor badgeBg = lerpColor(pane, selected, contrast ? 0.0 : t);
            const QColor badgeBorder = contrast ? pal.color(QPalette::WindowText)
                                     : lerpColor(border, accent, t * 0.45);
            p.setPen(QPen(badgeBorder, contrast ? 1.0 : 0.75));
            p.setBrush(badgeBg);
            p.drawRoundedRect(iconRect.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
        }

        p.save();
        p.translate(width() - 25.0 + (reduced ? 0.0 : 3.0 * t), height() / 2.0);
        const QColor chevron = contrast ? pal.color(QPalette::WindowText)
                                        : lerpColor(muted, accent, t);
        p.setPen(QPen(chevron, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF({{-2, -4}, {2, 0}, {-2, 4}}));
        p.restore();
    }

private:
    void retarget(QVariantAnimation &anim, qreal &current, qreal target, int durationMs)
    {
        if (FluentMotion::reducedMotion(this)) {
            anim.stop();
            current = target;
            refreshIconPixmap();
            update();
            return;
        }
        anim.stop();
        anim.setDuration(durationMs);
        anim.setStartValue(current);
        anim.setEndValue(target);
        anim.start();
    }

    QVariantAnimation m_hoverAnim;
    QVariantAnimation m_pressAnim;
    qreal m_hover = 0.0;
    qreal m_press = 0.0;
    QLabel *m_iconLabel = nullptr;
    int m_iconId = -1;
};

class ToolGrid final : public QWidget
{
public:
    explicit ToolGrid(QWidget *parent) : QWidget(parent), m_grid(new QGridLayout(this))
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
        m_grid->setContentsMargins(0, 0, 0, 0);
        m_grid->setSpacing(12);
    }
    void append(ToolEntry *button)
    {
        m_grid->addWidget(button, m_buttons.size(), 0);
        m_buttons.append(button);
    }
protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        const int columns = width() >= qMax(700, fontMetrics().height() * 24 + 240) ? 2 : 1;
        if (columns == m_columns) return;
        m_columns = columns;
        for (auto *button : m_buttons) m_grid->removeWidget(button);
        for (int row = 0; row < m_grid->rowCount(); ++row)
            m_grid->setRowMinimumHeight(row, 0);
        for (int i = 0; i < m_buttons.size(); ++i) {
            auto *button = m_buttons[i];
            const int h = qMax(columns == 1 ? 80 : 108, 3 * fontMetrics().height() + 24);
            m_grid->setRowMinimumHeight(i / columns, h);
            m_grid->addWidget(button, i / columns, i % columns);
        }
    }
private:
    QGridLayout *m_grid;
    QList<ToolEntry *> m_buttons;
    int m_columns = 0;
};

} // namespace WorkbenchUi
