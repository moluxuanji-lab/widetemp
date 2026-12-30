// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fluentui.h"
#include <QGridLayout>
#include <QVariantAnimation>

namespace WorkbenchUi {

// An illustration of the controller and the bus, kept out of the text column.
// All edges and terminals use logical coordinates so they remain sharp on HiDPI.
class EquipmentArt final : public QWidget
{
public:
    EquipmentArt(bool bus, QWidget *parent) : QWidget(parent), m_bus(bus)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFixedSize(304, 124);
    }
protected:
    void paintEvent(QPaintEvent *) override
    {
        if (FluentUI::highContrast()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor accent = palette().highlight().color();
        const QColor paper = palette().base().color();
        const auto tint = [accent, paper](qreal amount) {
            return QColor::fromRgbF(paper.redF()+(accent.redF()-paper.redF())*amount,
                                    paper.greenF()+(accent.greenF()-paper.greenF())*amount,
                                    paper.blueF()+(accent.blueF()-paper.blueF())*amount);
        };
        const auto line = [&](qreal amount, qreal weight = 1.2) {
            p.setPen(QPen(tint(amount), weight, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        };
        p.setPen(Qt::NoPen);
        p.setBrush(tint(.19));
        for (int y = 14; y < 120; y += 16)
            for (int x = 16; x < 300; x += 16)
                p.drawEllipse(QPointF(x, y), 1, 1);
        line(.4);
        p.setBrush(paper);
        for (int i = 0; i < 3; ++i) {
            const int y = 52 + 10*i;
            const int start = 14 + 20*i;
            p.drawPolyline(QPolygon({{start,y+24},{66+i*12,y+24},{90+i*12,y},{144,y}}));
            p.drawEllipse(QPoint(start,y+24),3,3);
            p.drawPolyline(QPolygon({{212,y},{234+i*12,y},{258+i*12,y-24},{282+i*8,y-24}}));
            p.drawEllipse(QPoint(282+i*8,y-24),3,3);
        }
        // Isometric enclosure, raised top, ventilation slots and connector strip.
        const auto module = [&](int x, int y, int w, int h) {
            p.save();
            p.translate(x,y);
            const int d = 26;
            line(.8);
            p.setBrush(tint(.19));
            p.drawPolygon(QPolygon({{0,0},{d,-d},{w+d,-d},{w,0}}));
            p.setBrush(tint(.45));
            p.drawPolygon(QPolygon({{w,0},{w+d,-d},{w+d,h-d},{w,h}}));
            p.setBrush(paper);
            p.drawRoundedRect(QRect(0,0,w,h),3,3);
            line(.64);
            for (int i = 0; i < 5; ++i)
                p.drawLine(w-30+i*5,-6,w-16+i*5,-20);
            p.setPen(Qt::NoPen);
            p.setBrush(accent);
            p.drawRoundedRect(QRect(8,8,w-16,9),2,2);
            p.setBrush(tint(.33));
            for (int dx = 9; dx < w-10; dx += 8)
                p.drawRoundedRect(QRect(dx,h-16,5,8),1,1);
            if (h > 48) {
                p.setBrush(tint(.78));
                p.drawRoundedRect(QRect(9,25,26,14),2,2);
                for (int dx = w-15; dx > w-46; dx -= 10)
                    p.drawEllipse(QPoint(dx,31),2,2);
            }
            p.restore();
        };
        if (m_bus) {
            module(93,52,58,44);
            module(169,52,58,44);
        } else {
            module(110,44,108,64);
        }
    }
private:
    bool m_bus;
};

class ToolEntry final : public QPushButton
{
public:
    explicit ToolEntry(QWidget *parent) : QPushButton(parent)
    {
        setProperty("maintenanceEntry", true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        m_motion.setDuration(135);
        m_motion.setEasingCurve(QEasingCurve::OutCubic);
        m_motion.setStartValue(0.0);
        m_motion.setEndValue(3.0);
        connect(&m_motion, &QVariantAnimation::valueChanged, this, [this] { update(); });
    }
protected:
    void enterEvent(QEnterEvent *event) override
    {
        QPushButton::enterEvent(event);
        animate(QAbstractAnimation::Forward);
    }
    void leaveEvent(QEvent *event) override
    {
        QPushButton::leaveEvent(event);
        animate(QAbstractAnimation::Backward);
    }
    void paintEvent(QPaintEvent *event) override
    {
        QPushButton::paintEvent(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(width()-25 + m_motion.currentValue().toReal(),height()/2.);
        const auto color = underMouse() ? palette().highlight() : palette().placeholderText();
        p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF({{-2,-4},{2,0},{-2,4}}));
    }
private:
    void animate(QAbstractAnimation::Direction direction)
    {
        if (FluentUI::highContrast() || !style()->styleHint(QStyle::SH_Widget_Animate)) return;
        m_motion.setDirection(direction);
        if (m_motion.state() != QAbstractAnimation::Running) m_motion.start();
    }
    QVariantAnimation m_motion;
};

class ToolGrid final : public QWidget
{
public:
    explicit ToolGrid(QWidget *parent) : QWidget(parent), m_grid(new QGridLayout(this))
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
        m_grid->setContentsMargins(0,0,0,0);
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
        const int columns = width() >= qMax(700, fontMetrics().height()*24 + 240) ? 2 : 1;
        if (columns == m_columns) return;
        m_columns = columns;
        for (auto *button : m_buttons) m_grid->removeWidget(button);
        for (int row=0; row<m_grid->rowCount(); ++row)
            m_grid->setRowMinimumHeight(row,0);
        for (int i = 0; i < m_buttons.size(); ++i) {
            auto *button = m_buttons[i];
            const int h = qMax(columns == 1 ? 80 : 108, 3*fontMetrics().height()+24);
            m_grid->setRowMinimumHeight(i/columns, h);
            m_grid->addWidget(button, i/columns, i%columns);
        }
    }
private:
    QGridLayout *m_grid;
    QList<ToolEntry *> m_buttons;
    int m_columns = 0;
};

} // namespace WorkbenchUi
