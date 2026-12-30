// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fluentui.h"

#include <QDialog>
#include <QEasingCurve>
#include <QEvent>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QPainter>
#include <QPointer>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyle>
#include <QVariantAnimation>
#include <QWidget>

namespace FluentMotion {

inline constexpr int FastMs = 140;
inline constexpr int BaseMs = 180;
inline constexpr int ModerateMs = 220;

inline QEasingCurve easeOut()
{
    QEasingCurve curve(QEasingCurve::BezierSpline);
    curve.addCubicBezierSegment(QPointF(0.23, 1.0), QPointF(0.32, 1.0), QPointF(1.0, 1.0));
    return curve;
}

inline QEasingCurve easeInOut()
{
    QEasingCurve curve(QEasingCurve::BezierSpline);
    curve.addCubicBezierSegment(QPointF(0.77, 0.0), QPointF(0.175, 1.0), QPointF(1.0, 1.0));
    return curve;
}

inline QEasingCurve drawerEase()
{
    QEasingCurve curve(QEasingCurve::BezierSpline);
    curve.addCubicBezierSegment(QPointF(0.32, 0.72), QPointF(0.0, 1.0), QPointF(1.0, 1.0));
    return curve;
}

inline bool animationsAllowed(const QWidget *widget)
{
    return widget && widget->isVisible() && widget->style()
           && widget->style()->styleHint(QStyle::SH_Widget_Animate);
}

inline bool reducedMotion(const QWidget *widget)
{
    return !animationsAllowed(widget) || FluentUI::highContrast();
}

enum class TransitionKind { Enter, Back, Crossfade };

inline void clearOverlays(QWidget *host, const char *objectName)
{
    if (!host) return;
    const auto name = QLatin1String(objectName);
    for (auto *child : host->findChildren<QWidget *>(name, Qt::FindDirectChildrenOnly)) {
        child->hide();
        child->deleteLater();
    }
}

class CrossfadeOverlay final : public QWidget
{
public:
    CrossfadeOverlay(QWidget *parent,
                     QPixmap before,
                     const QRect &region,
                     int durationMs,
                     const QEasingCurve &curve,
                     QWidget *slidePage = nullptr)
        : QWidget(parent)
        , m_before(std::move(before))
        , m_slidePage(slidePage)
    {
        setObjectName(QStringLiteral("fluentCrossfadeOverlay"));
        if (m_slidePage)
            m_slidePage->move(12, 0);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(region.isValid() ? region : parent->rect());
        raise();
        show();

        auto *anim = new QVariantAnimation(this);
        anim->setDuration(durationMs);
        anim->setEasingCurve(curve);
        anim->setStartValue(1.0);
        anim->setEndValue(0.0);
        QPointer<CrossfadeOverlay> guard(this);
        QObject::connect(anim, &QVariantAnimation::valueChanged, this, [guard](const QVariant &v) {
            if (!guard) return;
            guard->m_opacity = v.toReal();
            if (guard->m_slidePage)
                guard->m_slidePage->move(qRound(12 * guard->m_opacity), 0);
            guard->update();
        });
        QObject::connect(anim, &QVariantAnimation::finished, this, [guard] {
            if (guard) guard->deleteLater();
        });
        anim->start(QAbstractAnimation::DeleteWhenStopped);
    }

protected:
    void hideEvent(QHideEvent *event) override
    {
        if (m_slidePage) {
            m_slidePage->move(0, 0);
            m_slidePage.clear();
        }
        QWidget::hideEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        if (m_before.isNull() || m_opacity <= 0.0) return;
        QPainter p(this);
        p.setOpacity(qBound<qreal>(0.0, m_opacity, 1.0));
        p.drawPixmap(0, 0, m_before);
    }

private:
    QPixmap m_before;
    QPointer<QWidget> m_slidePage;
    qreal m_opacity = 1.0;
};

inline QPixmap captureBeforeFade(QWidget *host)
{
    clearOverlays(host, "fluentCrossfadeOverlay");
    return reducedMotion(host) ? QPixmap() : host->grab();
}

inline void transitionStack(QStackedWidget *stack,
                            QWidget *target,
                            TransitionKind kind,
                            bool keyboardTriggered = false)
{
    if (!stack || !target || stack->currentWidget() == target) return;

    // Fade out only the old page. Keep the incoming page live so nested
    // resize handlers and asynchronous data can update throughout the slide.
    clearOverlays(stack, "fluentTransitionOverlay");
    const QPixmap before = captureBeforeFade(stack);
    stack->setCurrentWidget(target);
    if (before.isNull()) return;

    target->ensurePolished();
    stack->layout()->activate();
    const bool slide = kind == TransitionKind::Enter && !keyboardTriggered;
    const int duration = kind == TransitionKind::Crossfade ? 160 : slide ? BaseMs : FastMs;
    auto *overlay = new CrossfadeOverlay(stack, before, stack->rect(), duration, easeOut(),
                                         slide ? target : nullptr);
    overlay->setObjectName(QStringLiteral("fluentTransitionOverlay"));
}

inline void crossfadeWidget(QWidget *host, const QPixmap &before, int durationMs = BaseMs)
{
    if (!host || before.isNull() || reducedMotion(host)) return;
    clearOverlays(host, "fluentCrossfadeOverlay");
    new CrossfadeOverlay(host, before, host->rect(), durationMs, easeOut());
}

inline void animateRailToggle(QWidget *host, const QPixmap &before, const QRect &region)
{
    if (!host || before.isNull() || reducedMotion(host)) return;
    clearOverlays(host, "fluentCrossfadeOverlay");
    const QRect clamped = region.intersected(host->rect());
    if (clamped.isEmpty()) return;
    const qreal dpr = before.devicePixelRatio();
    const QRect src(qRound(clamped.x() * dpr),
                    qRound(clamped.y() * dpr),
                    qRound(clamped.width() * dpr),
                    qRound(clamped.height() * dpr));
    QPixmap slice = before.copy(src);
    slice.setDevicePixelRatio(dpr);
    new CrossfadeOverlay(host, slice, clamped, BaseMs, easeOut());
}

class BackdropShade final : public QPushButton
{
public:
    explicit BackdropShade(QWidget *parent) : QPushButton(parent)
    {
        setFocusPolicy(Qt::NoFocus);
        setFlat(true);
        setCursor(Qt::ArrowCursor);
        m_anim = new QVariantAnimation(this);
        m_anim->setDuration(BaseMs);
        m_anim->setEasingCurve(easeOut());
        connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_alpha = v.toInt();
            update();
        });
    }

    int alpha() const { return m_alpha; }

    void setAlphaImmediate(int alpha)
    {
        m_anim->stop();
        m_alpha = qBound(0, alpha, 255);
        update();
    }

    void fadeIn(int targetAlpha = 55)
    {
        m_anim->stop();
        if (!animationsAllowed(this)) {
            m_alpha = targetAlpha;
            update();
            return;
        }
        m_anim->setStartValue(m_alpha);
        m_anim->setEndValue(targetAlpha);
        m_anim->start();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (m_alpha <= 0) return;
        QPainter p(this);
        p.fillRect(rect(), QColor(0, 0, 0, m_alpha));
    }

private:
    QVariantAnimation *m_anim = nullptr;
    int m_alpha = 0;
};

class DrawerExitOverlay final : public QWidget
{
public:
    DrawerExitOverlay(QWidget *parent, QPixmap railSnap, int startX, int startAlpha)
        : QWidget(parent)
        , m_railSnap(std::move(railSnap))
        , m_startX(startX)
        , m_startAlpha(startAlpha)
    {
        setObjectName(QStringLiteral("fluentDrawerExitOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(parent->rect());
        raise();
        show();

        auto *anim = new QVariantAnimation(this);
        anim->setDuration(160);
        anim->setEasingCurve(drawerEase());
        anim->setStartValue(0.0);
        anim->setEndValue(1.0);
        QPointer<DrawerExitOverlay> guard(this);
        QObject::connect(anim, &QVariantAnimation::valueChanged, this, [guard](const QVariant &v) {
            if (!guard) return;
            guard->m_progress = v.toReal();
            guard->update();
        });
        QObject::connect(anim, &QVariantAnimation::finished, this, [guard] {
            if (guard) guard->deleteLater();
        });
        anim->start(QAbstractAnimation::DeleteWhenStopped);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const qreal t = qBound<qreal>(0.0, m_progress, 1.0);
        const int alpha = qRound(m_startAlpha * (1.0 - t));
        if (alpha > 0)
            p.fillRect(rect(), QColor(0, 0, 0, alpha));
        if (!m_railSnap.isNull()) {
            const qreal dx = m_startX * (1.0 - t) - m_railSnap.deviceIndependentSize().width() * t;
            p.setOpacity(1.0 - t * 0.25);
            p.drawPixmap(QPointF(dx, 0.0), m_railSnap);
        }
    }

private:
    QPixmap m_railSnap;
    int m_startX = 0;
    int m_startAlpha = 55;
    qreal m_progress = 0.0;
};

inline void stopDrawerOpen(QWidget *rail)
{
    if (!rail) return;
    for (auto *existing : rail->findChildren<QVariantAnimation *>(QStringLiteral("fluentDrawerAnim"), Qt::FindDirectChildrenOnly)) {
        existing->stop();
        existing->deleteLater();
    }
    rail->move(0, 0);
}

inline void animateDrawerOpen(QWidget *rail)
{
    stopDrawerOpen(rail);
    if (reducedMotion(rail)) return;
    clearOverlays(rail->parentWidget(), "fluentDrawerExitOverlay");
    const int startX = -rail->width();
    rail->move(startX, 0);
    auto *anim = new QVariantAnimation(rail);
    anim->setObjectName(QStringLiteral("fluentDrawerAnim"));
    anim->setDuration(ModerateMs);
    anim->setEasingCurve(drawerEase());
    anim->setStartValue(startX);
    anim->setEndValue(0);
    QPointer<QWidget> guard(rail);
    QObject::connect(anim, &QVariantAnimation::valueChanged, rail, [guard](const QVariant &v) {
        if (guard) guard->move(v.toInt(), 0);
    });
    QObject::connect(anim, &QVariantAnimation::finished, rail, [guard] {
        if (guard) guard->move(0, 0);
    });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

inline void animateDrawerClose(QWidget *host, const QPixmap &railSnap, int startX, int startAlpha)
{
    if (!host || reducedMotion(host)) return;
    clearOverlays(host, "fluentDrawerExitOverlay");
    new DrawerExitOverlay(host, railSnap, startX, startAlpha);
}

inline void animateCollapsible(QWidget *panel, bool expand, bool immediate = false)
{
    if (!panel) return;
    if (auto *oldH = panel->findChild<QVariantAnimation *>(QStringLiteral("fluentAccordionH"), Qt::FindDirectChildrenOnly)) {
        oldH->stop();
        oldH->deleteLater();
    }
    if (auto *oldO = panel->findChild<QPropertyAnimation *>(QStringLiteral("fluentAccordionO"), Qt::FindDirectChildrenOnly)) {
        oldO->stop();
        oldO->deleteLater();
    }
    if (immediate || !animationsAllowed(panel->parentWidget() ? panel->parentWidget() : panel)) {
        panel->setGraphicsEffect(nullptr);
        panel->setMaximumHeight(QWIDGETSIZE_MAX);
        panel->setVisible(expand);
        return;
    }
    if (FluentUI::highContrast()) {
        panel->setGraphicsEffect(nullptr);
        panel->setMaximumHeight(QWIDGETSIZE_MAX);
        panel->setVisible(expand);
        return;
    }

    QPointer<QWidget> guard(panel);
    if (expand) {
        const int startH = panel->isVisible() ? qMax(0, panel->height()) : 0;
        panel->setMaximumHeight(QWIDGETSIZE_MAX);
        panel->setVisible(true);
        const int targetH = qMax(1, panel->sizeHint().height());
        panel->setMaximumHeight(startH);

        auto *hAnim = new QVariantAnimation(panel);
        hAnim->setObjectName(QStringLiteral("fluentAccordionH"));
        hAnim->setDuration(200);
        hAnim->setEasingCurve(easeOut());
        hAnim->setStartValue(startH);
        hAnim->setEndValue(targetH);
        QObject::connect(hAnim, &QVariantAnimation::valueChanged, panel, [guard](const QVariant &v) {
            if (guard) guard->setMaximumHeight(v.toInt());
        });
        QObject::connect(hAnim, &QVariantAnimation::finished, panel, [guard] {
            if (!guard) return;
            guard->setMaximumHeight(QWIDGETSIZE_MAX);
            guard->updateGeometry();
        });
        hAnim->start(QAbstractAnimation::DeleteWhenStopped);

        auto *effect = qobject_cast<QGraphicsOpacityEffect *>(panel->graphicsEffect());
        if (!effect) {
            effect = new QGraphicsOpacityEffect(panel);
            panel->setGraphicsEffect(effect);
        }
        effect->setOpacity(startH > 0 ? effect->opacity() : 0.0);
        auto *oAnim = new QPropertyAnimation(effect, "opacity", panel);
        oAnim->setObjectName(QStringLiteral("fluentAccordionO"));
        oAnim->setDuration(150);
        oAnim->setEasingCurve(easeOut());
        oAnim->setStartValue(effect->opacity());
        oAnim->setEndValue(1.0);
        QObject::connect(oAnim, &QPropertyAnimation::finished, panel, [guard] {
            if (guard) guard->setGraphicsEffect(nullptr);
        });
        oAnim->start(QAbstractAnimation::DeleteWhenStopped);
    } else {
        if (!panel->isVisible()) {
            panel->setGraphicsEffect(nullptr);
            panel->setMaximumHeight(QWIDGETSIZE_MAX);
            return;
        }
        const int startH = qMax(0, panel->height());
        auto *hAnim = new QVariantAnimation(panel);
        hAnim->setObjectName(QStringLiteral("fluentAccordionH"));
        hAnim->setDuration(160);
        hAnim->setEasingCurve(easeOut());
        hAnim->setStartValue(startH);
        hAnim->setEndValue(0);
        QObject::connect(hAnim, &QVariantAnimation::valueChanged, panel, [guard](const QVariant &v) {
            if (guard) guard->setMaximumHeight(v.toInt());
        });
        QObject::connect(hAnim, &QVariantAnimation::finished, panel, [guard] {
            if (!guard) return;
            guard->hide();
            guard->setMaximumHeight(QWIDGETSIZE_MAX);
            guard->setGraphicsEffect(nullptr);
            guard->updateGeometry();
        });
        hAnim->start(QAbstractAnimation::DeleteWhenStopped);
    }
}

class ModalMotionFilter final : public QObject
{
public:
    explicit ModalMotionFilter(QDialog *dialog) : QObject(dialog), m_dialog(dialog)
    {
        dialog->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_dialog && event->type() == QEvent::Show && !m_played) {
            m_played = true;
            if (reducedMotion(m_dialog))
                return QObject::eventFilter(watched, event);
            if (QGuiApplication::platformName() == QLatin1String("offscreen"))
                return QObject::eventFilter(watched, event);
            m_dialog->setWindowOpacity(0.01);
            auto *opacity = new QPropertyAnimation(m_dialog, "windowOpacity", m_dialog);
            opacity->setDuration(200);
            opacity->setEasingCurve(easeOut());
            opacity->setStartValue(0.01);
            opacity->setEndValue(1.0);
            opacity->start(QAbstractAnimation::DeleteWhenStopped);
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QPointer<QDialog> m_dialog;
    bool m_played = false;
};

inline void attachModalMotion(QDialog *dialog)
{
    if (!dialog || dialog->property("fluentModalMotionAttached").toBool())
        return;
    dialog->setProperty("fluentModalMotionAttached", true);
    new ModalMotionFilter(dialog);
}

} // namespace FluentMotion
