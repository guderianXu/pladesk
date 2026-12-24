#include "core/ClipboardMimeCodec.h"

#include "core/ClipboardTextCodec.h"

#include <QBuffer>
#include <QFileInfo>
#include <QImageReader>
#include <QMimeData>
#include <QPixmap>
#include <QUrl>
#include <QVariant>

extern "C" {
#include <winpr/clipboard.h>
#include <winpr/wtypes.h>
}

#include <cstdlib>
#include <limits>

namespace remote {
namespace {

constexpr auto kHtmlFormat = "HTML Format";
constexpr auto kHtmlMime = "text/html";
constexpr auto kBitmapMime = "image/bmp";

struct ClipboardDeleter {
    void operator()(wClipboard *clipboard) const { ClipboardDestroy(clipboard); }
};

using ClipboardHandle = std::unique_ptr<wClipboard, ClipboardDeleter>;

std::optional<QByteArray> convertClipboardData(const UINT32 sourceFormat,
                                                const UINT32 targetFormat,
                                                const void *data,
                                                const qsizetype size,
                                                const qsizetype maximumSize,
                                                wClipboard *clipboard)
{
    if (!clipboard || (!data && size != 0) || size < 0
        || size > static_cast<qsizetype>(std::numeric_limits<UINT32>::max())) {
        return std::nullopt;
    }
    if (!ClipboardSetData(clipboard, sourceFormat, data, static_cast<UINT32>(size)))
        return std::nullopt;

    UINT32 convertedSize = 0;
    void *converted = ClipboardGetData(clipboard, targetFormat, &convertedSize);
    if (!converted || convertedSize > static_cast<UINT32>(maximumSize)) {
        free(converted);
        return std::nullopt;
    }
    QByteArray result(static_cast<const char *>(converted),
                      static_cast<qsizetype>(convertedSize));
    free(converted);
    return result;
}

bool validImageSize(const QSize &size)
{
    if (!size.isValid() || size.width() > ClipboardMimeCodec::maximumImageDimension
        || size.height() > ClipboardMimeCodec::maximumImageDimension) {
        return false;
    }
    return static_cast<qint64>(size.width()) * size.height()
        <= ClipboardMimeCodec::maximumImagePixels;
}

std::optional<QImage> readBoundedImage(const QByteArray &encoded,
                                       const QByteArray &format = {})
{
    if (encoded.isEmpty() || encoded.size() > ClipboardMimeCodec::maximumImageBytes)
        return std::nullopt;
    QBuffer buffer;
    buffer.setData(encoded);
    if (!buffer.open(QIODevice::ReadOnly))
        return std::nullopt;
    QImageReader reader(&buffer, format);
    reader.setDecideFormatFromContent(true);
    if (!validImageSize(reader.size()))
        return std::nullopt;
    QImage image = reader.read();
    if (image.isNull() || !validImageSize(image.size()))
        return std::nullopt;
    return image;
}

} // namespace

ClipboardPayload ClipboardMimeCodec::fromMimeData(const QMimeData *mimeData)
{
    ClipboardPayload payload;
    if (!mimeData)
        return payload;

    // File managers expose file copies as URLs. Do not also publish their URI
    // text representation: a remote paste must request bytes, not a local path.
    QList<QUrl> urls = mimeData->urls();
    if (urls.isEmpty() && mimeData->hasFormat(
            QStringLiteral("x-special/gnome-copied-files"))) {
        const QByteArray gnomeCopy = mimeData->data(
            QStringLiteral("x-special/gnome-copied-files"));
        if (gnomeCopy.size() > 64 * 1024 || gnomeCopy.startsWith("cut\n"))
            return payload;
        if (gnomeCopy.startsWith("copy\n")) {
            const QList<QByteArray> lines = gnomeCopy.mid(5).trimmed().split('\n');
            for (const QByteArray &line : lines)
                urls.push_back(QUrl::fromEncoded(line.trimmed()));
        }
    }
    if (urls.size() == 1 && urls.constFirst().isLocalFile()) {
        const QFileInfo file(urls.constFirst().toLocalFile());
        if (file.isFile() && file.isReadable() && !file.isSymLink()
            && file.fileName().size() <= 259 && file.size() >= 0) {
            payload.hasFile = true;
            payload.localFilePath = file.absoluteFilePath();
            payload.fileName = file.fileName();
            payload.fileSize = static_cast<quint64>(file.size());
            payload.fileModifiedMs = file.lastModified().toMSecsSinceEpoch();
            return payload;
        }
    }
    if (!urls.isEmpty())
        return payload;

    if (mimeData->hasText()) {
        const QString text = mimeData->text();
        if ((text.size() + 1) * 2LL <= maximumTextBytes) {
            payload.hasText = true;
            payload.text = text;
        }
    }
    if (mimeData->hasHtml()) {
        const QString html = mimeData->html();
        if (html.toUtf8().size() <= maximumHtmlBytes) {
            payload.hasHtml = true;
            payload.html = html;
        }
    }
    if (mimeData->hasImage()) {
        std::optional<QByteArray> png;
        if (mimeData->hasFormat(QStringLiteral("image/png")))
            png = normalizedPng(mimeData->data(QStringLiteral("image/png")));
        if (!png.has_value()) {
            QImage image = qvariant_cast<QImage>(mimeData->imageData());
            if (image.isNull()) {
                const QPixmap pixmap = qvariant_cast<QPixmap>(mimeData->imageData());
                image = pixmap.toImage();
            }
            png = pngFromImage(image);
        }
        if (png.has_value()) {
            payload.hasImage = true;
            payload.png = std::move(*png);
        }
    }
    return payload;
}

std::unique_ptr<QMimeData> ClipboardMimeCodec::toMimeData(const ClipboardPayload &payload)
{
    auto mimeData = std::make_unique<QMimeData>();
    if (payload.hasText && (payload.text.size() + 1) * 2LL <= maximumTextBytes)
        mimeData->setText(payload.text);
    if (payload.hasHtml && payload.html.toUtf8().size() <= maximumHtmlBytes)
        mimeData->setHtml(payload.html);
    if (payload.hasImage) {
        const auto image = imageFromPng(payload.png);
        if (image.has_value()) {
            mimeData->setImageData(*image);
            mimeData->setData(QStringLiteral("image/png"), payload.png);
        }
    }
    return mimeData;
}

std::optional<QByteArray> ClipboardMimeCodec::encodeHtmlFormat(const QString &html)
{
    QByteArray utf8 = html.toUtf8();
    if (utf8.size() > maximumHtmlBytes)
        return std::nullopt;
    ClipboardHandle clipboard(ClipboardCreate());
    if (!clipboard)
        return std::nullopt;
    const UINT32 source = ClipboardGetFormatId(clipboard.get(), kHtmlMime);
    const UINT32 target = ClipboardGetFormatId(clipboard.get(), kHtmlFormat);
    auto result = convertClipboardData(source, target, utf8.constData(), utf8.size(),
                                       maximumHtmlBytes, clipboard.get());
    utf8.fill('\0');
    return result;
}

std::optional<QString> ClipboardMimeCodec::decodeHtmlFormat(const void *data,
                                                             const qsizetype size)
{
    if ((!data && size != 0) || size < 0 || size > maximumHtmlBytes)
        return std::nullopt;
    ClipboardHandle clipboard(ClipboardCreate());
    if (!clipboard)
        return std::nullopt;
    const UINT32 source = ClipboardGetFormatId(clipboard.get(), kHtmlFormat);
    const UINT32 target = ClipboardGetFormatId(clipboard.get(), kHtmlMime);
    auto converted = convertClipboardData(source, target, data, size, maximumHtmlBytes,
                                          clipboard.get());
    if (!converted.has_value())
        return std::nullopt;
    QString html = QString::fromUtf8(*converted);
    converted->fill('\0');
    return html;
}

std::optional<QByteArray> ClipboardMimeCodec::encodeDib(const QByteArray &png)
{
    const auto image = imageFromPng(png);
    if (!image.has_value())
        return std::nullopt;
    QByteArray bitmap;
    QBuffer buffer(&bitmap);
    if (!buffer.open(QIODevice::WriteOnly) || !image->save(&buffer, "BMP"))
        return std::nullopt;
    ClipboardHandle clipboard(ClipboardCreate());
    if (!clipboard)
        return std::nullopt;
    const UINT32 bitmapFormat = ClipboardGetFormatId(clipboard.get(), kBitmapMime);
    return convertClipboardData(bitmapFormat, CF_DIB, bitmap.constData(), bitmap.size(),
                                maximumProtocolImageBytes, clipboard.get());
}

std::optional<QByteArray> ClipboardMimeCodec::decodeDib(const void *data,
                                                         const qsizetype size)
{
    if ((!data && size != 0) || size <= 0 || size > maximumProtocolImageBytes)
        return std::nullopt;
    ClipboardHandle clipboard(ClipboardCreate());
    if (!clipboard)
        return std::nullopt;
    const UINT32 bitmapFormat = ClipboardGetFormatId(clipboard.get(), kBitmapMime);
    auto bitmap = convertClipboardData(CF_DIB, bitmapFormat, data, size,
                                       maximumProtocolImageBytes, clipboard.get());
    if (!bitmap.has_value())
        return std::nullopt;
    const auto image = readBoundedImage(*bitmap, "BMP");
    bitmap->fill('\0');
    if (!image.has_value())
        return std::nullopt;
    return pngFromImage(*image);
}

std::optional<QByteArray> ClipboardMimeCodec::normalizedPng(const QByteArray &data)
{
    const auto image = readBoundedImage(data, "PNG");
    return image.has_value() ? pngFromImage(*image) : std::nullopt;
}

std::optional<QByteArray> ClipboardMimeCodec::pngFromImage(const QImage &image)
{
    if (image.isNull() || !validImageSize(image.size()))
        return std::nullopt;
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")
        || png.size() > maximumImageBytes) {
        return std::nullopt;
    }
    return png;
}

std::optional<QImage> ClipboardMimeCodec::imageFromPng(const QByteArray &png)
{
    return readBoundedImage(png, "PNG");
}

} // namespace remote
