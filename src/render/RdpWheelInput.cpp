#include "render/RdpWheelInput.h"

extern "C" {
#include <freerdp/input.h>
}

#include <algorithm>
#include <cstdint>

namespace remote::render {
namespace {

constexpr int kQtWheelDetent = 120;

bool hasOppositeSign(int first, int second)
{
    return (first < 0 && second > 0) || (first > 0 && second < 0);
}

} // namespace

QList<quint16> encodeRdpWheelDelta(int delta, bool horizontal)
{
    QList<quint16> packets;
    if (delta == 0)
        return packets;

    const bool negative = delta < 0;
    std::int64_t remaining = negative ? -static_cast<std::int64_t>(delta)
                                      : static_cast<std::int64_t>(delta);
    const quint16 axisFlag = horizontal ? PTR_FLAGS_HWHEEL : PTR_FLAGS_WHEEL;

    while (remaining > 0) {
        const auto step = static_cast<quint16>(
            std::min<std::int64_t>(remaining, 0xFF));
        quint16 encodedStep = step;
        quint16 flags = axisFlag;
        if (negative) {
            flags |= PTR_FLAGS_WHEEL_NEGATIVE;
            encodedStep = static_cast<quint16>(0x100 - step);
        }
        packets.push_back(static_cast<quint16>(flags | encodedStep));
        remaining -= step;
    }
    return packets;
}

QList<quint16> RdpWheelAccumulator::consume(qint64 deviceId, int delta,
                                            bool horizontal,
                                            bool accumulateToDetents)
{
    if (delta == 0)
        return {};
    if (!accumulateToDetents)
        return encodeRdpWheelDelta(delta, horizontal);

    DeviceState &device = m_devices[deviceId];
    int &remainder = horizontal ? device.horizontalRemainder
                                : device.verticalRemainder;
    if (hasOppositeSign(remainder, delta))
        remainder = 0;

    const qint64 total = static_cast<qint64>(remainder) + delta;
    const qint64 detents = total / kQtWheelDetent;
    remainder = static_cast<int>(total % kQtWheelDetent);
    if (detents == 0)
        return {};

    const qint64 normalized = detents * kQtWheelDetent;
    // QWheelEvent deltas are ints and the stored remainder is strictly less
    // than one detent, so normalized stays within int range for real events.
    return encodeRdpWheelDelta(static_cast<int>(normalized), horizontal);
}

void RdpWheelAccumulator::reset() noexcept
{
    m_devices.clear();
}

} // namespace remote::render
