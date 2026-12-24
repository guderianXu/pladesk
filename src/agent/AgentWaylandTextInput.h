#pragma once

#include <QByteArrayView>
#include <QList>

#include <optional>

namespace remote::agent {

// Converts committed UTF-8 text to XKB-compatible keysyms accepted by the
// RemoteDesktop Portal. Latin-1 keysyms use their direct value; other Unicode
// scalar values use the XKB 0x01000000 encoding.
[[nodiscard]] std::optional<QList<uint>> agentWaylandTextKeysyms(QByteArrayView utf8);

} // namespace remote::agent
