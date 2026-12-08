#include "stylehelper.h"

void StyleHelper::setLabelTextColor(QLabel* label, const QString& text, bool isProblem)
{
    if (!label) return;
    label->setText(text);

    QString textColor = isProblem ? "red" : "#ecf0f1";
    label->setStyleSheet(QString(
                             "QLabel {"
                             "background-color: #2c3e50;"
                             "color: %1;"
                             "font-family: 'Microsoft YaHei';"
                             "font-size: 18px;"
                             "font-weight: bold;"
                             "border: 2px solid #34495e;"
                             "border-radius: 6px;"
                             "padding: 4px;"
                             "}"
                             "QLabel:hover {"
                             "background-color: #3d566e;"
                             "color: #ffffff;"
                             "}"
                             ).arg(textColor));
}

void StyleHelper::setLabelTextColor(QLabel* label, const QString& text, const QString& color)
{
    if (!label) return;
    label->setText(text);

    label->setStyleSheet(QString(
                             "QLabel {"
                             "background-color: #2c3e50;"
                             "color: %1;"
                             "font-family: 'Microsoft YaHei';"
                             "font-size: 18px;"
                             "font-weight: bold;"
                             "border: 2px solid #34495e;"
                             "border-radius: 6px;"
                             "padding: 4px;"
                             "}"
                             "QLabel:hover {"
                             "background-color: #3d566e;"
                             "color: #ffffff;"
                             "}"
                             ).arg(color));
}

void StyleHelper::setLabelTextColor_Arial1(QLabel* label, const QString& text, const QString& color)
{
    if (!label) return;
    label->setText(text);

    label->setStyleSheet(QString(
                             "QLabel {"
                             "background-color: #2c3e50;"
                             "color: %1;"
                             "font-family: 'Microsoft YaHei';"
                             "font-size: 14px;"
                             "font-weight: bold;"
                             "border: 2px solid #34495e;"
                             "border-radius: 6px;"
                             "}"
                             "QLabel:hover {"
                             "background-color: #3d566e;"
                             "color: #ffffff;"
                             "}"
                             ).arg(color));
}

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
