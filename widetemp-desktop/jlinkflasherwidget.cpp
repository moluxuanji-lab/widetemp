// SPDX-License-Identifier: GPL-3.0-or-later
#include "jlinkflasherwidget.h"

#include "fluentui.h"
#include "localpreferences.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTextCursor>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace {

constexpr std::array<const char *, 5> kStepIds = {"connect", "erase", "program", "verify", "reset"};
constexpr int kHexPageBytes = 256;

bool isDarkPalette(const QPalette &pal)
{
    return pal.color(QPalette::Window).lightness() < 128;
}

QColor toneBg(const QString &tone, bool dark)
{
    if (tone == QLatin1String("ok")) return dark ? QColor(0x19, 0x3B, 0x24) : QColor(0xE5, 0xF4, 0xE7);
    if (tone == QLatin1String("warn")) return dark ? QColor(0x40, 0x35, 0x1D) : QColor(0xFF, 0xF4, 0xCE);
    if (tone == QLatin1String("err")) return dark ? QColor(0x46, 0x28, 0x2F) : QColor(0xFD, 0xEB, 0xED);
    if (tone == QLatin1String("info") || tone == QLatin1String("busy") || tone == QLatin1String("accent"))
        return dark ? QColor(0x18, 0x33, 0x49) : QColor(0xE6, 0xF0, 0xFB);
    return dark ? QColor(0x26, 0x26, 0x26) : QColor(0xEB, 0xED, 0xEF);
}

QColor toneFg(const QString &tone, const QPalette &pal, bool dark)
{
    if (tone == QLatin1String("ok")) return dark ? QColor(0x6C, 0xCB, 0x5F) : QColor(0x12, 0x63, 0x19);
    if (tone == QLatin1String("warn")) return dark ? QColor(0xFF, 0xDB, 0x75) : QColor(0x78, 0x55, 0x00);
    if (tone == QLatin1String("err")) return dark ? QColor(0xFF, 0x99, 0xA4) : QColor(0xA4, 0x26, 0x2C);
    if (tone == QLatin1String("info") || tone == QLatin1String("busy") || tone == QLatin1String("accent"))
        return pal.color(QPalette::Highlight);
    return pal.color(QPalette::PlaceholderText);
}

void styleStatusDot(QLabel *label, const QString &text, const QString &tone)
{
    if (!label)
        return;
    const QPalette pal = qApp->palette();
    const bool dark = isDarkPalette(pal);
    const QColor dot = toneFg(tone, pal, dark);
    label->setTextFormat(Qt::RichText);
    label->setText(QStringLiteral("<span style=\"color:%1;\">●</span>&nbsp;&nbsp;%2")
                       .arg(dot.name(), text.toHtmlEscaped()));
    label->setStyleSheet(QStringLiteral("QLabel { color:%1; background:transparent; border:0; }")
                             .arg(pal.color(QPalette::Text).name()));
}

void styleBanner(QWidget *banner, const QString &tone)
{
    if (!banner)
        return;
    const QPalette pal = qApp->palette();
    const bool dark = isDarkPalette(pal);
    const QColor bg = toneBg(tone, dark);
    const QColor fg = toneFg(tone, pal, dark);
    banner->setStyleSheet(
        QStringLiteral("#%1 { background:%2; color:%3; border:0; border-left:3px solid %3; border-radius:3px; padding:4px 10px; } "
                       "#%1 QLabel { color:%3; background:transparent; border:0; }")
            .arg(banner->objectName(), bg.name(), fg.name()));
}

QColor flashSegmentColor(bool isBl, const QString &status, bool dark)
{
    if (status == QLatin1String("disabled"))
        return dark ? QColor(0x70, 0x76, 0x7E, 120) : QColor(0x62, 0x69, 0x71, 95);
    if (status == QLatin1String("error"))
        return dark ? QColor(0xF0, 0x6C, 0x82, 185) : QColor(0xC4, 0x31, 0x4B, 185);
    if (status == QLatin1String("flashing"))
        return dark ? QColor(0xE6, 0xB8, 0x3F, 210) : QColor(0xD0, 0x8C, 0x00, 205);
    if (isBl)
        return dark ? QColor(0x4B, 0xA3, 0xF5, 205) : QColor(0x2E, 0x77, 0xC7, 205);
    return dark ? QColor(0x34, 0xC4, 0x9A, 200) : QColor(0x1B, 0x8A, 0x6B, 200);
}

QColor qbootTailColor(bool dark)
{
    return dark ? QColor(0xA7, 0x8B, 0xFA) : QColor(0x8B, 0x5C, 0xF6);
}

QFont monoFont()
{
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (f.pointSizeF() > 0)
        f.setPointSizeF(qMax(9.0, f.pointSizeF()));
    return f;
}

QString stepLabel(int idx)
{
    switch (idx) {
    case 0: return QObject::tr("连接");
    case 1: return QObject::tr("擦除");
    case 2: return QObject::tr("编程");
    case 3: return QObject::tr("校验");
    case 4: return QObject::tr("复位");
    default: return {};
    }
}

QFileDialog::Options dialogOptions(bool useNative)
{
    return useNative ? QFileDialog::Options{} : QFileDialog::DontUseNativeDialog;
}

} // namespace

class FlashMapBarWidget final : public QWidget {
public:
    struct SegState {
        qreal fraction = 0.0;
        QString status; // empty, ready, disabled, error, flashing, verified
        QString label;
    };

    explicit FlashMapBarWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumHeight(48);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAccessibleName(QObject::tr("片内 Flash 分区占用图"));
    }

    void setSegments(const SegState &bl, const SegState &app)
    {
        m_bl = bl;
        m_app = app;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QPalette pal = qApp->palette();
        const bool dark = isDarkPalette(pal);

        const QRectF bar(1.0, 1.0, width() - 2.0, 26.0);
        const QColor emptyBg = dark ? QColor(0x35, 0x39, 0x3E) : QColor(0xEC, 0xEF, 0xF2);
        const QColor border = pal.color(QPalette::Mid);

        p.setPen(QPen(border, 1.0));
        p.setBrush(emptyBg);
        p.drawRoundedRect(bar, 4.0, 4.0);

        const qreal blW = bar.width() * 0.25;
        const QRectF blRect(bar.left(), bar.top(), blW, bar.height());
        const QRectF appRect(bar.left() + blW, bar.top(), bar.width() - blW, bar.height());

        p.save();
        QPainterPath clip;
        clip.addRoundedRect(bar.adjusted(0.5, 0.5, -0.5, -0.5), 3.5, 3.5);
        p.setClipPath(clip);

        const qreal blFillW = blRect.width() * qBound(0.0, m_bl.fraction, 1.0);
        if (blFillW > 0.0)
            p.fillRect(QRectF(blRect.left(), blRect.top(), blFillW, blRect.height()),
                       flashSegmentColor(true, m_bl.status, dark));
        const qreal appFillW = appRect.width() * qBound(0.0, m_app.fraction, 1.0);
        if (appFillW > 0.0)
            p.fillRect(QRectF(appRect.left(), appRect.top(), appFillW, appRect.height()),
                       flashSegmentColor(false, m_app.status, dark));
        // Trailing 96 B QBoot fw_info reserved marker.
        p.fillRect(QRectF(appRect.right() - 4.0, appRect.top(), 4.0, appRect.height()),
                   qbootTailColor(dark));
        // Divider between Bootloader and Application partitions.
        p.fillRect(QRectF(blRect.right() - 1.0, bar.top(), 2.0, bar.height()),
                   pal.color(QPalette::Base));
        p.restore();

        // Flat inline labels (no floating bordered pills).
        const auto drawSegLabel = [&](const QRectF &seg, qreal fillW, const QString &text) {
            QFont f = font();
            f.setPointSizeF(qMax(8.0, f.pointSizeF() - 0.5));
            f.setWeight(QFont::Medium);
            p.setFont(f);
            const QFontMetricsF fm(f);
            const qreal maxTextW = seg.width() - 16.0;
            if (maxTextW < 24.0)
                return;
            const QString elided = fm.elidedText(text, Qt::ElideRight, maxTextW);
            const bool onFill = fillW > seg.width() * 0.55;
            p.setPen(onFill ? QColor(Qt::white) : pal.color(QPalette::Text));
            p.drawText(seg.adjusted(8.0, 0.0, -8.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft, elided);
        };
        drawSegLabel(blRect, blFillW, m_bl.label);
        drawSegLabel(appRect, appFillW, m_app.label);

        // Sector ticks below bar.
        if (width() >= 540) {
            QFont tickFont = monoFont();
            tickFont.setPointSizeF(qMax(7.0, tickFont.pointSizeF() - 1.5));
            p.setFont(tickFont);
            p.setPen(pal.color(QPalette::PlaceholderText));
            struct Tick { qreal start; qreal span; const char *text; };
            const Tick ticks[] = {
                {0.000, 0.125, "0x08000000 · S0–S3"},
                {0.125, 0.125, "S4 64K"},
                {0.250, 0.250, "0x08020000 · S5 128K"},
                {0.500, 0.250, "0x08040000 · S6 128K"},
                {0.750, 0.250, "S7 128K · 0x0807FFFF"},
            };
            const qreal tickTop = bar.bottom() + 4.0;
            for (const auto &t : ticks) {
                const qreal x = bar.left() + t.start * bar.width();
                const qreal w = t.span * bar.width();
                p.drawLine(QPointF(x, tickTop), QPointF(x, tickTop + 14.0));
                const QString label = QFontMetricsF(tickFont).elidedText(QString::fromUtf8(t.text), Qt::ElideRight, w - 6.0);
                p.drawText(QRectF(x + 2.0, tickTop, w - 4.0, 15.0), Qt::AlignCenter, label);
            }
            p.drawLine(QPointF(bar.right(), tickTop), QPointF(bar.right(), tickTop + 14.0));
        }
    }

private:
    SegState m_bl;
    SegState m_app;
};

class FlashStepperWidget final : public QWidget {
public:
    explicit FlashStepperWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("jlinkStepper"));
        setFixedHeight(26);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        reset();
    }

    void reset()
    {
        m_states.fill(QString());
        for (int i = 0; i < 5; ++i)
            setProperty(qPrintable(QStringLiteral("step_") + QLatin1String(kStepIds[i])), QString());
        update();
    }

    void setStepState(int index, const QString &state)
    {
        if (index < 0 || index >= 5)
            return;
        m_states[index] = state;
        setProperty(qPrintable(QStringLiteral("step_") + QLatin1String(kStepIds[index])), state);
        update();
    }

    void setStepStateById(const QString &stepId, const QString &state)
    {
        for (int i = 0; i < 5; ++i) {
            if (stepId == QLatin1String(kStepIds[i])) {
                setStepState(i, state);
                return;
            }
        }
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QPalette pal = qApp->palette();
        const bool dark = isDarkPalette(pal);
        const QColor accent = pal.color(QPalette::Highlight);
        const QColor onAccent = pal.color(QPalette::HighlightedText);
        const QColor okFill = dark ? QColor(0x6C, 0xCB, 0x5F) : QColor(0x10, 0x7C, 0x10);
        const QColor okInk = dark ? QColor(0x14, 0x14, 0x14) : QColor(Qt::white);
        const QColor errFill = dark ? QColor(0xFF, 0x99, 0xA4) : QColor(0xC4, 0x2B, 0x1C);
        const QColor errInk = dark ? QColor(0x14, 0x14, 0x14) : QColor(Qt::white);
        const QColor muted = pal.color(QPalette::PlaceholderText);
        const QColor textCol = pal.color(QPalette::Text);
        const QColor lineBase = pal.color(QPalette::Mid);

        QFont numFont = font();
        numFont.setPointSizeF(qMax(7.5, numFont.pointSizeF() - 1.0));
        numFont.setWeight(QFont::DemiBold);

        QFont labelNormal = font();
        labelNormal.setWeight(QFont::Normal);
        QFont labelBold = font();
        labelBold.setWeight(QFont::DemiBold);
        const QFontMetricsF fmBold(labelBold);

        constexpr qreal nodeD = 18.0;
        constexpr qreal nodeR = nodeD / 2.0;
        constexpr qreal labelGap = 6.0;
        constexpr qreal edgePad = 4.0;
        const qreal cy = height() / 2.0;

        struct NodeLayout {
            qreal cx;
            QRectF labelRect;
            qreal leftEdge;
            qreal rightEdge;
        };
        std::array<NodeLayout, 5> nodes{};
        std::array<qreal, 5> itemW{};
        qreal totalItemsW = 0.0;
        for (int i = 0; i < 5; ++i) {
            const qreal tw = fmBold.horizontalAdvance(stepLabel(i));
            itemW[i] = nodeD + labelGap + tw;
            totalItemsW += itemW[i];
        }
        const qreal avail = qMax(0.0, width() - 2.0 * edgePad - totalItemsW);
        const qreal gap = avail / 4.0;
        qreal x = edgePad;
        for (int i = 0; i < 5; ++i) {
            const qreal tw = fmBold.horizontalAdvance(stepLabel(i));
            nodes[i].leftEdge = x;
            nodes[i].cx = x + nodeR;
            nodes[i].labelRect = QRectF(x + nodeD + labelGap, 0.0, tw + 2.0, height());
            nodes[i].rightEdge = x + itemW[i];
            x += itemW[i] + gap;
        }

        // Draw connectors between step i label and step i+1 circle.
        for (int i = 0; i < 4; ++i) {
            const qreal x1 = nodes[i].rightEdge + 8.0;
            const qreal x2 = nodes[i + 1].leftEdge - 8.0;
            if (x2 <= x1 + 4.0)
                continue;
            QColor col = lineBase;
            if (m_states[i] == QLatin1String("done"))
                col = okFill;
            else if (m_states[i + 1] == QLatin1String("active"))
                col = accent;
            p.setPen(QPen(col, 1.5, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(x1, cy), QPointF(x2, cy));
        }

        // Draw step nodes and labels.
        for (int i = 0; i < 5; ++i) {
            const QString &st = m_states[i];
            const QPointF center(nodes[i].cx, cy);
            const QRectF circle(center.x() - nodeR, center.y() - nodeR, nodeD, nodeD);

            if (st == QLatin1String("active")) {
                QColor halo = accent;
                halo.setAlphaF(0.22);
                p.setPen(Qt::NoPen);
                p.setBrush(halo);
                p.drawEllipse(center, 12.0, 12.0);
                p.setBrush(accent);
                p.drawEllipse(circle);
                p.setPen(onAccent);
                p.setFont(numFont);
                p.drawText(circle, Qt::AlignCenter, QString::number(i + 1));
                p.setPen(accent);
                p.setFont(labelBold);
            } else if (st == QLatin1String("done")) {
                p.setPen(Qt::NoPen);
                p.setBrush(okFill);
                p.drawEllipse(circle);
                QPainterPath tick;
                tick.moveTo(center + QPointF(-4.0, 0.3));
                tick.lineTo(center + QPointF(-1.1, 3.3));
                tick.lineTo(center + QPointF(4.4, -2.8));
                p.setPen(QPen(okInk, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.setBrush(Qt::NoBrush);
                p.drawPath(tick);
                p.setPen(textCol);
                p.setFont(labelBold);
            } else if (st == QLatin1String("error")) {
                p.setPen(Qt::NoPen);
                p.setBrush(errFill);
                p.drawEllipse(circle);
                p.setPen(QPen(errInk, 1.8, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(center + QPointF(-3.2, -3.2), center + QPointF(3.2, 3.2));
                p.drawLine(center + QPointF(-3.2, 3.2), center + QPointF(3.2, -3.2));
                p.setPen(errFill);
                p.setFont(labelBold);
            } else if (st == QLatin1String("skipped")) {
                QPen dashPen(muted, 1.3, Qt::DashLine);
                p.setPen(dashPen);
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(circle.adjusted(0.75, 0.75, -0.75, -0.75));
                p.setPen(QPen(muted, 1.4, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(center + QPointF(-3.5, 0.0), center + QPointF(3.5, 0.0));
                p.setPen(muted);
                p.setFont(labelNormal);
            } else {
                p.setPen(QPen(muted, 1.4));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(circle.adjusted(0.75, 0.75, -0.75, -0.75));
                p.setPen(muted);
                p.setFont(numFont);
                p.drawText(circle, Qt::AlignCenter, QString::number(i + 1));
                p.setPen(muted);
                p.setFont(labelNormal);
            }
            p.drawText(nodes[i].labelRect, Qt::AlignLeft | Qt::AlignVCenter, stepLabel(i));
        }
    }

private:
    std::array<QString, 5> m_states{};
};

class FlashProgressBarWidget final : public QWidget {
public:
    explicit FlashProgressBarWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("jlinkProgressBar"));
        setFixedHeight(6);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setProperty("value", 0);
        setProperty("tone", QStringLiteral("idle"));
    }

    int value() const { return m_value; }

    void setValue(int v)
    {
        const int clamped = qBound(0, v, 100);
        if (m_value == clamped)
            return;
        m_value = clamped;
        setProperty("value", clamped);
        update();
    }

    void setTone(const QString &tone)
    {
        if (m_tone == tone)
            return;
        m_tone = tone;
        setProperty("tone", tone);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QPalette pal = qApp->palette();
        const bool dark = isDarkPalette(pal);

        const QRectF track(0.0, 0.0, width(), height());
        const qreal radius = height() / 2.0;
        const QColor trackCol = dark ? QColor(0x3A, 0x3D, 0x42) : QColor(0xE1, 0xE5, 0xEA);
        p.setPen(Qt::NoPen);
        p.setBrush(trackCol);
        p.drawRoundedRect(track, radius, radius);

        if (m_value > 0) {
            QColor fill = pal.color(QPalette::Highlight);
            if (m_tone == QLatin1String("ok"))
                fill = dark ? QColor(0x6C, 0xCB, 0x5F) : QColor(0x10, 0x7C, 0x10);
            else if (m_tone == QLatin1String("err"))
                fill = dark ? QColor(0xFF, 0x99, 0xA4) : QColor(0xC4, 0x2B, 0x1C);
            else if (m_tone == QLatin1String("warn"))
                fill = dark ? QColor(0xFF, 0xDB, 0x75) : QColor(0xB8, 0x7E, 0x00);

            const qreal fillW = qMax(height() * 1.0, track.width() * (m_value / 100.0));
            const QRectF fillRect(0.0, 0.0, qMin(fillW, track.width()), height());
            p.setBrush(fill);
            p.drawRoundedRect(fillRect, radius, radius);
        }
    }

private:
    int m_value = 0;
    QString m_tone = QStringLiteral("idle");
};

JLinkFlasherWidget::JLinkFlasherWidget(QWidget *parent, std::unique_ptr<JLinkDriver> driver)
    : QWidget(parent)
    , m_service(std::make_unique<JLinkFlasherService>(nullptr, std::move(driver)))
{
    setObjectName(QStringLiteral("jlinkFlasherWidget"));
    m_customDllPath = LocalPreferences::jlinkDllPath();
    m_target.speedKhz = LocalPreferences::jlinkSpeedKhz();

    m_slots[0].slot = FirmwareImage::Slot::Bootloader;
    m_slots[1].slot = FirmwareImage::Slot::Application;

    buildUi();
    wireService();
    applyThemeColors();
    applyResponsiveLayout(true);

    appendLog(QStringLiteral("DLL"), tr("程序烧录就绪，目标固定配置：STM32F407ZE · SWD · 512 KiB Flash"));
    refreshConnectionUi();
    refreshSlotUi(FirmwareImage::Slot::Bootloader);
    refreshSlotUi(FirmwareImage::Slot::Application);
    refreshActionButtons();
    refreshStepper();
    renderHex();
    refreshEnvironment();
}

JLinkFlasherWidget::~JLinkFlasherWidget() = default;

JLinkFlasherWidget::SlotUi &JLinkFlasherWidget::slotUi(FirmwareImage::Slot slot)
{
    return m_slots[slot == FirmwareImage::Slot::Bootloader ? 0 : 1];
}

const JLinkFlasherWidget::SlotUi &JLinkFlasherWidget::slotUi(FirmwareImage::Slot slot) const
{
    return m_slots[slot == FirmwareImage::Slot::Bootloader ? 0 : 1];
}

void JLinkFlasherWidget::buildUi()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(24, 12, 24, 24);
    outer->setSpacing(12);

    auto *wrap = new QWidget(this);
    wrap->setMaximumWidth(1160);
    auto *col = new QVBoxLayout(wrap);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(12);

    // Header: keep clean like other device maintenance pages.
    col->addWidget(FluentUI::title(tr("程序烧录"), "page", wrap));

    buildConnectionCard(wrap);
    buildFirmwareCard(wrap);
    buildActionsCard(wrap);
    buildConsoleCard(wrap);
    for (const char *cardName : {"jlinkConnectionCard", "jlinkFirmwareCard", "jlinkActionsCard", "jlinkConsoleCard"}) {
        if (auto *cardFrame = wrap->findChild<QFrame *>(QLatin1String(cardName), Qt::FindDirectChildrenOnly))
            col->addWidget(cardFrame);
    }

    auto *centerRow = new QHBoxLayout;
    centerRow->setContentsMargins(0, 0, 0, 0);
    centerRow->addWidget(wrap, 1);
    centerRow->addStretch(0);
    outer->addLayout(centerRow);
    outer->addStretch(1);
}

void JLinkFlasherWidget::buildConnectionCard(QWidget *parent)
{
    auto *cardLayout = FluentUI::card(tr("J-Link 调试器与目标"), parent);
    auto *cardFrame = cardLayout->parentWidget();
    cardFrame->setObjectName(QStringLiteral("jlinkConnectionCard"));

    // Move title into header row alongside status pill.
    auto *titleWidget = cardLayout->takeAt(0)->widget();
    auto *headRow = new QHBoxLayout;
    headRow->addWidget(titleWidget);
    headRow->addStretch(1);
    m_connPill = new QLabel(tr("未连接"), cardFrame);
    m_connPill->setObjectName(QStringLiteral("jlinkConnectionPill"));
    headRow->addWidget(m_connPill);
    cardLayout->insertLayout(0, headRow);

    m_connNotice = new QLabel(cardFrame);
    m_connNotice->setObjectName(QStringLiteral("jlinkConnectionNotice"));
    m_connNotice->setWordWrap(true);
    m_connNotice->setTextFormat(Qt::PlainText);
    m_connNotice->hide();
    cardLayout->addWidget(m_connNotice);

    m_connGrid = new QGridLayout;
    m_connGrid->setHorizontalSpacing(16);
    m_connGrid->setVerticalSpacing(12);

    // Left controls
    m_connLeft = new QWidget(cardFrame);
    auto *leftLayout = new QVBoxLayout(m_connLeft);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(8);

    auto *form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);

    auto *dllRow = new QWidget(m_connLeft);
    auto *dllLayout = new QHBoxLayout(dllRow);
    dllLayout->setContentsMargins(0, 0, 0, 0);
    dllLayout->setSpacing(8);
    m_dllPathEdit = new QLineEdit(dllRow);
    m_dllPathEdit->setObjectName(QStringLiteral("jlinkDllPath"));
    m_dllPathEdit->setReadOnly(true);
    m_dllPathEdit->setFont(monoFont());
    m_dllPathEdit->setMinimumWidth(120);
    m_dllPathEdit->setFixedHeight(36);
    m_dllConfigBtn = new QPushButton(tr("配置路径…"), dllRow);
    m_dllConfigBtn->setObjectName(QStringLiteral("jlinkDllConfigButton"));
    dllLayout->addWidget(m_dllPathEdit, 1);
    dllLayout->addWidget(m_dllConfigBtn);

    auto *probeRow = new QWidget(m_connLeft);
    auto *probeLayout = new QHBoxLayout(probeRow);
    probeLayout->setContentsMargins(0, 0, 0, 0);
    probeLayout->setSpacing(8);
    m_probeCombo = new QComboBox(probeRow);
    m_probeCombo->setObjectName(QStringLiteral("jlinkProbeCombo"));
    m_probeCombo->setMinimumWidth(180);
    m_probeCombo->setFixedHeight(36);
    m_refreshProbesBtn = new QPushButton(tr("刷新探头"), probeRow);
    m_refreshProbesBtn->setObjectName(QStringLiteral("jlinkRefreshProbesButton"));
    probeLayout->addWidget(m_probeCombo, 1);
    probeLayout->addWidget(m_refreshProbesBtn);

    m_dllConfigBtn->ensurePolished();
    m_refreshProbesBtn->ensurePolished();
    const int sideBtnW = qMax(88, qMax(m_dllConfigBtn->sizeHint().width(),
                                       m_refreshProbesBtn->sizeHint().width()) + 16);
    m_dllConfigBtn->setFixedSize(sideBtnW, 36);
    m_refreshProbesBtn->setFixedSize(sideBtnW, 36);

    FluentUI::addFormRow(form, tr("J-Link 动态库"), dllRow, m_dllPathEdit);
    FluentUI::addFormRow(form, tr("J-Link 探头"), probeRow, m_probeCombo);

    m_speedCombo = new QComboBox(m_connLeft);
    m_speedCombo->setObjectName(QStringLiteral("jlinkSpeedCombo"));
    for (int khz : {100, 500, 1000, 2000, 4000, 8000, 12000})
        m_speedCombo->addItem(tr("%1 kHz").arg(khz), khz);
    const int speedIdx = m_speedCombo->findData(m_target.speedKhz);
    m_speedCombo->setCurrentIndex(speedIdx >= 0 ? speedIdx : 4);
    m_speedCombo->setFixedSize(140, 36);
    FluentUI::addFormRow(form, tr("SWD 速率"), m_speedCombo, m_speedCombo);
    leftLayout->addLayout(form);

    auto *btnRow = new QHBoxLayout;
    btnRow->setSpacing(8);
    m_connectBtn = new QPushButton(tr("连接"), m_connLeft);
    m_connectBtn->setObjectName(QStringLiteral("jlinkConnectButton"));
    m_connectBtn->setProperty("primary", true);
    m_disconnectBtn = new QPushButton(tr("断开"), m_connLeft);
    m_disconnectBtn->setObjectName(QStringLiteral("jlinkDisconnectButton"));
    m_goBtn = new QPushButton(tr("启动"), m_connLeft);
    m_goBtn->setObjectName(QStringLiteral("jlinkGoButton"));
    for (QPushButton *b : {m_connectBtn, m_disconnectBtn, m_goBtn}) {
        b->setFixedSize(76, 32);
        btnRow->addWidget(b);
    }
    btnRow->addStretch(1);
    leftLayout->addLayout(btnRow);

    // Right KV info box (subtle tint, no heavy border)
    auto *infoBox = new QFrame(cardFrame);
    infoBox->setObjectName(QStringLiteral("jlinkTargetInfoBox"));
    infoBox->setFrameShape(QFrame::NoFrame);
    m_connRight = infoBox;
    auto *kv = new QGridLayout(infoBox);
    kv->setContentsMargins(14, 10, 14, 10);
    kv->setHorizontalSpacing(14);
    kv->setVerticalSpacing(8);
    const auto addKv = [kv, this](int row, int col, const QString &title, const QString &objName, bool mono) -> QLabel * {
        auto *box = new QVBoxLayout;
        box->setSpacing(1);
        auto *cap = new QLabel(title, m_connRight);
        cap->setProperty("tone", "muted");
        auto *val = new QLabel(QStringLiteral("—"), m_connRight);
        val->setObjectName(objName);
        val->setTextFormat(Qt::PlainText);
        val->setWordWrap(false);
        if (mono)
            val->setFont(monoFont());
        auto f = val->font();
        f.setWeight(QFont::DemiBold);
        val->setFont(f);
        box->addWidget(cap);
        box->addWidget(val);
        kv->addLayout(box, row, col);
        return val;
    };
    m_infoDllVer = addKv(0, 0, tr("DLL 版本"), QStringLiteral("jlinkInfoDllVersion"), true);
    m_infoVtref = addKv(0, 1, tr("目标电压"), QStringLiteral("jlinkInfoVtref"), true);
    m_infoMcu = addKv(1, 0, tr("目标芯片"), QStringLiteral("jlinkInfoMcu"), true);
    m_infoMcu->setText(QStringLiteral("STM32F407ZE"));
    m_infoMcu->setToolTip(QStringLiteral("STM32F407ZE · 512 KiB Flash / 128 KiB SRAM · SWD"));
    m_infoDpid = addKv(1, 1, tr("内核 ID"), QStringLiteral("jlinkInfoDpid"), true);
    m_infoFw = addKv(2, 0, tr("探头固件"), QStringLiteral("jlinkInfoFirmware"), true);
    m_infoTargetState = addKv(2, 1, tr("运行状态"), QStringLiteral("jlinkInfoState"), false);
    m_infoTargetState->setText(tr("未连接"));

    m_connGrid->addWidget(m_connLeft, 0, 0);
    m_connGrid->addWidget(m_connRight, 0, 1);
    m_connGrid->setColumnStretch(0, 3);
    m_connGrid->setColumnStretch(1, 2);
    cardLayout->addLayout(m_connGrid);

    connect(m_dllConfigBtn, &QPushButton::clicked, this, &JLinkFlasherWidget::openDllConfigDialog);
    connect(m_refreshProbesBtn, &QPushButton::clicked, this, &JLinkFlasherWidget::refreshEnvironment);
    connect(m_probeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx >= 0)
            m_selectedSn = m_probeCombo->itemData(idx).toUInt();
    });
    connect(m_speedCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx >= 0) {
            const int spd = m_speedCombo->itemData(idx).toInt();
            m_target.speedKhz = spd;
            LocalPreferences::saveJlinkSpeedKhz(spd);
        }
    });
    connect(m_connectBtn, &QPushButton::clicked, this, [this] {
        m_service->connectTarget(m_customDllPath, m_selectedSn, selectedSpeedKhz());
    });
    connect(m_disconnectBtn, &QPushButton::clicked, this, [this] {
        m_service->disconnectTarget();
    });
    connect(m_goBtn, &QPushButton::clicked, this, [this] {
        m_service->resetAndGo();
    });
}

void JLinkFlasherWidget::buildFirmwareCard(QWidget *parent)
{
    auto *cardLayout = FluentUI::card(tr("片内 Flash 分区与固件镜像"), parent);
    auto *cardFrame = cardLayout->parentWidget();
    cardFrame->setObjectName(QStringLiteral("jlinkFirmwareCard"));

    auto *mapTop = new QHBoxLayout;
    mapTop->setSpacing(14);
    auto *mapTitle = new QLabel(tr("总容量 512 KiB"), cardFrame);
    mapTitle->setProperty("tone", "muted");
    mapTop->addWidget(mapTitle);
    mapTop->addStretch(1);

    const auto makeLegendItem = [cardFrame, mapTop](QFrame **outSwatch, const QString &text, const QString &name) {
        auto *item = new QHBoxLayout;
        item->setSpacing(5);
        auto *swatch = new QFrame(cardFrame);
        swatch->setObjectName(name);
        swatch->setFixedSize(10, 10);
        *outSwatch = swatch;
        auto *lbl = new QLabel(text, cardFrame);
        lbl->setProperty("tone", "muted");
        item->addWidget(swatch);
        item->addWidget(lbl);
        mapTop->addLayout(item);
    };
    makeLegendItem(&m_legendBlSwatch, tr("Bootloader 128 KiB"), QStringLiteral("jlinkLegendBl"));
    makeLegendItem(&m_legendAppSwatch, tr("应用固件 384 KiB - 96 B"), QStringLiteral("jlinkLegendApp"));
    makeLegendItem(&m_legendTailSwatch, tr("QBoot fw_info 96 B"), QStringLiteral("jlinkLegendTail"));
    cardLayout->addLayout(mapTop);

    m_flashMap = new FlashMapBarWidget(cardFrame);
    cardLayout->addWidget(m_flashMap);

    m_slotsGrid = new QGridLayout;
    m_slotsGrid->setHorizontalSpacing(12);
    m_slotsGrid->setVerticalSpacing(12);

    const auto buildSlot = [this, cardFrame](int index) {
        SlotUi &su = m_slots[index];
        const auto spec = FirmwareImage::slotSpec(su.slot);
        const QString prefix = spec.shortId == QStringLiteral("bl")
            ? QStringLiteral("jlinkBoot") : QStringLiteral("jlinkApp");

        auto *slotCard = new QFrame(cardFrame);
        slotCard->setObjectName(prefix + QStringLiteral("Card"));
        slotCard->setAcceptDrops(true);
        slotCard->installEventFilter(this);
        su.card = slotCard;

        auto *layout = new QVBoxLayout(slotCard);
        layout->setContentsMargins(12, 10, 12, 10);
        layout->setSpacing(8);

        auto *head = new QHBoxLayout;
        su.enableCheck = new QCheckBox(
            su.slot == FirmwareImage::Slot::Bootloader ? tr("烧录 Bootloader") : tr("烧录应用固件"),
            slotCard);
        su.enableCheck->setObjectName(prefix + QStringLiteral("Check"));
        su.enableCheck->setChecked(true);
        auto f = su.enableCheck->font();
        f.setWeight(QFont::DemiBold);
        su.enableCheck->setFont(f);
        head->addWidget(su.enableCheck);
        head->addStretch(1);
        layout->addLayout(head);

        auto *drop = new QFrame(slotCard);
        drop->setObjectName(prefix + QStringLiteral("DropZone"));
        su.dropZone = drop;
        auto *dropLayout = new QHBoxLayout(drop);
        dropLayout->setContentsMargins(10, 6, 8, 6);
        dropLayout->setSpacing(8);
        su.fileLabel = new QLabel(tr("拖入 .bin / .hex / .elf"), drop);
        su.fileLabel->setObjectName(prefix + QStringLiteral("FileLabel"));
        su.fileLabel->setProperty("tone", "muted");
        su.fileLabel->setTextFormat(Qt::PlainText);
        su.fileLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        su.pickBtn = new QPushButton(tr("选择"), drop);
        su.pickBtn->setObjectName(prefix + QStringLiteral("PickButton"));
        su.pickBtn->setFixedSize(64, 32);
        su.clearBtn = new QPushButton(tr("移除"), drop);
        su.clearBtn->setObjectName(prefix + QStringLiteral("ClearButton"));
        su.clearBtn->setFixedSize(64, 32);
        su.clearBtn->setEnabled(false);
        dropLayout->addWidget(su.fileLabel, 1);
        dropLayout->addWidget(su.pickBtn);
        dropLayout->addWidget(su.clearBtn);
        layout->addWidget(drop);

        su.errorLabel = new QLabel(slotCard);
        su.errorLabel->setObjectName(prefix + QStringLiteral("Error"));
        su.errorLabel->setWordWrap(true);
        su.errorLabel->setTextFormat(Qt::PlainText);
        su.errorLabel->hide();
        layout->addWidget(su.errorLabel);

        auto *meta = new QGridLayout;
        meta->setContentsMargins(2, 2, 2, 0);
        meta->setHorizontalSpacing(10);
        meta->setVerticalSpacing(4);
        const auto addMeta = [meta, slotCard](int row, const QString &cap, bool mono) -> QLabel * {
            auto *l = new QLabel(cap, slotCard);
            l->setProperty("tone", "muted");
            auto *v = new QLabel(QStringLiteral("—"), slotCard);
            v->setTextFormat(Qt::PlainText);
            v->setWordWrap(false);
            if (mono)
                v->setFont(monoFont());
            meta->addWidget(l, row, 0);
            meta->addWidget(v, row, 1);
            return v;
        };
        su.vectorVal = addMeta(0, tr("向量表"), true);
        su.crcVal = addMeta(1, tr("CRC-32"), true);
        meta->setColumnStretch(1, 1);
        layout->addLayout(meta);

        connect(su.enableCheck, &QCheckBox::toggled, this, [this, slot = su.slot](bool checked) {
            slotUi(slot).enabled = checked;
            refreshSlotUi(slot);
        });
        connect(su.pickBtn, &QPushButton::clicked, this, [this, slot = su.slot] {
            pickFirmwareFile(slot);
        });
        connect(su.clearBtn, &QPushButton::clicked, this, [this, slot = su.slot] {
            clearSlot(slot);
        });

        m_slotsGrid->addWidget(slotCard, 0, index);
    };

    buildSlot(0);
    buildSlot(1);
    m_slotsGrid->setColumnStretch(0, 1);
    m_slotsGrid->setColumnStretch(1, 1);
    cardLayout->addLayout(m_slotsGrid);
}

void JLinkFlasherWidget::buildActionsCard(QWidget *parent)
{
    auto *cardLayout = FluentUI::card(tr("烧录操作"), parent);
    auto *cardFrame = cardLayout->parentWidget();
    cardFrame->setObjectName(QStringLiteral("jlinkActionsCard"));

    auto *optsRow = new QHBoxLayout;
    optsRow->setSpacing(16);
    m_optErase = new QCheckBox(tr("烧录前擦除目标扇区"), cardFrame);
    m_optErase->setObjectName(QStringLiteral("jlinkOptErase"));
    m_optErase->setChecked(true);
    m_optVerify = new QCheckBox(tr("烧录后回读校验"), cardFrame);
    m_optVerify->setObjectName(QStringLiteral("jlinkOptVerify"));
    m_optVerify->setChecked(true);
    m_optReset = new QCheckBox(tr("完成后复位运行"), cardFrame);
    m_optReset->setObjectName(QStringLiteral("jlinkOptReset"));
    m_optReset->setChecked(true);
    m_optChipErase = new QCheckBox(tr("烧录前整片擦除"), cardFrame);
    m_optChipErase->setObjectName(QStringLiteral("jlinkOptChipErase"));
    m_optChipErase->setChecked(false);
    optsRow->addWidget(m_optErase);
    optsRow->addWidget(m_optVerify);
    optsRow->addWidget(m_optReset);
    optsRow->addWidget(m_optChipErase);
    optsRow->addStretch(1);
    cardLayout->addLayout(optsRow);

    m_chipEraseWarn = new QLabel(
        tr("已勾选整片擦除，烧录开始时将同时清空 Bootloader 与应用固件全部 512 KiB。"),
        cardFrame);
    m_chipEraseWarn->setObjectName(QStringLiteral("jlinkChipEraseWarn"));
    m_chipEraseWarn->setWordWrap(true);
    m_chipEraseWarn->hide();
    cardLayout->addWidget(m_chipEraseWarn);

    auto *btnRow = new QHBoxLayout;
    btnRow->setSpacing(8);
    m_flashBtn = new QPushButton(tr("开始烧录"), cardFrame);
    m_flashBtn->setObjectName(QStringLiteral("jlinkFlashButton"));
    m_flashBtn->setProperty("primary", true);
    m_flashBtn->setFixedSize(112, 34);
    btnRow->addWidget(m_flashBtn);
    btnRow->addStretch(1);
    cardLayout->addLayout(btnRow);

    // Refined status & progress panel
    m_progressPanel = new QFrame(cardFrame);
    m_progressPanel->setObjectName(QStringLiteral("jlinkProgressPanel"));
    auto *panelLayout = new QVBoxLayout(m_progressPanel);
    panelLayout->setContentsMargins(14, 12, 14, 12);
    panelLayout->setSpacing(10);

    m_stepper = new FlashStepperWidget(m_progressPanel);
    panelLayout->addWidget(m_stepper);

    auto *progMeta = new QHBoxLayout;
    m_progressPhase = new QLabel(m_progressPanel);
    m_progressPhase->setObjectName(QStringLiteral("jlinkProgressPhase"));
    m_progressStats = new QLabel(QStringLiteral("0%"), m_progressPanel);
    m_progressStats->setObjectName(QStringLiteral("jlinkProgressStats"));
    m_progressStats->setFont(monoFont());
    m_progressStats->setProperty("tone", "muted");
    progMeta->addWidget(m_progressPhase, 1);
    progMeta->addWidget(m_progressStats);
    panelLayout->addLayout(progMeta);

    m_progressBar = new FlashProgressBarWidget(m_progressPanel);
    panelLayout->addWidget(m_progressBar);
    updateProgressPhase(tr("就绪"), QStringLiteral("idle"));

    m_resultBanner = new QFrame(m_progressPanel);
    m_resultBanner->setObjectName(QStringLiteral("jlinkResultBanner"));
    auto *resLayout = new QHBoxLayout(m_resultBanner);
    resLayout->setContentsMargins(10, 6, 10, 6);
    resLayout->setSpacing(8);
    m_resultLabel = new QLabel(m_resultBanner);
    m_resultLabel->setWordWrap(true);
    m_resultLabel->setTextFormat(Qt::PlainText);
    m_resultAction1 = new QPushButton(m_resultBanner);
    m_resultAction1->hide();
    m_resultAction2 = new QPushButton(m_resultBanner);
    m_resultAction2->hide();
    resLayout->addWidget(m_resultLabel, 1);
    resLayout->addWidget(m_resultAction1);
    resLayout->addWidget(m_resultAction2);
    m_resultBanner->hide();
    panelLayout->addWidget(m_resultBanner);

    cardLayout->addWidget(m_progressPanel);

    connect(m_optChipErase, &QCheckBox::toggled, this, &JLinkFlasherWidget::refreshActionButtons);
    connect(m_flashBtn, &QPushButton::clicked, this, [this] {
        if (m_service->isBusy()) {
            if (m_cancelPending)
                return;
            m_cancelPending = true;
            m_flashBtn->setEnabled(false);
            m_flashBtn->setText(tr("停止中…"));
            updateProgressPhase(tr("正在停止当前操作…"), QStringLiteral("warn"));
            appendLog(QStringLiteral("WARN"), tr("已请求停止当前操作，将在当前原子步骤完成后停止。"));
            m_service->cancelOperation();
            return;
        }
        startFlashAction();
    });
    connect(m_resultAction1, &QPushButton::clicked, this, [this] {
        if (m_resultCb1) m_resultCb1();
    });
    connect(m_resultAction2, &QPushButton::clicked, this, [this] {
        if (m_resultCb2) m_resultCb2();
    });
}

void JLinkFlasherWidget::buildConsoleCard(QWidget *parent)
{
    auto *cardLayout = FluentUI::card(tr("日志与内存查看"), parent);
    auto *cardFrame = cardLayout->parentWidget();
    cardFrame->setObjectName(QStringLiteral("jlinkConsoleCard"));
    cardLayout->takeAt(0)->widget()->hide();

    m_consoleTabs = new QTabWidget(cardFrame);
    m_consoleTabs->setObjectName(QStringLiteral("jlinkConsoleTabs"));

    // Tab 1: Logs
    auto *logPage = new QWidget(m_consoleTabs);
    auto *logLayout = new QVBoxLayout(logPage);
    logLayout->setContentsMargins(8, 8, 8, 8);
    logLayout->setSpacing(8);
    auto *logTools = new QHBoxLayout;
    logTools->setSpacing(8);
    m_logFilter = new QComboBox(logPage);
    m_logFilter->setObjectName(QStringLiteral("jlinkLogFilter"));
    m_logFilter->addItem(tr("全部"), QStringLiteral("all"));
    m_logFilter->addItem(tr("仅警告与错误"), QStringLiteral("warn"));
    m_logFilter->setFixedHeight(36);
    m_copyLogBtn = new QPushButton(tr("复制"), logPage);
    m_copyLogBtn->setObjectName(QStringLiteral("jlinkCopyLogButton"));
    m_exportLogBtn = new QPushButton(tr("导出"), logPage);
    m_exportLogBtn->setObjectName(QStringLiteral("jlinkExportLogButton"));
    m_clearLogBtn = new QPushButton(tr("清空"), logPage);
    m_clearLogBtn->setObjectName(QStringLiteral("jlinkClearLogButton"));
    logTools->addStretch(1);
    logTools->addWidget(m_logFilter);
    for (QPushButton *b : {m_copyLogBtn, m_exportLogBtn, m_clearLogBtn}) {
        b->setFixedSize(68, 36);
        logTools->addWidget(b);
    }
    logLayout->addLayout(logTools);

    m_logView = new QPlainTextEdit(logPage);
    m_logView->setObjectName(QStringLiteral("jlinkLogView"));
    m_logView->setReadOnly(true);
    m_logView->setFont(monoFont());
    m_logView->setMinimumHeight(180);
    m_logView->setMaximumBlockCount(1200);
    logLayout->addWidget(m_logView, 1);
    m_consoleTabs->addTab(logPage, tr("日志"));

    // Tab 2: Hex View
    auto *hexPage = new QWidget(m_consoleTabs);
    auto *hexLayout = new QVBoxLayout(hexPage);
    hexLayout->setContentsMargins(8, 8, 8, 8);
    hexLayout->setSpacing(8);

    auto *hexTools = new QHBoxLayout;
    hexTools->setSpacing(6);
    m_hexSourceCombo = new QComboBox(hexPage);
    m_hexSourceCombo->setObjectName(QStringLiteral("jlinkHexSourceCombo"));
    m_hexSourceCombo->addItem(tr("Bootloader 镜像"), QStringLiteral("bl"));
    m_hexSourceCombo->addItem(tr("应用固件镜像"), QStringLiteral("app"));
    m_hexSourceCombo->setFixedHeight(36);
    m_hexAddrEdit = new QLineEdit(QStringLiteral("0x08000000"), hexPage);
    m_hexAddrEdit->setObjectName(QStringLiteral("jlinkHexAddrEdit"));
    m_hexAddrEdit->setFont(monoFont());
    m_hexAddrEdit->setMaximumWidth(130);
    m_hexAddrEdit->setFixedHeight(36);
    m_hexJumpBtn = new QPushButton(tr("跳转"), hexPage);
    m_hexJumpBtn->setFixedHeight(36);
    m_hexVecBtn = new QPushButton(tr("向量表"), hexPage);
    m_hexVecBtn->setFixedHeight(36);
    m_hexTailBtn = new QPushButton(tr("尾部"), hexPage);
    m_hexTailBtn->setFixedHeight(36);
    m_hexDiffBtn = new QPushButton(tr("差异处"), hexPage);
    m_hexDiffBtn->setObjectName(QStringLiteral("jlinkHexDiffButton"));
    m_hexDiffBtn->setFixedHeight(36);
    m_hexDiffBtn->hide();
    hexTools->addWidget(m_hexSourceCombo);
    hexTools->addWidget(m_hexAddrEdit);
    hexTools->addWidget(m_hexJumpBtn);
    hexTools->addWidget(m_hexVecBtn);
    hexTools->addWidget(m_hexTailBtn);
    hexTools->addWidget(m_hexDiffBtn);
    hexTools->addStretch(1);
    hexLayout->addLayout(hexTools);

    m_hexView = new QPlainTextEdit(hexPage);
    m_hexView->setObjectName(QStringLiteral("jlinkHexView"));
    m_hexView->setReadOnly(true);
    m_hexView->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_hexView->setFont(monoFont());
    m_hexView->setMinimumHeight(200);
    hexLayout->addWidget(m_hexView, 1);

    auto *pager = new QHBoxLayout;
    m_hexInfo = new QLabel(QStringLiteral("—"), hexPage);
    m_hexInfo->setFont(monoFont());
    m_hexInfo->setProperty("tone", "muted");
    m_hexPrevBtn = new QPushButton(tr("‹ 上一页"), hexPage);
    m_hexPrevBtn->setObjectName(QStringLiteral("jlinkHexPrevButton"));
    m_hexPrevBtn->setFixedHeight(32);
    m_hexNextBtn = new QPushButton(tr("下一页 ›"), hexPage);
    m_hexNextBtn->setObjectName(QStringLiteral("jlinkHexNextButton"));
    m_hexNextBtn->setFixedHeight(32);
    pager->addWidget(m_hexInfo, 1);
    pager->addWidget(m_hexPrevBtn);
    pager->addWidget(m_hexNextBtn);
    hexLayout->addLayout(pager);
    m_consoleTabs->addTab(hexPage, tr("十六进制查看"));

    cardLayout->addWidget(m_consoleTabs);

    connect(m_logFilter, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &JLinkFlasherWidget::renderLogs);
    connect(m_clearLogBtn, &QPushButton::clicked, this, [this] {
        m_logs.clear();
        renderLogs();
    });
    connect(m_copyLogBtn, &QPushButton::clicked, this, [this] {
        QStringList lines;
        for (const auto &entry : m_logs)
            lines.append(QStringLiteral("%1 [%2] %3").arg(entry.timestamp, entry.level, entry.message));
        if (auto *cb = QGuiApplication::clipboard())
            cb->setText(lines.join(QLatin1Char('\n')));
    });
    connect(m_exportLogBtn, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(
            this, tr("导出烧录日志"), QStringLiteral("jlink_flash_log.txt"),
            tr("文本文件 (*.txt)"), nullptr, dialogOptions(m_useNativeDialogs));
        if (path.isEmpty())
            return;
        QStringList lines;
        lines.reserve(m_logs.size());
        for (const auto &entry : m_logs)
            lines.append(QStringLiteral("%1 [%2] %3").arg(entry.timestamp, entry.level, entry.message));
        QByteArray payload = lines.join(QLatin1Char('\n')).toUtf8();
        if (!payload.isEmpty())
            payload.append('\n');
        QString err;
        if (!saveBytesAtomically(path, payload, &err)) {
            appendLog(QStringLiteral("ERR"), tr("导出日志失败：%1").arg(err));
            QMessageBox::warning(this, tr("导出失败"), tr("无法写入日志文件：%1").arg(err));
            return;
        }
        appendLog(QStringLiteral("OK"), tr("已导出烧录日志：%1").arg(QDir::toNativeSeparators(path)));
    });

    connect(m_hexSourceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        m_hexOffset = 0;
        renderHex();
    });
    connect(m_hexPrevBtn, &QPushButton::clicked, this, [this] {
        m_hexOffset = qMax(0, m_hexOffset - kHexPageBytes);
        renderHex();
    });
    connect(m_hexNextBtn, &QPushButton::clicked, this, [this] {
        m_hexOffset += kHexPageBytes;
        renderHex();
    });
    connect(m_hexVecBtn, &QPushButton::clicked, this, [this] {
        m_hexOffset = 0;
        renderHex();
    });
    connect(m_hexTailBtn, &QPushButton::clicked, this, [this] {
        const QString src = m_hexSourceCombo->currentData().toString();
        const qsizetype len = slotUi(src == QLatin1String("bl") ? FirmwareImage::Slot::Bootloader : FirmwareImage::Slot::Application).image.data.size();
        m_hexOffset = len > 0 ? qMax(0, static_cast<int>(len - kHexPageBytes)) : 0;
        renderHex();
    });
    connect(m_hexDiffBtn, &QPushButton::clicked, this, &JLinkFlasherWidget::jumpToVerifyMismatch);
    connect(m_hexJumpBtn, &QPushButton::clicked, this, [this] {
        const QString src = m_hexSourceCombo->currentData().toString();
        const auto &su = slotUi(src == QLatin1String("bl") ? FirmwareImage::Slot::Bootloader : FirmwareImage::Slot::Application);
        const quint32 base = su.image.base;
        const qsizetype len = su.image.data.size();
        if (len <= 0)
            return;
        bool ok = false;
        QString txt = m_hexAddrEdit->text().trimmed();
        if (txt.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive))
            txt = txt.mid(2);
        const quint32 addr = txt.toUInt(&ok, 16);
        if (!ok || addr < base || quint64(addr) >= quint64(base) + static_cast<quint64>(len))
            return;
        m_hexOffset = static_cast<int>(((addr - base) / kHexPageBytes) * kHexPageBytes);
        renderHex();
    });
}

void JLinkFlasherWidget::wireService()
{
    connect(m_service.get(), &JLinkFlasherService::logEmitted, this, &JLinkFlasherWidget::appendLog);
    connect(m_service.get(), &JLinkFlasherService::environmentUpdated, this,
            [this](const JLinkTargetInfo &info, const QVector<JLinkProbeInfo> &probes, const QString &error) {
                m_target = info;
                m_probes = probes;
                if (!error.isEmpty())
                    showConnNotice(m_target.dllLoaded ? QStringLiteral("warn") : QStringLiteral("err"), error);
                else
                    showConnNotice({}, {});
                refreshConnectionUi();
            });
    connect(m_service.get(), &JLinkFlasherService::targetUpdated, this, [this](const JLinkTargetInfo &info) {
        m_target = info;
        if (info.connected)
            showConnNotice({}, {});
        refreshConnectionUi();
    });
    connect(m_service.get(), &JLinkFlasherService::busyChanged, this, [this](bool busy) {
        m_lastOpBusy = busy;
        refreshConnectionUi();
        refreshSlotUi(FirmwareImage::Slot::Bootloader);
        refreshSlotUi(FirmwareImage::Slot::Application);
        refreshActionButtons();
    });
    connect(m_service.get(), &JLinkFlasherService::stepChanged, this, [this](const QString &step, const QString &state) {
        if (m_stepper)
            m_stepper->setStepStateById(step, state);
    });
    connect(m_service.get(), &JLinkFlasherService::progressChanged, this,
            [this](int percent, const QString &phase, const QString &stats) {
                const int pct = qBound(0, percent, 100);
                m_progressBar->setValue(pct);
                if (m_service->isBusy())
                    m_progressBar->setTone(QStringLiteral("active"));
                if (!phase.isEmpty())
                    updateProgressPhase(phase, m_service->isBusy() ? QStringLiteral("accent") : m_progressTone);
                if (!stats.isEmpty())
                    m_progressStats->setText(QStringLiteral("%1%  ·  %2").arg(pct).arg(stats));
                else
                    m_progressStats->setText(QStringLiteral("%1%").arg(pct));
            });
    connect(m_service.get(), &JLinkFlasherService::slotStatusChanged, this,
            [this](FirmwareImage::Slot slot, const QString &status) {
                auto &su = slotUi(slot);
                if (status == QLatin1String("reset"))
                    su.status = su.image.ok && su.image.validation.ok ? QStringLiteral("ready") : QString();
                else
                    su.status = status;
                refreshSlotUi(slot);
            });
    connect(m_service.get(), &JLinkFlasherService::verifyFinished, this, [this](const JLinkVerifyResult &res) {
        m_lastVerify = res;
        m_hexDiffBtn->setVisible(res.hasMismatch);
        if (res.hasMismatch) {
            showResult(QStringLiteral("err"), res.error,
                       tr("定位差异"), [this] { jumpToVerifyMismatch(); });
        }
    });
    connect(m_service.get(), &JLinkFlasherService::operationFinished, this,
            [this](const QString &op, bool ok, bool cancelled, const QString &summary, const QString &tone) {
                if (op == QLatin1String("connect") && !ok)
                    showConnNotice(QStringLiteral("err"), summary);
                if (cancelled) {
                    const QString msg = summary.isEmpty() ? tr("已停止") : summary;
                    updateProgressPhase(tr("已停止"), QStringLiteral("warn"));
                    m_progressBar->setTone(QStringLiteral("warn"));
                    showResult(QStringLiteral("warn"), msg);
                } else if (!ok && m_lastVerify.hasMismatch) {
                    updateProgressPhase(tr("校验未通过"), QStringLiteral("err"));
                    m_progressBar->setTone(QStringLiteral("err"));
                    showResult(QStringLiteral("err"), summary,
                               tr("定位差异"), [this] { jumpToVerifyMismatch(); });
                } else if (!ok) {
                    updateProgressPhase(tr("操作失败"), QStringLiteral("err"));
                    m_progressBar->setTone(QStringLiteral("err"));
                    if (!summary.isEmpty())
                        showResult(tone.isEmpty() ? QStringLiteral("err") : tone, summary);
                } else {
                    m_resultBanner->hide();
                    m_progressBar->setTone(QStringLiteral("ok"));
                    QString doneText;
                    if (op == QLatin1String("flash")) {
                        doneText = summary.startsWith(tr("烧录完成"))
                            ? summary
                            : (summary.isEmpty() ? tr("烧录完成") : tr("烧录完成 · %1").arg(summary));
                    } else {
                        doneText = summary.isEmpty() ? tr("已完成") : summary;
                    }
                    updateProgressPhase(doneText, QStringLiteral("ok"));
                }
                refreshConnectionUi();
            });
}

void JLinkFlasherWidget::refreshEnvironment()
{
    m_service->refreshEnvironment(m_customDllPath);
}

bool JLinkFlasherWidget::loadFirmwareFile(FirmwareImage::Slot slot, const QString &filePath)
{
    auto &su = slotUi(slot);
    const FirmwareImage::ParsedImage parsed = FirmwareImage::parseFile(filePath, slot);
    su.image = parsed;
    if (!parsed.ok) {
        su.status = QStringLiteral("error");
        appendLog(QStringLiteral("ERR"), tr("载入 %1 失败（%2）：%3")
                                             .arg(FirmwareImage::slotSpec(slot).label,
                                                  parsed.fileName,
                                                  parsed.error));
    } else if (!parsed.validation.ok) {
        su.status = QStringLiteral("error");
        appendLog(QStringLiteral("ERR"), tr("%1 镜像校验未通过（%2）：%3")
                                             .arg(FirmwareImage::slotSpec(slot).label,
                                                  parsed.fileName,
                                                  parsed.validation.issues.join(QStringLiteral("；"))));
    } else {
        su.status = QStringLiteral("ready");
        appendLog(QStringLiteral("OK"), tr("载入 %1 镜像：%2（%3，%4，CRC-32 %5）")
                                            .arg(FirmwareImage::slotSpec(slot).label,
                                                 parsed.fileName,
                                                 parsed.format,
                                                 FirmwareImage::formatByteSize(static_cast<quint64>(parsed.data.size())),
                                                 parsed.crc32Hex));
    }
    refreshSlotUi(slot);
    if (m_consoleTabs->currentIndex() == 1)
        renderHex();
    return parsed.ok && parsed.validation.ok;
}

void JLinkFlasherWidget::clearSlot(FirmwareImage::Slot slot)
{
    auto &su = slotUi(slot);
    su.image = {};
    su.status.clear();
    if (m_lastVerify.hasMismatch && m_lastVerify.slot == slot) {
        m_lastVerify = {};
        m_hexDiffBtn->hide();
    }
    refreshSlotUi(slot);
    if (m_consoleTabs->currentIndex() == 1)
        renderHex();
}

void JLinkFlasherWidget::pickFirmwareFile(FirmwareImage::Slot slot)
{
    const QString title = slot == FirmwareImage::Slot::Bootloader
        ? tr("选择 Bootloader 固件文件")
        : tr("选择应用固件文件");
    const QString path = QFileDialog::getOpenFileName(
        this, title, {},
        tr("固件镜像 (*.bin *.hex *.ihex *.elf *.axf);;所有文件 (*.*)"),
        nullptr, dialogOptions(m_useNativeDialogs));
    if (!path.isEmpty())
        loadFirmwareFile(slot, path);
}

QVector<JLinkFlashTask> JLinkFlasherWidget::selectedValidTasks() const
{
    QVector<JLinkFlashTask> out;
    for (const auto &su : m_slots) {
        if (!su.enabled || !su.image.ok || !su.image.validation.ok)
            continue;
        const auto spec = FirmwareImage::slotSpec(su.slot);
        out.push_back({su.slot, spec.base, spec.partitionSize, su.image.data, su.image.crc32Hex});
    }
    return out;
}

bool JLinkFlasherWidget::hasInvalidEnabledSlot() const
{
    for (const auto &su : m_slots) {
        if (!su.enabled)
            continue;
        if (!su.image.error.isEmpty())
            return true;
        if (su.image.ok && !su.image.validation.ok)
            return true;
    }
    return false;
}

int JLinkFlasherWidget::selectedSpeedKhz() const
{
    return m_speedCombo->currentData().toInt() > 0 ? m_speedCombo->currentData().toInt() : 4000;
}

void JLinkFlasherWidget::refreshConnectionUi()
{
    const bool busy = m_service->isBusy();
    const bool custom = !m_customDllPath.trimmed().isEmpty();
    const QString pathText = !m_target.dllPath.isEmpty()
        ? m_target.dllPath
        : tr("未找到 JLink_x64.dll");
    m_dllPathEdit->setText(pathText);
    m_dllPathEdit->setToolTip(pathText);

    {
        const QSignalBlocker block(m_probeCombo);
        m_probeCombo->clear();
        if (!m_target.dllLoaded) {
            m_probeCombo->addItem(tr("需先配置动态库"), 0u);
            m_probeCombo->setEnabled(false);
        } else if (m_probes.isEmpty()) {
            m_probeCombo->addItem(tr("未检测到探头"), 0u);
            m_probeCombo->setEnabled(false);
        } else {
            int selIdx = 0;
            for (int i = 0; i < m_probes.size(); ++i) {
                m_probeCombo->addItem(m_probes[i].displayText(), m_probes[i].serialNumber);
                if (m_probes[i].serialNumber == m_selectedSn)
                    selIdx = i;
            }
            m_probeCombo->setCurrentIndex(selIdx);
            m_selectedSn = m_probes[selIdx].serialNumber;
            m_probeCombo->setEnabled(!busy && !m_target.connected);
        }
    }

    m_speedCombo->setEnabled(!busy && !m_target.connected);
    m_dllConfigBtn->setEnabled(!busy);
    m_refreshProbesBtn->setEnabled(!busy);

    QString pillText;
    if (busy) {
        m_connPillState = QStringLiteral("busy");
        pillText = tr("执行中");
    } else if (m_target.connected) {
        m_connPillState = QStringLiteral("ok");
        pillText = tr("已连接 · %1 kHz").arg(m_target.speedKhz);
    } else if (!m_target.dllLoaded) {
        m_connPillState = QStringLiteral("err");
        pillText = tr("未加载 DLL");
    } else {
        m_connPillState = QStringLiteral("idle");
        pillText = tr("未连接");
    }
    styleStatusDot(m_connPill, pillText, m_connPillState);

    if (m_target.dllLoaded && !m_target.dllVersion.isEmpty()) {
        m_infoDllVer->setText(QStringLiteral("%1 · %2")
                                  .arg(m_target.dllVersion, custom ? tr("自定义") : tr("自动")));
    } else {
        m_infoDllVer->setText(tr("未加载"));
    }
    if (m_target.connected) {
        const double volts = m_target.vtrefMv / 1000.0;
        m_infoVtref->setText(QStringLiteral("%1 V").arg(QString::number(volts, 'f', 2)));
        m_infoVtref->setStyleSheet(QStringLiteral("color:%1;")
                                       .arg(toneFg(volts < 1.8 ? QStringLiteral("err") : QStringLiteral("ok"),
                                                   qApp->palette(), isDarkPalette(qApp->palette())).name()));
        m_infoDpid->setText(QStringLiteral("%1 · Cortex-M4").arg(FirmwareImage::formatHexAddress(m_target.dpid)));
        m_infoFw->setText(m_target.firmwareString.isEmpty() ? QStringLiteral("—") : m_target.firmwareString);
        m_infoFw->setToolTip(m_target.firmwareString);
        m_infoTargetState->setText(m_target.halted ? tr("已暂停") : tr("运行中"));
        m_infoTargetState->setStyleSheet(QStringLiteral("color:%1;")
                                             .arg(toneFg(m_target.halted ? QStringLiteral("warn") : QStringLiteral("ok"),
                                                         qApp->palette(), isDarkPalette(qApp->palette())).name()));
    } else {
        m_infoVtref->setText(QStringLiteral("—"));
        m_infoVtref->setStyleSheet({});
        m_infoDpid->setText(QStringLiteral("—"));
        m_infoFw->setText(QStringLiteral("—"));
        m_infoFw->setToolTip({});
        m_infoTargetState->setText(tr("未连接"));
        m_infoTargetState->setStyleSheet({});
    }

    m_connectBtn->setEnabled(!busy && !m_target.connected);
    m_disconnectBtn->setEnabled(!busy && m_target.connected);
    m_goBtn->setEnabled(!busy && m_target.connected);
    refreshActionButtons();
}

void JLinkFlasherWidget::refreshSlotUi(FirmwareImage::Slot slot)
{
    SlotUi &su = slotUi(slot);
    const auto spec = FirmwareImage::slotSpec(slot);
    const bool busy = m_service->isBusy();
    const QPalette pal = qApp->palette();
    const bool dark = isDarkPalette(pal);

    su.enableCheck->setEnabled(!busy);
    su.pickBtn->setEnabled(!busy);
    su.clearBtn->setEnabled(!busy && (su.image.ok || !su.image.error.isEmpty()));

    const bool hasErr = !su.image.error.isEmpty() || (su.image.ok && !su.image.validation.ok);
    const QColor border = hasErr
        ? toneFg(QStringLiteral("err"), pal, dark)
        : pal.color(QPalette::Mid);
    su.card->setStyleSheet(
        QStringLiteral("#%1 { background:%2; border:1px solid %3; border-radius:7px; }")
            .arg(su.card->objectName(), pal.color(QPalette::Window).name(), border.name()));
    su.dropZone->setStyleSheet(
        QStringLiteral("#%1 { background:%2; border:1px dashed %3; border-radius:6px; }")
            .arg(su.dropZone->objectName(), pal.color(QPalette::Base).name(), pal.color(QPalette::Mid).name()));

    if (!su.image.error.isEmpty()) {
        su.errorLabel->setText(su.image.error);
        styleBanner(su.errorLabel, QStringLiteral("err"));
        su.errorLabel->show();
    } else if (su.image.ok && !su.image.validation.ok) {
        su.errorLabel->setText(su.image.validation.issues.join(QStringLiteral("；")));
        styleBanner(su.errorLabel, QStringLiteral("err"));
        su.errorLabel->show();
    } else {
        su.errorLabel->hide();
    }

    if (!su.image.ok) {
        su.fileLabel->setText(tr("拖入 .bin / .hex / .elf"));
        su.fileLabel->setToolTip({});
        auto lf = su.fileLabel->font();
        lf.setWeight(QFont::Normal);
        su.fileLabel->setFont(lf);
        su.fileLabel->setStyleSheet(QStringLiteral("color:%1;").arg(pal.color(QPalette::PlaceholderText).name()));
        su.vectorVal->setText(QStringLiteral("—"));
        su.vectorVal->setToolTip({});
        su.vectorVal->setStyleSheet({});
        su.crcVal->setText(QStringLiteral("—"));
        su.crcVal->setToolTip({});
    } else {
        const quint64 size = static_cast<quint64>(su.image.data.size());
        const QString rangeStr = size > 0
            ? QStringLiteral("%1 – %2")
                  .arg(FirmwareImage::formatHexAddress(su.image.base),
                       FirmwareImage::formatHexAddress(su.image.base + static_cast<quint32>(size - 1)))
            : QStringLiteral("—");
        const QString detailTip = tr("%1\n大小：%2\n地址：%3\nSHA-256：%4")
            .arg(su.image.filePath.isEmpty() ? su.image.fileName : QDir::toNativeSeparators(su.image.filePath),
                 FirmwareImage::formatByteSize(size),
                 rangeStr,
                 su.image.sha256Hex);
        auto lf = su.fileLabel->font();
        lf.setWeight(QFont::DemiBold);
        su.fileLabel->setFont(lf);
        su.fileLabel->setStyleSheet(QStringLiteral("color:%1;").arg(pal.color(QPalette::Text).name()));
        const int maxLabelW = qMax(80, su.fileLabel->width() > 20 ? su.fileLabel->width() : 280);
        su.fileLabel->setText(QFontMetrics(lf).elidedText(su.image.fileName, Qt::ElideMiddle, maxLabelW));
        su.fileLabel->setToolTip(detailTip);
        if (su.image.validation.hasVectors) {
            const bool ok = su.image.validation.ok;
            const QString txt = QStringLiteral("%1 · SP %2 · Reset %3")
                .arg(ok ? tr("有效") : tr("异常"),
                     FirmwareImage::formatHexAddress(su.image.validation.sp),
                     FirmwareImage::formatHexAddress(su.image.validation.resetHandler));
            su.vectorVal->setText(txt);
            su.vectorVal->setToolTip(txt);
            su.vectorVal->setStyleSheet(QStringLiteral("color:%1; font-weight:600;")
                                            .arg(toneFg(ok ? QStringLiteral("ok") : QStringLiteral("err"), pal, dark).name()));
        } else {
            su.vectorVal->setText(tr("无有效向量表"));
            su.vectorVal->setStyleSheet(QStringLiteral("color:%1; font-weight:600;")
                                            .arg(toneFg(QStringLiteral("err"), pal, dark).name()));
        }
        su.crcVal->setText(su.image.crc32Hex);
        su.crcVal->setToolTip(tr("SHA-256：%1\n大小：%2\n地址：%3")
                                  .arg(su.image.sha256Hex, FirmwareImage::formatByteSize(size), rangeStr));
    }

    refreshFlashMap();
    refreshActionButtons();
}

void JLinkFlasherWidget::refreshFlashMap()
{
    if (!m_flashMap)
        return;
    const auto makeSeg = [](const SlotUi &su, QString *tipOut) -> FlashMapBarWidget::SegState {
        const auto spec = FirmwareImage::slotSpec(su.slot);
        const QString title = su.slot == FirmwareImage::Slot::Bootloader
            ? QObject::tr("Bootloader") : QObject::tr("应用固件");
        FlashMapBarWidget::SegState seg;
        if (!su.image.ok) {
            seg.fraction = 0.0;
            seg.label = QStringLiteral("%1 · %2").arg(title, QObject::tr("未选择"));
            if (tipOut) {
                *tipOut = QObject::tr("%1（%2 – %3，%4）：未选择镜像")
                    .arg(title,
                         FirmwareImage::formatHexAddress(spec.base),
                         FirmwareImage::formatHexAddress(spec.base + spec.maxSize - 1),
                         FirmwareImage::formatByteSize(spec.maxSize));
            }
            return seg;
        }
        const qreal size = static_cast<qreal>(su.image.data.size());
        seg.fraction = size / spec.partitionSize;
        const double maxPct = (size * 100.0) / spec.maxSize;
        if (!su.enabled) seg.status = QStringLiteral("disabled");
        else if (!su.image.validation.ok || su.status == QLatin1String("error")) seg.status = QStringLiteral("error");
        else seg.status = su.status;
        const QString prefix = seg.status == QLatin1String("verified") ? QStringLiteral("✓ ") : QString();
        seg.label = QStringLiteral("%1%2 · %3 KiB (%4%)")
            .arg(prefix,
                 title,
                 QString::number(size / 1024.0, 'f', 1),
                 QString::number(maxPct, 'f', 1));
        if (tipOut) {
            const quint64 byteLen = static_cast<quint64>(su.image.data.size());
            *tipOut = QObject::tr("%1：%2\n  范围：%3 – %4  |  占用：%5 / %6（%7%）")
                .arg(title,
                     su.image.fileName,
                     FirmwareImage::formatHexAddress(su.image.base),
                     FirmwareImage::formatHexAddress(su.image.base + static_cast<quint32>(byteLen > 0 ? byteLen - 1 : 0)),
                     FirmwareImage::formatByteSize(byteLen),
                     FirmwareImage::formatByteSize(spec.maxSize),
                     QString::number(maxPct, 'f', 1));
        }
        return seg;
    };
    QString tipBl, tipApp;
    const auto blSeg = makeSeg(m_slots[0], &tipBl);
    const auto appSeg = makeSeg(m_slots[1], &tipApp);
    m_flashMap->setSegments(blSeg, appSeg);
    m_flashMap->setToolTip(tipBl + QLatin1Char('\n') + tipApp);
}

void JLinkFlasherWidget::refreshActionButtons()
{
    const bool busy = m_service->isBusy();
    const auto tasks = selectedValidTasks();
    const bool invalidEnabled = hasInvalidEnabledSlot();
    const int enabledCount = (m_slots[0].enabled ? 1 : 0) + (m_slots[1].enabled ? 1 : 0);

    if (busy) {
        m_flashBtn->setProperty("primary", false);
        m_flashBtn->setText(m_cancelPending ? tr("停止中…") : tr("停止烧录"));
        m_flashBtn->setEnabled(!m_cancelPending);
    } else {
        m_cancelPending = false;
        m_flashBtn->setProperty("primary", true);
        m_flashBtn->setText(tr("开始烧录"));
        m_flashBtn->setEnabled(!tasks.isEmpty() && !invalidEnabled && enabledCount > 0);
    }
    m_flashBtn->style()->unpolish(m_flashBtn);
    m_flashBtn->style()->polish(m_flashBtn);

    const bool chipErase = m_optChipErase->isChecked();
    m_optErase->setEnabled(!busy && !chipErase);
    m_optVerify->setEnabled(!busy);
    m_optReset->setEnabled(!busy);
    m_optChipErase->setEnabled(!busy);
    m_chipEraseWarn->setVisible(chipErase);
    if (chipErase)
        styleBanner(m_chipEraseWarn, QStringLiteral("warn"));
}

void JLinkFlasherWidget::resetStepper()
{
    if (m_stepper)
        m_stepper->reset();
}

void JLinkFlasherWidget::refreshStepper()
{
    if (m_stepper)
        m_stepper->update();
}

void JLinkFlasherWidget::updateProgressPhase(const QString &text, const QString &tone)
{
    m_progressPhaseText = text;
    m_progressTone = tone;
    if (m_progressPhase) {
        styleStatusDot(m_progressPhase, text, tone);
        m_progressPhase->setProperty("plainText", text);
    }
}

void JLinkFlasherWidget::showConnNotice(const QString &tone, const QString &text)
{
    m_connNoticeTone = tone;
    if (text.isEmpty()) {
        m_connNotice->hide();
        m_connNotice->clear();
        return;
    }
    m_connNotice->setText(text);
    styleBanner(m_connNotice, tone);
    m_connNotice->show();
}

void JLinkFlasherWidget::showResult(const QString &tone, const QString &text,
                                    const QString &action1, std::function<void()> cb1,
                                    const QString &action2, std::function<void()> cb2)
{
    m_resultTone = tone;
    m_resultLabel->setText(text);
    m_resultCb1 = std::move(cb1);
    m_resultCb2 = std::move(cb2);
    if (!action1.isEmpty()) {
        m_resultAction1->setText(action1);
        m_resultAction1->show();
    } else {
        m_resultAction1->hide();
    }
    if (!action2.isEmpty()) {
        m_resultAction2->setText(action2);
        m_resultAction2->show();
    } else {
        m_resultAction2->hide();
    }
    styleBanner(m_resultBanner, tone);
    m_resultBanner->show();
}

void JLinkFlasherWidget::appendLog(const QString &level, const QString &message)
{
    m_logs.append({QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")), level, message});
    if (m_logs.size() > 1000)
        m_logs.removeFirst();
    const QString filter = m_logFilter->currentData().toString();
    if (filter == QLatin1String("warn") && level != QLatin1String("WARN") && level != QLatin1String("ERR"))
        return;
    m_logView->appendPlainText(QStringLiteral("%1 [%2] %3").arg(m_logs.last().timestamp, level, message));
}

void JLinkFlasherWidget::renderLogs()
{
    const QString filter = m_logFilter->currentData().toString();
    QStringList lines;
    for (const auto &entry : m_logs) {
        if (filter == QLatin1String("warn")
            && entry.level != QLatin1String("WARN")
            && entry.level != QLatin1String("ERR")) {
            continue;
        }
        lines.append(QStringLiteral("%1 [%2] %3").arg(entry.timestamp, entry.level, entry.message));
    }
    m_logView->setPlainText(lines.join(QLatin1Char('\n')));
    QTextCursor c = m_logView->textCursor();
    c.movePosition(QTextCursor::End);
    m_logView->setTextCursor(c);
}

void JLinkFlasherWidget::renderHex()
{
    const QString src = m_hexSourceCombo->currentData().toString();
    const auto &su = slotUi(src == QLatin1String("bl")
                                ? FirmwareImage::Slot::Bootloader
                                : FirmwareImage::Slot::Application);
    const QByteArray *data = (su.image.ok && !su.image.data.isEmpty()) ? &su.image.data : nullptr;
    const quint32 base = su.image.base;
    const QString label = FirmwareImage::slotSpec(su.slot).label + QStringLiteral(" · ") + su.image.fileName;

    if (!data) {
        m_hexView->setPlainText(tr("该槽位未加载固件镜像。"));
        m_hexInfo->setText(QStringLiteral("—"));
        m_hexPrevBtn->setEnabled(false);
        m_hexNextBtn->setEnabled(false);
        return;
    }

    const int maxOff = qMax(0, static_cast<int>((data->size() - 1) / kHexPageBytes) * kHexPageBytes);
    m_hexOffset = qBound(0, (m_hexOffset / 16) * 16, maxOff);
    const int end = qMin(static_cast<int>(data->size()), m_hexOffset + kHexPageBytes);
    const bool hasMismatch = m_lastVerify.hasMismatch;
    const quint32 mismatchAddr = hasMismatch ? m_lastVerify.mismatchAddr : 0;

    QString out;
    out += QStringLiteral("地址        +0 +1 +2 +3 +4 +5 +6 +7   +8 +9 +A +B +C +D +E +F   ASCII\n");
    out += QStringLiteral("--------------------------------------------------------------------------------\n");
    const auto *u = reinterpret_cast<const uchar *>(data->constData());
    for (int row = m_hexOffset; row < end; row += 16) {
        const quint32 addr = base + static_cast<quint32>(row);
        QString hexPart;
        QString ascPart;
        for (int i = 0; i < 16; ++i) {
            if (i == 8)
                hexPart += QLatin1String("  ");
            const int idx = row + i;
            if (idx >= data->size()) {
                hexPart += QLatin1String("   ");
                ascPart += QLatin1Char(' ');
            } else {
                const quint8 b = u[idx];
                const bool mark = hasMismatch && (base + static_cast<quint32>(idx) == mismatchAddr);
                hexPart += mark
                    ? QStringLiteral("[%1]").arg(b, 2, 16, QLatin1Char('0')).toUpper()
                    : QStringLiteral("%1 ").arg(b, 2, 16, QLatin1Char('0')).toUpper();
                ascPart += (b >= 0x20 && b <= 0x7E) ? QChar(b) : QLatin1Char('.');
            }
        }
        out += QStringLiteral("%1  %2  %3\n").arg(FirmwareImage::formatHexAddress(addr), hexPart, ascPart);
    }

    m_hexView->setPlainText(out);
    m_hexAddrEdit->setText(FirmwareImage::formatHexAddress(base + static_cast<quint32>(m_hexOffset)));
    m_hexInfo->setText(QStringLiteral("%1 · %2 – %3 / %4")
                           .arg(label,
                                FirmwareImage::formatHexAddress(base + static_cast<quint32>(m_hexOffset)),
                                FirmwareImage::formatHexAddress(base + static_cast<quint32>(end - 1)),
                                FirmwareImage::formatByteSize(static_cast<quint64>(data->size()))));
    m_hexPrevBtn->setEnabled(m_hexOffset > 0);
    m_hexNextBtn->setEnabled(end < data->size());
}

void JLinkFlasherWidget::jumpToVerifyMismatch()
{
    if (!m_lastVerify.hasMismatch)
        return;
    m_consoleTabs->setCurrentIndex(1);
    const int srcIdx = (m_lastVerify.slot == FirmwareImage::Slot::Bootloader) ? 0 : 1;
    m_hexSourceCombo->setCurrentIndex(srcIdx);
    const quint32 base = FirmwareImage::slotSpec(m_lastVerify.slot).base;
    m_hexOffset = static_cast<int>(((m_lastVerify.mismatchAddr - base) / kHexPageBytes) * kHexPageBytes);
    renderHex();
}

bool JLinkFlasherWidget::saveBytesAtomically(const QString &path, const QByteArray &data, QString *error)
{
    if (path.trimmed().isEmpty()) {
        if (error)
            *error = tr("保存路径为空。");
        return false;
    }
    const QFileInfo info(path);
    if (info.exists() && info.isDir()) {
        if (error)
            *error = tr("目标路径是目录：%1").arg(QDir::toNativeSeparators(path));
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    const qint64 written = file.write(data);
    if (written != data.size()) {
        const QString msg = file.errorString().isEmpty()
            ? tr("写入不完整（请求 %1 B，实际写入 %2 B）。").arg(data.size()).arg(written)
            : file.errorString();
        file.cancelWriting();
        if (error)
            *error = msg;
        return false;
    }
    if (!file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

void JLinkFlasherWidget::openDllConfigDialog()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("配置 J-Link 动态库路径"));
    dlg.setMinimumWidth(460);
    auto *layout = new QVBoxLayout(&dlg);
    auto *tip = new QLabel(tr("默认自动扫描程序目录（或 jlink/ 子目录）、环境变量 WIDETEMP_JLINK_DLL 以及 SEGGER 安装目录下的 JLink_x64.dll。"), &dlg);
    tip->setWordWrap(true);
    layout->addWidget(tip);

    auto *row = new QHBoxLayout;
    auto *edit = new QLineEdit(m_customDllPath, &dlg);
    edit->setObjectName(QStringLiteral("jlinkDllDialogEdit"));
    edit->setFont(monoFont());
    edit->setPlaceholderText(QStringLiteral("C:\\Program Files\\SEGGER\\JLink_V1012\\JLink_x64.dll"));
    auto *browse = new QPushButton(tr("浏览…"), &dlg);
    row->addWidget(edit, 1);
    row->addWidget(browse);
    layout->addLayout(row);

    connect(browse, &QPushButton::clicked, &dlg, [&] {
        const QString p = QFileDialog::getOpenFileName(
            &dlg, tr("选择 JLink_x64.dll"), edit->text(),
            tr("动态链接库 (*.dll);;所有文件 (*.*)"), nullptr, dialogOptions(m_useNativeDialogs));
        if (!p.isEmpty())
            edit->setText(QDir::toNativeSeparators(p));
    });

    auto *buttons = new QDialogButtonBox(&dlg);
    auto *autoBtn = buttons->addButton(tr("恢复自动发现"), QDialogButtonBox::ResetRole);
    auto *cancelBtn = buttons->addButton(tr("取消"), QDialogButtonBox::RejectRole);
    auto *saveBtn = buttons->addButton(tr("保存"), QDialogButtonBox::AcceptRole);
    saveBtn->setProperty("primary", true);
    cancelBtn->setDefault(false);
    saveBtn->setDefault(true);
    layout->addWidget(buttons);

    connect(autoBtn, &QPushButton::clicked, &dlg, [&] {
        edit->clear();
        dlg.accept();
    });
    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(saveBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() == QDialog::Accepted) {
        m_customDllPath = edit->text().trimmed();
        LocalPreferences::saveJlinkDllPath(m_customDllPath);
        refreshEnvironment();
    }
}

void JLinkFlasherWidget::startFlashAction()
{
    const auto tasks = selectedValidTasks();
    if (tasks.isEmpty())
        return;
    JLinkFlashOptions opts;
    opts.eraseSectors = m_optErase->isChecked();
    opts.verifyAfterProgram = m_optVerify->isChecked();
    opts.resetAndGo = m_optReset->isChecked();
    opts.chipErase = m_optChipErase->isChecked();

    if (opts.chipErase && tasks.size() < 2) {
        QMessageBox box(QMessageBox::Warning,
                        tr("确认整片擦除后烧录"),
                        tr("当前仅勾选了 %1，但已启用“烧录前整片擦除”，将同时清空另一分区。是否继续？")
                            .arg(FirmwareImage::slotSpec(tasks[0].slot).label),
                        QMessageBox::Yes | QMessageBox::Cancel, this);
        box.setTextFormat(Qt::PlainText);
        if (auto *yes = box.button(QMessageBox::Yes)) yes->setText(tr("继续烧录"));
        if (auto *cancel = box.button(QMessageBox::Cancel)) cancel->setText(tr("取消"));
        box.setDefaultButton(QMessageBox::Cancel);
        box.setEscapeButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Yes)
            return;
    }

    resetStepper();
    m_lastVerify = {};
    m_hexDiffBtn->hide();
    m_resultBanner->hide();
    m_service->runFlash(m_customDllPath, m_selectedSn, selectedSpeedKhz(), tasks, opts);
}

void JLinkFlasherWidget::applyResponsiveLayout(bool force)
{
    const bool narrow = width() < 920;
    if (!force && narrow == m_narrowLayout)
        return;
    m_narrowLayout = narrow;

    m_connGrid->removeWidget(m_connLeft);
    m_connGrid->removeWidget(m_connRight);
    if (narrow) {
        m_connGrid->addWidget(m_connLeft, 0, 0);
        m_connGrid->addWidget(m_connRight, 1, 0);
        m_connGrid->setColumnStretch(0, 1);
        m_connGrid->setColumnStretch(1, 0);
    } else {
        m_connGrid->addWidget(m_connLeft, 0, 0);
        m_connGrid->addWidget(m_connRight, 0, 1);
        m_connGrid->setColumnStretch(0, 3);
        m_connGrid->setColumnStretch(1, 2);
    }

    m_slotsGrid->removeWidget(m_slots[0].card);
    m_slotsGrid->removeWidget(m_slots[1].card);
    if (narrow) {
        m_slotsGrid->addWidget(m_slots[0].card, 0, 0);
        m_slotsGrid->addWidget(m_slots[1].card, 1, 0);
        m_slotsGrid->setColumnStretch(0, 1);
        m_slotsGrid->setColumnStretch(1, 0);
    } else {
        m_slotsGrid->addWidget(m_slots[0].card, 0, 0);
        m_slotsGrid->addWidget(m_slots[1].card, 0, 1);
        m_slotsGrid->setColumnStretch(0, 1);
        m_slotsGrid->setColumnStretch(1, 1);
    }
}

void JLinkFlasherWidget::applyThemeColors()
{
    const QPalette pal = qApp->palette();
    const bool dark = isDarkPalette(pal);
    if (m_connRight) {
        m_connRight->setStyleSheet(
            QStringLiteral("#jlinkTargetInfoBox { background:%1; border:0; border-radius:6px; }")
                .arg(pal.color(QPalette::Window).name()));
    }
    if (m_progressPanel) {
        m_progressPanel->setStyleSheet(
            QStringLiteral("#jlinkProgressPanel { background:%1; border:1px solid %2; border-radius:6px; }")
                .arg(pal.color(QPalette::Window).name(), pal.color(QPalette::Mid).name()));
    }
    const auto styleSwatch = [](QFrame *swatch, const QColor &c) {
        if (swatch)
            swatch->setStyleSheet(QStringLiteral("background:%1; border:0; border-radius:2px;").arg(c.name()));
    };
    styleSwatch(m_legendBlSwatch, flashSegmentColor(true, QString(), dark));
    styleSwatch(m_legendAppSwatch, flashSegmentColor(false, QString(), dark));
    styleSwatch(m_legendTailSwatch, qbootTailColor(dark));
    if (!m_progressPhaseText.isEmpty())
        updateProgressPhase(m_progressPhaseText, m_progressTone);
    if (m_progressBar)
        m_progressBar->update();
    if (!m_connNoticeTone.isEmpty() && m_connNotice->isVisible())
        styleBanner(m_connNotice, m_connNoticeTone);
    if (!m_resultTone.isEmpty() && m_resultBanner->isVisible())
        styleBanner(m_resultBanner, m_resultTone);
    refreshConnectionUi();
    refreshSlotUi(FirmwareImage::Slot::Bootloader);
    refreshSlotUi(FirmwareImage::Slot::Application);
    refreshStepper();
}

void JLinkFlasherWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    applyResponsiveLayout(false);
}

bool JLinkFlasherWidget::event(QEvent *event)
{
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange)
        applyThemeColors();
    return handled;
}

bool JLinkFlasherWidget::eventFilter(QObject *watched, QEvent *event)
{
    for (auto &su : m_slots) {
        if (watched != su.card)
            continue;
        if (event->type() == QEvent::DragEnter) {
            auto *de = static_cast<QDragEnterEvent *>(event);
            if (!m_service->isBusy() && de->mimeData()->hasUrls() && !de->mimeData()->urls().isEmpty()) {
                de->acceptProposedAction();
                return true;
            }
        } else if (event->type() == QEvent::Drop) {
            auto *drop = static_cast<QDropEvent *>(event);
            if (!m_service->isBusy() && drop->mimeData()->hasUrls()) {
                const QString local = drop->mimeData()->urls().first().toLocalFile();
                if (!local.isEmpty()) {
                    loadFirmwareFile(su.slot, local);
                    drop->acceptProposedAction();
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}
