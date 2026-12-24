#include "ui/ApplicationIcon.h"

#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include <array>

namespace remote::ui {
namespace {

QPixmap renderIcon(int size)
{
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.scale(size / 128.0, size / 128.0);

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(QStringLiteral("#121824")));
    painter.drawRoundedRect(QRectF(8, 8, 112, 112), 26, 26);

    QPen outline(QColor(QStringLiteral("#2A3950")), 2);
    painter.setPen(outline);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(9, 9, 110, 110), 25, 25);

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(QStringLiteral("#5B8CFF")));
    painter.drawRoundedRect(QRectF(26, 33, 76, 52), 8, 8);

    painter.setBrush(QColor(QStringLiteral("#0B1019")));
    painter.drawRoundedRect(QRectF(34, 41, 60, 34), 3, 3);

    painter.setBrush(QColor(QStringLiteral("#5B8CFF")));
    QPainterPath stand;
    stand.moveTo(53, 85);
    stand.lineTo(75, 85);
    stand.lineTo(75, 95);
    stand.lineTo(88, 95);
    stand.lineTo(88, 102);
    stand.lineTo(40, 102);
    stand.lineTo(40, 95);
    stand.lineTo(53, 95);
    stand.closeSubpath();
    painter.drawPath(stand);

    painter.setBrush(QColor(QStringLiteral("#F1F5FC")));
    painter.drawRoundedRect(QRectF(44, 50, 29, 6), 3, 3);
    painter.setBrush(QColor(QStringLiteral("#AFC8FF")));
    painter.drawRoundedRect(QRectF(44, 62, 21, 6), 3, 3);
    return pixmap;
}

} // namespace

QIcon applicationIcon()
{
    QIcon icon;
    constexpr std::array sizes{16, 24, 32, 48, 64, 128, 256};
    for (const int size : sizes)
        icon.addPixmap(renderIcon(size));
    return icon;
}

} // namespace remote::ui
