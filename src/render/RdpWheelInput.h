#pragma once

#include <QHash>
#include <QList>
#include <QtGlobal>

namespace remote::render {

// Converts a signed Qt wheel angle delta into one or more RDP pointer packets.
// RDP stores negative wheel rotation as a 9-bit two's-complement value, and a
// single packet can carry at most 255 units.
[[nodiscard]] QList<quint16> encodeRdpWheelDelta(int delta,
                                                bool horizontal = false);

// Converts Qt wheel events into RDP packets while keeping fine-resolution
// mouse wheels useful. Touchpads are intentionally passed through so their
// smooth stream is preserved; mouse deltas are accumulated into conventional
// 120-unit detents because a number of remote applications ignore isolated
// sub-detent wheel messages.
class RdpWheelAccumulator final {
public:
    [[nodiscard]] QList<quint16> consume(qint64 deviceId, int delta,
                                         bool horizontal,
                                         bool accumulateToDetents);
    void reset() noexcept;

private:
    struct DeviceState {
        int verticalRemainder = 0;
        int horizontalRemainder = 0;
    };

    QHash<qint64, DeviceState> m_devices;
};

} // namespace remote::render
