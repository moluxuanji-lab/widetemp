#ifndef STYLEHELPER_H
#define STYLEHELPER_H

#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QPalette>

class StyleHelper
{
public:
    //设置 QLabel 文本和颜色
    static void setLabelTextColor(QLabel* label, const QString& text, bool isProblem);
    //设置 QLabel 文本和任意颜色（自定义颜色值）
    static void setLabelTextColor(QLabel* label, const QString& text, const QString& color);
    static void setLabelTextColor_Arial1(QLabel* label, const QString& text, const QString& color);
    //设置 QPushButton 的背景颜色、字体颜色
    static void setButtonStyle(QPushButton* button, const QString& bgColor, const QString& textColor);
    //设置 QLabel 的字体大小、颜色
    static void setLabelStyle(QLabel* label, const QString& color, int fontSize, bool bold = true);
};

#endif // STYLEHELPER_H
