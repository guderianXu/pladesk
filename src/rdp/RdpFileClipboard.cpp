#include "rdp/RdpFileClipboard.h"

#include <QFile>
#include <QFileInfo>

extern "C" {
#include <freerdp/utils/cliprdr_utils.h>
#include <winpr/file.h>
#include <winpr/shell.h>
}

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace remote {

bool RdpFileClipboard::fileUnchanged(const ClipboardPayload &payload)
{
    if (!payload.hasFile || payload.localFilePath.isEmpty() || payload.fileName.isEmpty()
        || payload.fileName.size() > 259 || payload.fileName.contains(u'/')
        || payload.fileName.contains(u'\\')) {
        return false;
    }
    const QFileInfo info(payload.localFilePath);
    return info.isFile() && info.isReadable() && !info.isSymLink()
        && info.fileName() == payload.fileName && info.size() >= 0
        && static_cast<quint64>(info.size()) == payload.fileSize
        && info.lastModified().toMSecsSinceEpoch() == payload.fileModifiedMs;
}

std::optional<QByteArray> RdpFileClipboard::descriptor(const ClipboardPayload &payload)
{
    if (!fileUnchanged(payload))
        return std::nullopt;

    FILEDESCRIPTORW file{};
    file.dwFlags = FD_ATTRIBUTES | FD_FILESIZE;
    file.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
    file.nFileSizeLow = static_cast<DWORD>(payload.fileSize);
    file.nFileSizeHigh = static_cast<DWORD>(payload.fileSize >> 32);
    const ushort *name = payload.fileName.utf16();
    for (qsizetype i = 0; i < payload.fileName.size(); ++i)
        file.cFileName[i] = static_cast<WCHAR>(name[i]);

    BYTE *serialized = nullptr;
    UINT32 length = 0;
    if (cliprdr_serialize_file_list(&file, 1, &serialized, &length) != 0 || !serialized) {
        free(serialized);
        return std::nullopt;
    }
    QByteArray result(reinterpret_cast<const char *>(serialized), length);
    free(serialized);
    return result;
}

std::optional<QByteArray> RdpFileClipboard::size(const ClipboardPayload &payload)
{
    if (!fileUnchanged(payload))
        return std::nullopt;
    QByteArray data(8, '\0');
    for (int i = 0; i < 8; ++i)
        data[i] = static_cast<char>(payload.fileSize >> (8 * i));
    return data;
}

std::optional<QByteArray> RdpFileClipboard::range(const ClipboardPayload &payload,
                                                  quint64 offset, quint32 length)
{
    if (!fileUnchanged(payload) || length > maximumRangeBytes
        || offset > payload.fileSize
        || offset > static_cast<quint64>(std::numeric_limits<qint64>::max())) {
        return std::nullopt;
    }
    QFile file(payload.localFilePath);
    if (!file.open(QIODevice::ReadOnly) || !file.seek(static_cast<qint64>(offset)))
        return std::nullopt;
    const quint64 available = payload.fileSize - offset;
    const qint64 toRead = static_cast<qint64>(std::min<quint64>(length, available));
    QByteArray data = file.read(toRead);
    if (data.size() != toRead || file.size() < 0
        || static_cast<quint64>(file.size()) != payload.fileSize) {
        return std::nullopt;
    }
    return data;
}

} // namespace remote
