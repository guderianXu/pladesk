#include "agent/AgentWaylandTextInput.h"

#include "agent/AgentInputProtocol.h"

#include <QString>

#include <utility>

namespace remote::agent {

std::optional<QList<uint>> agentWaylandTextKeysyms(const QByteArrayView utf8) {
    if (utf8.empty() || utf8.size() > static_cast<qsizetype>(AgentInputProtocol::MaximumTextBytes))
        return std::nullopt;

    const QByteArray bytes(utf8.data(), utf8.size());
    const QString text = QString::fromUtf8(bytes);
    if (text.isEmpty() || text.toUtf8() != bytes)
        return std::nullopt;

    QList<uint> keysyms;
    const QList<uint> codepoints = text.toUcs4();
    keysyms.reserve(codepoints.size());
    for (const uint value : codepoints) {
        if (value <= 0x1fU || (value >= 0x7fU && value <= 0x9fU) ||
            (value >= 0xd800U && value <= 0xdfffU) || value > 0x10ffffU)
            return std::nullopt;
        keysyms.append(value <= 0xffU ? value : (0x01000000U | value));
    }
    return keysyms.isEmpty() ? std::nullopt
                             : std::optional<QList<uint>>(std::move(keysyms));
}

} // namespace remote::agent
