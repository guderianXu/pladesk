#include "render/RemoteFrameGeometry.h"

#include <QtMath>

#include <algorithm>
#include <cmath>

namespace remote::render {

QRectF fittedFrameRect(const QSizeF &itemSize, const QSize &frameSize)
{
    if (itemSize.width() <= 0.0 || itemSize.height() <= 0.0
        || frameSize.width() <= 0 || frameSize.height() <= 0) {
        return {};
    }

    // Do the aspect-fit calculation in logical floating-point coordinates.
    // Converting the viewport to QSize first rounds fractional Wayland/XWayland
    // sizes (common at 125%/150% output scale) and shifts both the rendered
    // frame and its input map by a pixel. Keep the exact QRectF until the final
    // remote-pixel conversion.
    const qreal scale = std::min(itemSize.width() / static_cast<qreal>(frameSize.width()),
                                 itemSize.height() / static_cast<qreal>(frameSize.height()));
    if (!std::isfinite(scale) || scale <= 0.0)
        return {};
    const qreal scaledWidth = static_cast<qreal>(frameSize.width()) * scale;
    const qreal scaledHeight = static_cast<qreal>(frameSize.height()) * scale;

    return {(itemSize.width() - scaledWidth) / 2.0,
            (itemSize.height() - scaledHeight) / 2.0,
            scaledWidth,
            scaledHeight};
}

static QPoint mapInsideRect(const QPointF &localPoint, const QRectF &target, const QSize &frameSize)
{
    const qreal normalizedX = std::clamp(
        (localPoint.x() - target.left()) / target.width(), 0.0, 1.0);
    const qreal normalizedY = std::clamp(
        (localPoint.y() - target.top()) / target.height(), 0.0, 1.0);

    return {qRound(normalizedX * (frameSize.width() - 1)),
            qRound(normalizedY * (frameSize.height() - 1))};
}

QPoint mapToRemotePoint(const QPointF &localPoint,
                        const QSizeF &itemSize,
                        const QSize &frameSize)
{
    const QRectF target = fittedFrameRect(itemSize, frameSize);
    if (target.isEmpty())
        return {};

    return mapInsideRect(localPoint, target, frameSize);
}

std::optional<QPoint> mapToRemotePointIfInside(const QPointF &localPoint,
                                               const QSizeF &itemSize,
                                               const QSize &frameSize)
{
    const QRectF target = fittedFrameRect(itemSize, frameSize);
    if (target.isEmpty() || !target.contains(localPoint))
        return std::nullopt;
    return mapInsideRect(localPoint, target, frameSize);
}

} // namespace remote::render
