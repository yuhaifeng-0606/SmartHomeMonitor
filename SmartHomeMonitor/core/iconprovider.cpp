#include "iconprovider.h"

#include <QPainter>

IconProvider::IconProvider() {}

QIcon IconProvider::icon(const QString& name, const QColor& color)
{
    const QPixmap pm = pixmap(name, 24, color.isValid() ? color : defaultColor());
    return QIcon(pm);
}

QPixmap IconProvider::pixmap(const QString& name, int size, const QColor& color)
{
    const QColor c = color.isValid() ? color : defaultColor();

    // SVG 矢量加载（QtSvg 插件），按 size 渲染
    QIcon ic(QStringLiteral(":/icons/images/%1.svg").arg(name));
    QPixmap pm = ic.pixmap(size, size);
    if (pm.isNull())
        return QPixmap();

    // 统一着色（SVG 内已有基础色，这里按需覆盖成指定颜色）
    QPixmap colored(pm.size());
    colored.fill(Qt::transparent);
    QPainter p(&colored);
    p.drawPixmap(0, 0, pm);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(colored.rect(), c);
    p.end();
    return colored;
}
