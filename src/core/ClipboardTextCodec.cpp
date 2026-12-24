#include "core/ClipboardTextCodec.h"

namespace remote {

std::optional<QByteArray> ClipboardTextCodec::encode(const QString &text)
{
    if (text.size() > maximumEncodedBytes / 2 - 1)
        return std::nullopt;
    const qsizetype encodedSize = (text.size() + 1) * 2;

    QByteArray encoded(encodedSize, Qt::Uninitialized);
    auto *bytes = reinterpret_cast<unsigned char *>(encoded.data());
    for (qsizetype index = 0; index < text.size(); ++index) {
        const ushort value = text.at(index).unicode();
        bytes[index * 2] = static_cast<unsigned char>(value & 0xFF);
        bytes[index * 2 + 1] = static_cast<unsigned char>(value >> 8);
    }
    bytes[encodedSize - 2] = 0;
    bytes[encodedSize - 1] = 0;
    return encoded;
}

std::optional<QString> ClipboardTextCodec::decode(const void *data, const qsizetype size)
{
    if ((!data && size != 0) || size < 0 || size > maximumEncodedBytes || (size % 2) != 0)
        return std::nullopt;

    const auto *bytes = static_cast<const unsigned char *>(data);
    qsizetype units = size / 2;
    while (units > 0 && bytes[(units - 1) * 2] == 0 && bytes[(units - 1) * 2 + 1] == 0)
        --units;

    QString decoded(units, Qt::Uninitialized);
    for (qsizetype index = 0; index < units; ++index) {
        const ushort value = static_cast<ushort>(bytes[index * 2])
            | static_cast<ushort>(bytes[index * 2 + 1] << 8);
        decoded[index] = QChar(value);
    }
    return decoded;
}

} // namespace remote
