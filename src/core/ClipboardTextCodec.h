#pragma once

#include <QByteArray>
#include <QString>

#include <optional>

namespace remote {

class ClipboardTextCodec final {
public:
    static constexpr qsizetype maximumEncodedBytes = 4 * 1024 * 1024;

    [[nodiscard]] static std::optional<QByteArray> encode(const QString &text);
    [[nodiscard]] static std::optional<QString> decode(const void *data, qsizetype size);
};

} // namespace remote
