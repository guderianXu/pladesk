#pragma once

#include <QByteArray>
#include <QMetaType>
#include <QString>

namespace remote {

struct ClipboardPayload final {
    bool hasText = false;
    bool hasHtml = false;
    bool hasImage = false;
    bool hasFile = false;
    QString text;
    QString html;
    QByteArray png;
    QString localFilePath;
    QString fileName;
    quint64 fileSize = 0;
    qint64 fileModifiedMs = 0;

    [[nodiscard]] bool isEmpty() const noexcept
    {
        return !hasText && !hasHtml && !hasImage && !hasFile;
    }

    void clear() noexcept
    {
        if (!text.isEmpty())
            text.fill(QChar(u'\0'));
        if (!html.isEmpty())
            html.fill(QChar(u'\0'));
        if (!png.isEmpty())
            png.fill('\0');
        text.clear();
        html.clear();
        png.clear();
        localFilePath.clear();
        fileName.clear();
        text.squeeze();
        html.squeeze();
        png.squeeze();
        localFilePath.squeeze();
        fileName.squeeze();
        hasText = false;
        hasHtml = false;
        hasImage = false;
        hasFile = false;
        fileSize = 0;
        fileModifiedMs = 0;
    }

    friend bool operator==(const ClipboardPayload &, const ClipboardPayload &) = default;
};

} // namespace remote

Q_DECLARE_METATYPE(remote::ClipboardPayload)
