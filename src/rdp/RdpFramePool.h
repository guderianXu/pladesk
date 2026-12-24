#pragma once

#include <QImage>
#include <array>
#include <cstring>
#include <mutex>

namespace remote {

class RdpFramePool {
public:
    // Record each paint before GDI resets its invalid region. A slot may be
    // retained for several publications, so each needs its own damage history.
    void noteDamage(const QRect &damage)
    {
        std::lock_guard lock(m_mutex);
        ++m_revision;
        m_painted = true;
        for (auto &slot : m_frames) {
            if (slot.image.isNull())
                continue;
            const QRect bounds = slot.image.rect();
            slot.damage |= damage.isValid() && bounds.contains(damage) ? damage : bounds;
        }
    }

    QImage copy(const QImage &source, bool usePaintDamage = false, qsizetype *bytesCopied = nullptr)
    {
        if (bytesCopied)
            *bytesCopied = 0;
        if (source.isNull() || source.format() != QImage::Format_ARGB32) {
            clear();
            return {};
        }
        QImage frame;
        QRect damage;
        quint64 revision;
        {
            std::lock_guard lock(m_mutex);
            revision = ++m_revision;
            for (auto &slot : m_frames) {
                if (slot.image.isNull())
                    continue;
                if (!usePaintDamage || !m_painted || slot.image.size() != source.size())
                    slot.damage = slot.image.rect();
                if (frame.isNull() && slot.image.size() == source.size() && slot.image.isDetached()) {
                    frame.swap(slot.image);
                    damage = slot.damage;
                }
            }
            m_painted = false;
        }
        qsizetype written;
        if (frame.isNull()) {
            frame = source.copy();
            if (frame.isNull())
                return {};
            written = frame.sizeInBytes();
        } else {
            if (!damage.isValid())
                damage = source.rect();
            auto *dst = frame.bits(); // advances the cache key
            const qsizetype rowBytes = qsizetype(damage.width()) * 4;
            written = rowBytes * damage.height();
            if (rowBytes == source.bytesPerLine() && rowBytes == frame.bytesPerLine()) {
                std::memcpy(dst + damage.y() * rowBytes, source.constScanLine(damage.y()), written);
            } else {
                const qsizetype x = qsizetype(damage.x()) * 4;
                for (int y = damage.top(); y <= damage.bottom(); ++y)
                    std::memcpy(dst + y * frame.bytesPerLine() + x, source.constScanLine(y) + x, rowBytes);
            }
        }
        if (bytesCopied)
            *bytesCopied = written;
        std::lock_guard lock(m_mutex);
        // Don't reinsert a snapshot across a reset or a concurrent paint.
        if (revision == m_revision) {
            for (auto &slot : m_frames) {
                if (slot.image.isNull() || slot.image.size() != frame.size()) {
                    slot = {frame, {}};
                    break;
                }
            }
        }
        return frame;
    }

    void clear()
    {
        decltype(m_frames) retired;
        std::lock_guard lock(m_mutex);
        ++m_revision;
        m_painted = false;
        retired.swap(m_frames);
    }

private:
    struct Slot {
        QImage image;
        QRect damage;
    };
    std::mutex m_mutex;
    std::array<Slot, 3> m_frames;
    quint64 m_revision = 0;
    bool m_painted = false;
};

} // namespace remote
