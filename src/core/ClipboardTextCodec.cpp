#include "core/ClipboardTextCodec.h"

#include <QtEndian>

namespace remote {

std::optional<QByteArray> ClipboardTextCodec::encode(const QString &text)
{
    if (text.size() > maximumEncodedBytes / 2 - 1)
        return std::nullopt;
    const qsizetype encodedSize = (text.size() + 1) * 2;

    QByteArray encoded(encodedSize, Qt::Uninitialized);
    if (!text.isEmpty())
        qToLittleEndian<quint16>(text.constData(), text.size(), encoded.data());
    qToLittleEndian<quint16>(0, encoded.data() + encodedSize - 2);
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
    if (units > 0)
        qFromLittleEndian<quint16>(bytes, units, decoded.data());
    return decoded;
}

} // namespace remote
