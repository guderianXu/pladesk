#include "agent/AgentClipboardProtocol.h"

#include "core/ClipboardMimeCodec.h"

#include <QStringDecoder>

#include <algorithm>
#include <array>
#include <limits>

namespace remote::agent {
namespace {

constexpr std::array<char, 4> Magic{'R', 'C', 'L', '1'};
constexpr std::uint8_t Version = 1;
constexpr qsizetype HeaderBytes = 32;
constexpr std::uint8_t HasText = 1U << 0U;
constexpr std::uint8_t HasHtml = 1U << 1U;
constexpr std::uint8_t HasImage = 1U << 2U;
constexpr std::uint8_t ValidFlags = HasText | HasHtml | HasImage;

void appendU32(QByteArray &output, const std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8)
        output.append(static_cast<char>(value >> shift));
}

void appendU64(QByteArray &output, const std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8)
        output.append(static_cast<char>(value >> shift));
}

[[nodiscard]] std::uint32_t readU32(const char *input) noexcept {
    const auto *bytes = reinterpret_cast<const unsigned char *>(input);
    return (static_cast<std::uint32_t>(bytes[0]) << 24U) |
           (static_cast<std::uint32_t>(bytes[1]) << 16U) |
           (static_cast<std::uint32_t>(bytes[2]) << 8U) | bytes[3];
}

[[nodiscard]] std::uint64_t readU64(const char *input) noexcept {
    const auto *bytes = reinterpret_cast<const unsigned char *>(input);
    std::uint64_t value = 0;
    for (int index = 0; index < 8; ++index)
        value = (value << 8U) | bytes[index];
    return value;
}

[[nodiscard]] bool sizesAreValid(const std::uint8_t flags, const std::uint32_t textBytes,
                                 const std::uint32_t htmlBytes,
                                 const std::uint32_t pngBytes) noexcept {
    if ((flags & ~ValidFlags) != 0 || flags == 0)
        return false;
    if (((flags & HasText) == 0 && textBytes != 0) ||
        ((flags & HasHtml) == 0 && htmlBytes != 0) ||
        ((flags & HasImage) == 0 && pngBytes != 0))
        return false;
    return textBytes <= AgentClipboardProtocol::MaximumTextBytes &&
           htmlBytes <= AgentClipboardProtocol::MaximumHtmlBytes &&
           pngBytes <= AgentClipboardProtocol::MaximumPngBytes;
}

[[nodiscard]] std::optional<QString> strictUtf8(const QByteArray &bytes) {
    QStringDecoder decoder(QStringDecoder::Utf8);
    QString value = decoder.decode(bytes);
    if (decoder.hasError())
        return std::nullopt;
    return value;
}

} // namespace

std::optional<std::vector<QByteArray>>
AgentClipboardProtocol::encode(const ClipboardPayload &payload, const std::uint64_t transferId) {
    if (transferId == 0 || payload.isEmpty()
        || (!payload.hasText && !payload.hasHtml && !payload.hasImage))
        return std::nullopt;

    std::uint8_t flags = 0;
    QByteArray text;
    QByteArray html;
    QByteArray png;
    if (payload.hasText) {
        flags |= HasText;
        text = payload.text.toUtf8();
    }
    if (payload.hasHtml) {
        flags |= HasHtml;
        html = payload.html.toUtf8();
    }
    if (payload.hasImage) {
        const auto normalized = ClipboardMimeCodec::normalizedPng(payload.png);
        if (!normalized.has_value())
            return std::nullopt;
        flags |= HasImage;
        png = *normalized;
    }
    if (text.size() > MaximumTextBytes || html.size() > MaximumHtmlBytes ||
        png.size() > MaximumPngBytes)
        return std::nullopt;

    const qsizetype total = text.size() + html.size() + png.size();
    if (total < 0 || total > MaximumTransferBytes)
        return std::nullopt;
    QByteArray body;
    body.reserve(total);
    body.append(text);
    body.append(html);
    body.append(png);

    const qsizetype fragmentCount = std::max<qsizetype>(1, (total + MaximumChunkBytes - 1) /
                                                               MaximumChunkBytes);
    std::vector<QByteArray> fragments;
    fragments.reserve(static_cast<std::size_t>(fragmentCount));
    for (qsizetype offset = 0; offset < std::max<qsizetype>(1, total);
         offset += MaximumChunkBytes) {
        const qsizetype chunkBytes = total == 0 ? 0 : std::min(MaximumChunkBytes, total - offset);
        QByteArray fragment;
        fragment.reserve(HeaderBytes + chunkBytes);
        fragment.append(Magic.data(), static_cast<qsizetype>(Magic.size()));
        fragment.append(static_cast<char>(Version));
        fragment.append(static_cast<char>(flags));
        fragment.append('\0');
        fragment.append('\0');
        appendU64(fragment, transferId);
        appendU32(fragment, static_cast<std::uint32_t>(text.size()));
        appendU32(fragment, static_cast<std::uint32_t>(html.size()));
        appendU32(fragment, static_cast<std::uint32_t>(png.size()));
        appendU32(fragment, static_cast<std::uint32_t>(offset));
        if (chunkBytes > 0)
            fragment.append(body.constData() + offset, chunkBytes);
        fragments.push_back(std::move(fragment));
        if (total == 0)
            break;
    }
    return fragments;
}

AgentClipboardReceiveResult AgentClipboardReceiver::accept(const QByteArray &fragment,
                                                           ClipboardPayload *completed) {
    if (completed)
        completed->clear();
    if (fragment.size() < HeaderBytes ||
        !std::equal(Magic.begin(), Magic.end(), fragment.constData()) ||
        static_cast<std::uint8_t>(fragment[4]) != Version || fragment[6] != 0 ||
        fragment[7] != 0) {
        reset();
        return AgentClipboardReceiveResult::Invalid;
    }

    const auto flags = static_cast<std::uint8_t>(fragment[5]);
    const std::uint64_t transferId = readU64(fragment.constData() + 8);
    const std::uint32_t textBytes = readU32(fragment.constData() + 16);
    const std::uint32_t htmlBytes = readU32(fragment.constData() + 20);
    const std::uint32_t pngBytes = readU32(fragment.constData() + 24);
    const std::uint32_t offset = readU32(fragment.constData() + 28);
    if (transferId == 0 || !sizesAreValid(flags, textBytes, htmlBytes, pngBytes)) {
        reset();
        return AgentClipboardReceiveResult::Invalid;
    }
    const std::uint64_t total64 = static_cast<std::uint64_t>(textBytes) + htmlBytes + pngBytes;
    if (total64 > static_cast<std::uint64_t>(AgentClipboardProtocol::MaximumTransferBytes)) {
        reset();
        return AgentClipboardReceiveResult::TooLarge;
    }
    const qsizetype total = static_cast<qsizetype>(total64);
    const qsizetype chunkBytes = fragment.size() - HeaderBytes;
    if (chunkBytes > AgentClipboardProtocol::MaximumChunkBytes || offset > total ||
        chunkBytes > total - static_cast<qsizetype>(offset)) {
        reset();
        return AgentClipboardReceiveResult::Invalid;
    }

    if (offset == 0) {
        reset();
        m_transferId = transferId;
        m_flags = flags;
        m_textBytes = textBytes;
        m_htmlBytes = htmlBytes;
        m_pngBytes = pngBytes;
        m_payload.reserve(total);
    } else if (transferId != m_transferId || flags != m_flags || textBytes != m_textBytes ||
               htmlBytes != m_htmlBytes || pngBytes != m_pngBytes ||
               static_cast<qsizetype>(offset) != m_received) {
        reset();
        return AgentClipboardReceiveResult::Invalid;
    }
    if (static_cast<qsizetype>(offset) != m_received) {
        reset();
        return AgentClipboardReceiveResult::Invalid;
    }
    m_payload.append(fragment.constData() + HeaderBytes, chunkBytes);
    m_received += chunkBytes;
    if (m_received != total)
        return AgentClipboardReceiveResult::Incomplete;

    const QByteArray textBytesValue = m_payload.left(m_textBytes);
    const QByteArray htmlBytesValue = m_payload.mid(m_textBytes, m_htmlBytes);
    const QByteArray pngBytesValue = m_payload.mid(m_textBytes + m_htmlBytes, m_pngBytes);
    ClipboardPayload result;
    if ((m_flags & HasText) != 0) {
        const auto decoded = strictUtf8(textBytesValue);
        if (!decoded.has_value()) {
            reset();
            return AgentClipboardReceiveResult::Invalid;
        }
        result.hasText = true;
        result.text = *decoded;
    }
    if ((m_flags & HasHtml) != 0) {
        const auto decoded = strictUtf8(htmlBytesValue);
        if (!decoded.has_value()) {
            reset();
            return AgentClipboardReceiveResult::Invalid;
        }
        result.hasHtml = true;
        result.html = *decoded;
    }
    if ((m_flags & HasImage) != 0) {
        const auto normalized = ClipboardMimeCodec::normalizedPng(pngBytesValue);
        if (!normalized.has_value()) {
            reset();
            return AgentClipboardReceiveResult::Invalid;
        }
        result.hasImage = true;
        result.png = *normalized;
    }
    if (completed)
        *completed = std::move(result);
    reset();
    return AgentClipboardReceiveResult::Complete;
}

void AgentClipboardReceiver::reset() noexcept {
    m_transferId = 0;
    m_flags = 0;
    m_textBytes = 0;
    m_htmlBytes = 0;
    m_pngBytes = 0;
    m_received = 0;
    if (!m_payload.isEmpty())
        m_payload.fill('\0');
    m_payload.clear();
    m_payload.squeeze();
}

} // namespace remote::agent
