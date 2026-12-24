#pragma once

#include "core/ClipboardPayload.h"

#include <QByteArray>
#include <QImage>

#include <memory>
#include <optional>

class QMimeData;

namespace remote {

class ClipboardMimeCodec final {
public:
    static constexpr qsizetype maximumTextBytes = 4 * 1024 * 1024;
    static constexpr qsizetype maximumHtmlBytes = 4 * 1024 * 1024;
    static constexpr qsizetype maximumImageBytes = 32 * 1024 * 1024;
    static constexpr qsizetype maximumProtocolImageBytes = 64 * 1024 * 1024;
    static constexpr qint64 maximumImagePixels = 64LL * 1024 * 1024;
    static constexpr int maximumImageDimension = 16384;

    [[nodiscard]] static ClipboardPayload fromMimeData(const QMimeData *mimeData);
    [[nodiscard]] static std::unique_ptr<QMimeData> toMimeData(
        const ClipboardPayload &payload);

    [[nodiscard]] static std::optional<QByteArray> encodeHtmlFormat(const QString &html);
    [[nodiscard]] static std::optional<QString> decodeHtmlFormat(const void *data,
                                                                  qsizetype size);
    [[nodiscard]] static std::optional<QByteArray> encodeDib(const QByteArray &png);
    [[nodiscard]] static std::optional<QByteArray> decodeDib(const void *data,
                                                              qsizetype size);
    [[nodiscard]] static std::optional<QByteArray> normalizedPng(const QByteArray &data);
    [[nodiscard]] static std::optional<QByteArray> pngFromImage(const QImage &image);
    [[nodiscard]] static std::optional<QImage> imageFromPng(const QByteArray &png);
};

} // namespace remote
