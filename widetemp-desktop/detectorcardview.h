// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DETECTORCARDVIEW_H
#define DETECTORCARDVIEW_H

#include "detectorreadoutstyle.h"
#include "detectortelemetry.h"
#include "fluentui.h"
#include <QFontMetrics>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <array>

namespace DetectorCards {

enum class Link { Unknown, Online, Offline, Masked, Missing };
// Display vocabulary only: Modbus v1 has no per-detector alarm field.
enum class Alarm { Unknown, Clear, Active, Level1, Level2 };
struct State {
    Link link = Link::Unknown;
    Alarm alarm = Alarm::Unknown;
    bool current = false;
    std::array<std::optional<int>,3> values{};
    std::array<std::optional<bool>,3> faults{};
};
struct Colors { QColor bg, ink, muted, border, accent, warn, alarm, pill, pillInk; };

inline Colors colors(const QPalette &pal, bool contrast, Link link, Alarm alarm)
{
    const auto base=pal.color(QPalette::Base), text=pal.color(QPalette::Text);
    if (contrast) return {base,text,text,text,text,text,text,base,text};
    const bool dark=qGray(base.rgb())<128, offline=link==Link::Offline, online=link==Link::Online;
    const bool amber=alarm==Alarm::Level1, red=alarm==Alarm::Level2 || alarm==Alarm::Active;
    const auto status=FluentUI::statusColors(dark);
    const auto warn=status.warning, alert=status.alert;
    Colors c{base,text,pal.color(QPalette::PlaceholderText),pal.color(QPalette::Mid),
             pal.color(QPalette::Highlight),warn,{},pal.color(QPalette::AlternateBase),{}};
    if (offline) {
        c.bg=pal.color(QPalette::AlternateBase);
        c.ink=c.muted;
        c.pill=base;
    } else if (online) {
        c.pill=status.successFill;
        if (red) { c.bg=status.alertFill; c.border=QColor(dark?"#91606a":"#d1949a"); }
        else if (amber) { c.bg=status.warningFill; c.border=QColor(dark?"#826331":"#c5a26b"); }
    }
    c.pillInk=online?status.success:c.muted;
    c.alarm=red?alert:amber?warn:c.muted;
    return c;
}
inline QString tr(const char *s) { return QCoreApplication::translate("DetectorPanel",s); }
inline QLabel *text(QWidget *parent, const QString &s={}, int px=12, QFont::Weight w=QFont::Normal)
{
    auto *label=new QLabel(s,parent);
    label->setTextFormat(Qt::PlainText);
    auto f=label->font(); f.setPixelSize(px); f.setWeight(w); label->setFont(f);
    return label;
}
inline void ink(QLabel *label, const QColor &c)
{
    auto p=label->palette();
    if (p.color(QPalette::WindowText)!=c || !p.isBrushSet(QPalette::Active,QPalette::WindowText)) {
        p.setColor(QPalette::WindowText,c);
        label->setPalette(p);
    }
}
class Glyph : public QWidget
{
public:
    Glyph(int type, QWidget *parent) : QWidget(parent), m_type(type) { setFixedSize(type<0?27:15,type<0?27:15); }
    void setInk(const QColor &c) { if (c!=m_ink) { m_ink=c; update(); } }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        p.scale(width()/24.0,height()/24.0);
        p.setPen(QPen(m_ink,1.55,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        QPainterPath s;
        if (m_type<0) {
            s.moveTo(3.25,8.2); s.cubicTo(3.25,5.8,7.15,4.25,12,4.25); s.cubicTo(16.85,4.25,20.75,5.8,20.75,8.2);
            s.lineTo(20.75,12.5); s.cubicTo(20.75,14.35,19.3,15.65,16.85,16.48);
            s.moveTo(7.15,16.48); s.cubicTo(4.7,15.65,3.25,14.35,3.25,12.5); s.lineTo(3.25,8.2);
            s.moveTo(3.4,8.55); s.cubicTo(7.8,6.1,16.2,6.1,20.6,8.55);
            s.moveTo(7.05,14.7); s.cubicTo(9.7,13.1,14.3,13.1,16.95,14.7); s.lineTo(16.4,17.14);
            s.cubicTo(16.1,18.6,14.37,19.75,12,19.75); s.cubicTo(9.63,19.75,7.9,18.6,7.6,17.14); s.closeSubpath();
            s.moveTo(9.9,13.84); s.lineTo(10.27,15.98); s.moveTo(14.1,13.84); s.lineTo(13.73,15.98);
        } else if (m_type==0) {
            s.moveTo(9.5,13); s.lineTo(9.5,5.9); s.cubicTo(9.5,2.65,14.5,2.65,14.5,5.9); s.lineTo(14.5,13);
            s.cubicTo(18.1,15.7,16.2,20.7,12,20.7); s.cubicTo(7.8,20.7,5.9,15.7,9.5,13);
            s.moveTo(12,8.8); s.lineTo(12,16.9);
        } else if (m_type==1) {
            s.moveTo(3.4,7.2); s.lineTo(15.6,7.2); s.cubicTo(19.6,7.2,18.7,2.22,15.1,4.4);
            s.moveTo(3.4,12); s.lineTo(18.7,12); s.cubicTo(22.8,12,21.7,17,18.15,15.15);
            s.moveTo(3.4,17.1); s.lineTo(11.5,17.1); s.cubicTo(15.4,17.1,14.55,22,11,20);
        } else {
            auto f=p.font(); f.setPixelSize(15); f.setWeight(QFont::Bold); p.setFont(f);
            p.drawText(QRectF(0,0,24,24),Qt::AlignCenter,QStringLiteral("CO")); return;
        }
        p.drawPath(s);
    }
private:
    int m_type;
    QColor m_ink;
};
class LinkBadge : public QLabel
{
public:
    using QLabel::QLabel;
    void showDot(QColor color) { m_dot=color; update(); }
protected:
    void paintEvent(QPaintEvent *event) override {
        QLabel::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen); painter.setBrush(m_dot);
        painter.drawEllipse(QPointF(7,height()/2.0),2,2);
    }
private:
    QColor m_dot;
};
class Readout : public QWidget
{
public:
    Readout(const QString &id,QWidget *parent) : QWidget(parent), number(text(this,QStringLiteral("—"),24,QFont::DemiBold)),
        unit(text(this,{},11,QFont::Medium))
    {
        number->setObjectName(id); unit->setObjectName(id+QStringLiteral("Unit"));
        setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed); setFixedHeight(31);
    }
    void showValue(std::optional<int> value) {
        m_valid=value.has_value(); number->setText(value?DetectorReadoutStyle::formatNumber(*value):QStringLiteral("—")); arrange();
    }
    void showUnit(const QString &label,const QString &native,bool preset) {
        m_unit=label; m_preset=preset; unit->setAccessibleName(label);
        unit->setToolTip(tr("%1（仅显示；原始单位 %2）").arg(label,native)); arrange();
    }
    int minimumPresetWidth(const QString &widestNumber) const {
        if (!m_preset) return 0;
        auto n=number->font(); n.setPixelSize(14); n.setStretch(93);
        auto u=unit->font(); u.setPixelSize(10); u.setStretch(92);
        return QFontMetrics(n).horizontalAdvance(widestNumber)+QFontMetrics(u).horizontalAdvance(m_unit)+6;
    }
    void setColors(const Colors &c) { ink(number,c.ink); ink(unit,c.muted); }
protected:
    void resizeEvent(QResizeEvent *e) override { QWidget::resizeEvent(e); arrange(); }
private:
    void arrange() {
        auto nf=number->font(), uf=unit->font();
        const int gap=m_valid&&!m_unit.isEmpty()?3:0;
        int numberWidth=0, wanted=0;
        const auto fit=[&](int unitPx,int nStretch,int uStretch,int minimumNumber) {
            uf.setPixelSize(unitPx); uf.setStretch(uStretch);
            const auto fm=QFontMetrics(uf);
            wanted=m_valid?fm.horizontalAdvance(m_unit):0;
            const int reserve=m_preset?wanted:qMin(wanted,fm.horizontalAdvance(QStringLiteral("mg/m³")));
            nf.setStretch(nStretch);
            for (int size=24;size>=minimumNumber;--size) {
                nf.setPixelSize(size); numberWidth=QFontMetrics(nf).horizontalAdvance(number->text())+1;
                if (numberWidth+gap+reserve+(wanted?1:0)<=width()) return true;
            }
            return false;
        };
        // Compact type only when the available width cannot fit the desktop
        // hierarchy. Preset labels get all their characters; exceptionally long
        // custom labels get the remaining room plus their full tooltip.
        if (!fit(13,100,100,14) && !fit(10,93,92,14))
            fit(10,90,88,13);
        number->setFont(nf); unit->setFont(uf);
        const QFontMetrics n(nf), u(uf); constexpr int baseline=26;
        number->setGeometry(0,baseline-n.ascent(),numberWidth,n.height());
        const int left=numberWidth+gap, room=qMax(0,width()-left);
        unit->setText(m_preset||room>=wanted ? m_unit : u.elidedText(m_unit,Qt::ElideRight,room));
        unit->setGeometry(left,baseline-u.ascent(),room,u.height());
        unit->setVisible(m_valid&&!unit->text().isEmpty());
    }
    QLabel *number,*unit;
    QString m_unit;
    bool m_valid=false,m_preset=true;
};
class Card : public QWidget
{
public:
    // Complete long built-in units on the narrowest supported card.
    static constexpr int MinWidth=280, Height=132, RowHeight=176, RowThreshold=386;
    Card(int number,QWidget *parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("detectorCard%1").arg(number));
        setMinimumWidth(MinWidth); setFixedHeight(Height);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        const auto id=[number](const QString &field){ return QStringLiteral("detector%1%2").arg(number).arg(field); };
        auto *body=m_body=new QVBoxLayout(this); body->setContentsMargins(13,11,13,10); body->setSpacing(6);
        auto *head=new QHBoxLayout; head->setSpacing(6);
        m_icon=new Glyph(-1,this); head->addWidget(m_icon);
        m_title=text(this,tr("探测器 %1").arg(number,2,10,QLatin1Char('0')),16,QFont::DemiBold); head->addWidget(m_title);
        m_link=new LinkBadge(this); m_link->setTextFormat(Qt::PlainText);
        auto badgeFont=m_link->font(); badgeFont.setPixelSize(12); badgeFont.setWeight(QFont::DemiBold);
        m_link->setFont(badgeFont); m_link->setContentsMargins(9,0,1,0); m_link->setObjectName(id(QStringLiteral("Link")));
        m_link->setAlignment(Qt::AlignCenter); m_link->setFixedSize(qMax(47,QFontMetrics(m_link->font()).horizontalAdvance(tr("已屏蔽"))+16),21);
        head->addWidget(m_link);
        m_stale=text(this,tr("旧值"),13,QFont::DemiBold);
        m_stale->setObjectName(id(QStringLiteral("Stale")));
        m_stale->setAccessibleName(tr("离线缓存，非实时读数"));
        head->addWidget(m_stale);
        head->addStretch();
        m_alarm=text(this,{},13,QFont::DemiBold); m_alarm->setObjectName(id(QStringLiteral("Alarm")));
        m_alarm->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        m_alarm->setFixedWidth(qMax(54,QFontMetrics(m_alarm->font()).horizontalAdvance(tr("火警未知"))+4));
        {
            auto sp=m_alarm->sizePolicy();
            sp.setRetainSizeWhenHidden(true);
            m_alarm->setSizePolicy(sp);
        }
        head->addWidget(m_alarm); body->addLayout(head);
        m_lines[0]=new QWidget(this); m_lines[0]->setFixedHeight(1); body->addWidget(m_lines[0]);
        auto *metrics=m_metrics=new QGridLayout; metrics->setHorizontalSpacing(6); metrics->setContentsMargins(0,0,0,0);
        const QStringList names{tr("温度"),tr("烟雾"),tr("一氧化碳")};
        const QStringList fields{QStringLiteral("Temperature"),QStringLiteral("Smoke"),QStringLiteral("Co")};
        m_faultNames={tr("温度故障"),tr("烟雾故障"),tr("一氧化碳故障")};
        for (int i=0;i<3;++i) {
            auto *column=m_columns[i]=new QWidget(this); column->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
            auto *v=m_cells[i]=new QBoxLayout(QBoxLayout::TopToBottom,column); v->setContentsMargins(0,0,0,0); v->setSpacing(0);
            auto *cap=new QHBoxLayout; cap->setSpacing(3); m_glyph[i]=new Glyph(i,column); cap->addWidget(m_glyph[i]);
            m_captions[i]=text(column,names[i],13,QFont::Medium); cap->addWidget(m_captions[i],1); v->addLayout(cap);
            m_readout[i]=new Readout(id(fields[i]),column); v->addWidget(m_readout[i],1);
            m_fault[i]=text(column,{},13,QFont::Medium); m_fault[i]->setFixedHeight(20);
            m_fault[i]->setObjectName(id(fields[i]+QStringLiteral("Fault")));
            {
                auto sp=m_fault[i]->sizePolicy();
                sp.setRetainSizeWhenHidden(true);
                m_fault[i]->setSizePolicy(sp);
            }
            v->addWidget(m_fault[i]);
            metrics->addWidget(column,0,i*2); metrics->setColumnStretch(i*2,1);
            if (i<2) { m_lines[i+1]=new QWidget(this); m_lines[i+1]->setFixedWidth(1); metrics->addWidget(m_lines[i+1],0,i*2+1); }
        }
        body->addLayout(metrics); body->addStretch(1); showState(State{});
    }
    void showUnits(const DetectorReadoutStyle::Units &units) {
        for (int i=0;i<3;++i) {
            const auto m=static_cast<DetectorReadoutStyle::Metric>(i);
            m_readout[i]->showUnit(DetectorReadoutStyle::label(m,units[i]),DetectorReadoutStyle::native(m),
                                  units[i].selection<DetectorReadoutStyle::presets(m).size());
        }
        reserveMetricWidths();
    }
    void showState(const State &state) {
        m_state=state;
        const QStringList links{tr("未知"),tr("在线"),tr("离线"),tr("已屏蔽"),tr("无此槽")};
        const QStringList alarms{tr("火警未知"),tr("无火警"),tr("火警"),tr("一级火警"),tr("二级火警")};
        const bool cached = state.values[0] || state.values[1] || state.values[2]
                         || state.faults[0].has_value() || state.faults[1].has_value() || state.faults[2].has_value();
        m_stale->setVisible(state.link==Link::Offline && cached);
        m_link->setText(links.at(static_cast<int>(state.link)));
        m_link->setToolTip(state.link==Link::Online&&!state.current ? tr("在线，暂无有效帧")
                            : state.link==Link::Offline ? tr("离线，已有读数不是实时数据") : QString{});
        m_alarm->setText(alarms.at(static_cast<int>(state.alarm)));
        m_alarm->setVisible(state.alarm!=Alarm::Unknown);
        m_link->setAccessibleDescription(state.alarm == Alarm::Unknown ? m_alarm->text() : QString{});
        for (int i=0;i<3;++i) {
            m_readout[i]->showValue(state.values[i]);
            const bool fault=state.faults[i].has_value() && *state.faults[i];
            m_fault[i]->setText(state.faults[i].has_value() ? (*state.faults[i] ? m_faultNames[i] : QString{}) : tr("故障未知"));
            m_fault[i]->setVisible(fault);
            m_captions[i]->setAccessibleDescription(state.faults[i].has_value()
                ? (fault ? QString{} : tr("无故障")) : tr("故障未知"));
        }
        repaintTheme();
    }
protected:
    bool event(QEvent *event) override {
        const auto handled=QWidget::event(event);
        if (m_ready && (event->type()==QEvent::Show || event->type()==QEvent::StyleChange ||
                        event->type()==QEvent::ApplicationPaletteChange || event->type()==QEvent::PaletteChange))
            repaintTheme();
        return handled;
    }
public:
    void setRowLayout(bool rows) {
        if (rows!=m_rows) {
            m_rows=rows;
            for (int i=0;i<3;++i) {
                m_metrics->removeWidget(m_columns[i]);
                m_cells[i]->setDirection(rows ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
                m_cells[i]->setSpacing(rows ? 4 : 0);
                m_captions[i]->setMinimumWidth(rows ? 53 : 0);
                m_fault[i]->setMinimumWidth(rows ? 80 : 0);
                m_metrics->setColumnStretch(i*2, rows ? 0 : 1);
                if (i<2) m_lines[i+1]->setVisible(!rows);
                if (rows) m_metrics->addWidget(m_columns[i],i,0,1,5);
                else m_metrics->addWidget(m_columns[i],0,i*2);
            }
            setFixedHeight(rows ? RowHeight : Height);
            reserveMetricWidths();
        }
    }
protected:
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        const bool narrow=event->size().width()<310;
        const int pad=narrow?10:13, gap=narrow?3:6;
        if (m_body && m_body->contentsMargins().left()!=pad) m_body->setContentsMargins(pad,11,pad,10);
        if (m_metrics && m_metrics->horizontalSpacing()!=gap) m_metrics->setHorizontalSpacing(gap);
        reserveMetricWidths();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(m_colors.border,1)); p.setBrush(m_colors.bg);
        p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),8,8);
    }
private:
    void reserveMetricWidths() {
        if (!m_metrics || !m_readout[2]) return;
        // Reserve by protocol bounds, not the current reading or fault state.
        const std::array<QString,3> widest{QStringLiteral("-40.0"),QStringLiteral("516.0"),QStringLiteral("2047.0")};
        for (int i=0;i<3;++i)
            m_metrics->setColumnMinimumWidth(i*2,m_rows ? 0 : qMax(58,m_readout[i]->minimumPresetWidth(widest[i])));
    }
    void repaintTheme() {
        const bool contrast=FluentUI::highContrast();
        const auto col=colors(QApplication::palette(),contrast,m_state.link,m_state.alarm);
        if (!m_ready||col.bg!=m_colors.bg||col.border!=m_colors.border) update();
        m_colors=col; m_ready=true;
        const auto style=QStringLiteral("background:%1;").arg(col.border.name());
        for (auto *line:m_lines) if (line->styleSheet()!=style) { line->setAttribute(Qt::WA_StyledBackground); line->setStyleSheet(style); }
        m_icon->setInk(m_state.link==Link::Online ? col.accent : col.muted); ink(m_title,col.ink); ink(m_alarm,col.alarm); ink(m_stale,col.warn);
        const auto badge=QStringLiteral("background:%1;color:%2;border:%3;border-radius:10px;")
            .arg(col.pill.name(),col.pillInk.name(),contrast?QStringLiteral("1px solid %1").arg(col.border.name()):QStringLiteral("0"));
        if (m_link->styleSheet()!=badge) m_link->setStyleSheet(badge);
        m_link->showDot(col.pillInk);
        for (int i=0;i<3;++i) {
            m_glyph[i]->setInk(col.accent); ink(m_captions[i],col.muted);
            const bool fault=m_state.faults[i].value_or(false);
            const bool dark=qGray(col.bg.rgb()) < 128;
            const auto fill=FluentUI::statusColors(dark).warningFill;
            const QColor badgeBg = (fill == col.bg) ? QApplication::palette().color(QPalette::Base) : fill;
            const QColor badgeBorder = col.warn;
            const QString marker = fault && !contrast
                ? QStringLiteral("background:%1; border:1px solid %2; border-radius:4px; padding:0 2px;")
                      .arg(badgeBg.name(), badgeBorder.name())
                : QString();
            if (m_fault[i]->styleSheet()!=marker) m_fault[i]->setStyleSheet(marker);
            ink(m_fault[i],fault ? col.warn : col.muted);
            m_readout[i]->setColors(col);
        }
    }
    State m_state;
    Colors m_colors;
    QVBoxLayout *m_body=nullptr;
    QGridLayout *m_metrics=nullptr;
    bool m_ready=false, m_rows=false;
    std::array<QWidget *,3> m_columns{};
    std::array<QBoxLayout *,3> m_cells{};
    Glyph *m_icon=nullptr;
    QLabel *m_title=nullptr,*m_alarm=nullptr,*m_stale=nullptr;
    LinkBadge *m_link=nullptr;
    QStringList m_faultNames;
    std::array<Glyph *,3> m_glyph{};
    std::array<QWidget *,3> m_lines{};
    std::array<QLabel *,3> m_captions{},m_fault{};
    std::array<Readout *,3> m_readout{};
};
class Grid : public QWidget
{
public:
    explicit Grid(QWidget *parent) : QWidget(parent), layout(new QGridLayout(this)) {
        layout->setContentsMargins(0,0,0,0); layout->setSpacing(Gap);
        setMinimumWidth(Card::MinWidth); setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    }
    QSize minimumSizeHint() const override { return {Card::MinWidth,contentHeight()}; }
    QSize sizeHint() const override { return {Card::MinWidth*2+Gap,contentHeight()}; }
    void addCard(Card *card) { cards[m_added++]=card; card->hide(); }
    void setCount(int count) { m_count=qBound(0,count,m_added); arrange(true); }
protected:
    void resizeEvent(QResizeEvent *event) override { QWidget::resizeEvent(event); arrange(false); }
private:
    int contentHeight() const {
        const int rows=(m_count+m_columns-1)/m_columns;
        return rows?rows*(m_rows ? Card::RowHeight : Card::Height)+(rows-1)*Gap:0;
    }
    void arrange(bool force) {
        const int cols=qBound(1,m_count,width()>=1220 ? 3 : width()>=760 ? 2 : 1);
        const bool rows=width()<cols*Card::RowThreshold+(cols-1)*Gap;
        if (!force&&cols==m_columns&&rows==m_rows) return;
        m_rows=rows;
        m_columns=cols;
        for (int i=0;i<m_added;++i) {
            layout->removeWidget(cards[i]);
            // Reserve the final row geometry before the child's first resize.
            cards[i]->setRowLayout(rows);
            if (i<m_count) layout->addWidget(cards[i],i/cols,i%cols);
            cards[i]->setVisible(i<m_count);
        }
        for (int i=0;i<3;++i) layout->setColumnStretch(i,i<cols?1:0);
        setFixedHeight(contentHeight());
    }
    static constexpr int Gap=8;
    QGridLayout *layout;
    std::array<Card *,DetectorTelemetry::MaxDetectors> cards{};
    bool m_rows=false;
    int m_added=0,m_count=0,m_columns=1;
};
} // namespace DetectorCards
#endif
