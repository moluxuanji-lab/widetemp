#include "stylehelper.h"
#include <QStyle>
#include <QVariant>

namespace {
void status(QLabel *label, const QString &text, const QString &color)
{
    if (!label) return;
    const auto value = color.toLower();
    const auto tone = value=="red" ? "danger" : value=="green" ? "ok" :
                      value=="orange" ? "warning" : value=="gray" ? "muted" :
                      value=="blue" ? "accent" : "normal";
    label->setTextFormat(Qt::PlainText);
    label->setText(text);
    if (label->property("tone").toString() != QLatin1String(tone)) {
        label->setProperty("tone", QString::fromLatin1(tone));
        label->style()->unpolish(label);
        label->style()->polish(label);
        label->update();
    }
}
}
void StyleHelper::setLabelTextColor(QLabel *label, const QString &text, bool problem)
{ status(label,text,problem ? QStringLiteral("red") : QStringLiteral("white")); }
void StyleHelper::setLabelTextColor(QLabel *label, const QString &text, const QString &color)
{ status(label,text,color); }
void StyleHelper::setLabelTextColor_Arial1(QLabel *label, const QString &text, const QString &color)
{ status(label,text,color); }

void StyleHelper::setButtonStyle(QPushButton* button, const QString& bgColor, const QString& textColor)
{
    if (!button) return;
    button->setStyleSheet(QString(
                              "background-color: %1; color: %2; font-weight: bold; border-radius: 5px; padding: 5px;")
                              .arg(bgColor).arg(textColor));
}

void StyleHelper::setLabelStyle(QLabel* label, const QString& color, int fontSize, bool bold)
{
    if (!label) return;
    label->setStyleSheet(QString("color: %1; font-size: %2px; font-weight: %3;")
                             .arg(color).arg(fontSize).arg(bold ? "bold" : "normal"));
}
