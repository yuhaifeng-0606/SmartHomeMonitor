#ifndef ICONPROVIDER_H
#define ICONPROVIDER_H

// ============================================================
//  IconProvider —— 统一图标加载与着色
//
//  所有图标从 :/icons/*.svg 加载（Material Design 风格，矢量、单色）。
//  统一入口保证：图标风格一致、尺寸一致、颜色一致。
//
//  用法：
//    btn->setIcon(IconProvider::icon("play"));                 // 默认色
//    btn->setIcon(IconProvider::icon("alarm", QColor("#ffffff")));  // 白色（选中态）
//    label->setPixmap(IconProvider::pixmap("thermostat", 20));  // 卡片标题图标
// ============================================================

#include <QIcon>
#include <QPixmap>
#include <QColor>
#include <QString>

class IconProvider
{
public:
    // 默认图标色（浅灰蓝，与未选中导航文字一致）
    static QColor defaultColor() { return QColor("#c9d2e6"); }

    // 加载图标（name 不含扩展名与路径，如 "play" → :/icons/play.svg）
    static QIcon icon(const QString& name, const QColor& color = QColor());

    // 加载并渲染成指定尺寸的位图（供 QLabel 使用）
    static QPixmap pixmap(const QString& name, int size, const QColor& color = QColor());

private:
    IconProvider();
};

#endif // ICONPROVIDER_H
