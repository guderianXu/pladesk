#pragma once

#include <QPoint>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QSizeF>

#include <optional>

namespace remote::render {

// Returns the remote frame's aspect-fitted rectangle inside the local item.
[[nodiscard]] QRectF fittedFrameRect(const QSizeF &itemSize, const QSize &frameSize);

// Maps a local pointer/hover position to an RDP desktop pixel. Positions in
// letterbox bars are clamped to the nearest edge of the remote desktop.
[[nodiscard]] QPoint mapToRemotePoint(const QPointF &localPoint,
                                      const QSizeF &itemSize,
                                      const QSize &frameSize);

// Same mapping, but rejects letterbox/outside positions instead of turning
// them into clicks on the nearest remote edge.
[[nodiscard]] std::optional<QPoint> mapToRemotePointIfInside(
    const QPointF &localPoint, const QSizeF &itemSize, const QSize &frameSize);

} // namespace remote::render
