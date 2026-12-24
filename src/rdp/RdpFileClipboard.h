#pragma once

#include "core/ClipboardPayload.h"

#include <QByteArray>

#include <optional>

namespace remote {

class RdpFileClipboard final {
public:
    static constexpr quint32 maximumRangeBytes = 8 * 1024 * 1024;

    [[nodiscard]] static std::optional<QByteArray> descriptor(const ClipboardPayload &payload);
    [[nodiscard]] static std::optional<QByteArray> size(const ClipboardPayload &payload);
    [[nodiscard]] static std::optional<QByteArray> range(const ClipboardPayload &payload,
                                                         quint64 offset, quint32 length);

private:
    [[nodiscard]] static bool fileUnchanged(const ClipboardPayload &payload);
};

} // namespace remote
