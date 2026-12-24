#include "agent/AgentWaylandPipeWireCapture.h"

#include "agent/AgentWaylandPortal.h"

#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>

#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/param/video/raw.h>
#include <spa/pod/builder.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <utility>

#include <unistd.h>

namespace remote::agent {

struct AgentWaylandPipeWireCapture::Impl {
    explicit Impl(AgentWaylandPortal *portal) : owner(portal) {}

    bool start(int fd, const uint nodeId, const QSize preferredSize, const int maxFps,
               QString *error) {
        stop();
        stopping = false;
        wasStreaming = false;
        pw_init(nullptr, nullptr);
        loop = pw_thread_loop_new("remote-wayland-capture", nullptr);
        if (!loop) {
            if (error)
                *error = QStringLiteral("无法创建 PipeWire 采集线程。");
            ::close(fd);
            return false;
        }
        context = pw_context_new(pw_thread_loop_get_loop(loop), nullptr, 0);
        core = context ? pw_context_connect_fd(context, fd, nullptr, 0) : nullptr;
        if (!core) {
            if (error)
                *error = QStringLiteral("无法连接桌面门户提供的 PipeWire 通道。");
            if (!context)
                ::close(fd);
            stop();
            return false;
        }
        stream = pw_stream_new(core, "PlaDesk Wayland desktop",
                               pw_properties_new(PW_KEY_MEDIA_TYPE, "Video",
                                                 PW_KEY_MEDIA_CATEGORY, "Capture",
                                                 PW_KEY_MEDIA_ROLE, "Screen", nullptr));
        if (!stream) {
            if (error)
                *error = QStringLiteral("无法创建 PipeWire 视频流。");
            stop();
            return false;
        }
        static const pw_stream_events events{
            PW_VERSION_STREAM_EVENTS,
            nullptr,
            &Impl::stateChanged,
            nullptr,
            nullptr,
            &Impl::formatChanged,
            nullptr,
            nullptr,
            &Impl::process,
            nullptr,
            nullptr,
            nullptr,
        };
        pw_stream_add_listener(stream, &streamListener, &events, this);

        std::array<std::byte, 2048> storage{};
        spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage.data(), storage.size());
        const spa_pod *params[1];
        if (preferredSize.isValid() && maxFps > 0) {
            const spa_rectangle size{static_cast<std::uint32_t>(preferredSize.width()),
                                     static_cast<std::uint32_t>(preferredSize.height())};
            const spa_fraction frameRate{static_cast<std::uint32_t>(maxFps), 1U};
            params[0] = static_cast<const spa_pod *>(spa_pod_builder_add_object(
                &builder, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
                SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
                SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
                SPA_FORMAT_VIDEO_format,
                SPA_POD_CHOICE_ENUM_Id(4, SPA_VIDEO_FORMAT_RGBA, SPA_VIDEO_FORMAT_RGBx,
                                       SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_BGRx),
                SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&size),
                SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&frameRate)));
        } else {
            params[0] = static_cast<const spa_pod *>(spa_pod_builder_add_object(
                &builder, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
                SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
                SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
                SPA_FORMAT_VIDEO_format,
                SPA_POD_CHOICE_ENUM_Id(4, SPA_VIDEO_FORMAT_RGBA, SPA_VIDEO_FORMAT_RGBx,
                                       SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_BGRx)));
        }
        const int connected = pw_stream_connect(
            stream, PW_DIRECTION_INPUT, nodeId,
            static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT |
                                         PW_STREAM_FLAG_MAP_BUFFERS),
            params, 1);
        if (connected < 0 || pw_thread_loop_start(loop) < 0) {
            if (error)
                *error = QStringLiteral("PipeWire 无法启动屏幕采集。");
            stop();
            return false;
        }
        return true;
    }

    void stop() {
        stopping = true;
        if (loop)
            pw_thread_loop_stop(loop);
        if (stream) {
            spa_hook_remove(&streamListener);
            pw_stream_destroy(stream);
            stream = nullptr;
        }
        if (core) {
            pw_core_disconnect(core);
            core = nullptr;
        }
        if (context) {
            pw_context_destroy(context);
            context = nullptr;
        }
        if (loop) {
            pw_thread_loop_destroy(loop);
            loop = nullptr;
        }
        width = 0;
        height = 0;
        format = SPA_VIDEO_FORMAT_UNKNOWN;
        QMutexLocker locker(&frameMutex);
        frame = {};
        framePool = {};
        nextFrameSlot = 0;
        wasStreaming = false;
        ++generation;
    }

    [[nodiscard]] QImage latest(std::uint64_t *currentGeneration) const {
        QMutexLocker locker(&frameMutex);
        if (currentGeneration)
            *currentGeneration = generation;
        return frame;
    }

    static void stateChanged(void *data, pw_stream_state, const pw_stream_state state,
                             const char *error) {
        auto *self = static_cast<Impl *>(data);
        if (state == PW_STREAM_STATE_STREAMING) {
            self->wasStreaming = true;
            return;
        }
        const bool sourceVanished = state == PW_STREAM_STATE_UNCONNECTED &&
                                    self->wasStreaming && !self->stopping;
        if (state != PW_STREAM_STATE_ERROR && !sourceVanished)
            return;
        const QString message = QStringLiteral("PipeWire 屏幕流失败：%1")
                                    .arg(QString::fromUtf8(
                                        error ? error : sourceVanished
                                            ? "physical display stream disconnected"
                                            : "unknown error"));
        QMetaObject::invokeMethod(self->owner, [owner = self->owner, message] {
            owner->handlePipeWireFailure(message);
        });
    }

    static void formatChanged(void *data, const uint32_t id, const spa_pod *param) {
        if (id != SPA_PARAM_Format || !param)
            return;
        auto *self = static_cast<Impl *>(data);
        spa_video_info_raw info{};
        if (spa_format_video_raw_parse(param, &info) < 0)
            return;
        self->width = info.size.width;
        self->height = info.size.height;
        self->format = info.format;
        const QSize negotiatedSize(static_cast<int>(info.size.width),
                                   static_cast<int>(info.size.height));
        QMetaObject::invokeMethod(self->owner, [owner = self->owner, negotiatedSize] {
            owner->updateNegotiatedStreamSize(negotiatedSize);
        });
    }

    static void process(void *data) {
        auto *self = static_cast<Impl *>(data);
        pw_buffer *buffer = pw_stream_dequeue_buffer(self->stream);
        if (!buffer)
            return;
        spa_buffer *spaBuffer = buffer->buffer;
        if (!spaBuffer || spaBuffer->n_datas == 0 || self->width == 0 || self->height == 0) {
            pw_stream_queue_buffer(self->stream, buffer);
            return;
        }
        const spa_data &plane = spaBuffer->datas[0];
        const spa_chunk *chunk = plane.chunk;
        if (!plane.data || !chunk || (chunk->flags & SPA_CHUNK_FLAG_CORRUPTED) != 0) {
            pw_stream_queue_buffer(self->stream, buffer);
            return;
        }
        const int stride =
            chunk->stride > 0 ? chunk->stride : static_cast<int>(self->width * 4U);
        const auto rowBytes = static_cast<std::size_t>(self->width) * 4U;
        const auto needed = static_cast<std::uint64_t>(stride) * (self->height - 1U) + rowBytes;
        const auto offset =
            static_cast<std::size_t>(chunk->offset % std::max(plane.maxsize, 1U));
        if (stride < static_cast<int>(rowBytes) || offset + needed > plane.maxsize) {
            pw_stream_queue_buffer(self->stream, buffer);
            return;
        }
        QImage::Format imageFormat = QImage::Format_Invalid;
        switch (self->format) {
        case SPA_VIDEO_FORMAT_BGRx: imageFormat = QImage::Format_RGB32; break;
        case SPA_VIDEO_FORMAT_BGRA: imageFormat = QImage::Format_ARGB32; break;
        case SPA_VIDEO_FORMAT_RGBx: imageFormat = QImage::Format_RGBX8888; break;
        case SPA_VIDEO_FORMAT_RGBA: imageFormat = QImage::Format_RGBA8888; break;
        default: break;
        }
        if (imageFormat == QImage::Format_Invalid || needed > chunk->size) {
            pw_stream_queue_buffer(self->stream, buffer);
            return;
        }
        QImage *image = nullptr;
        // PipeWire owns its mapped buffer and may recycle it as soon as it is
        // queued, so an asynchronous encoder cannot safely reference it
        // directly.  Reuse one of three owned CPU images whenever no consumer
        // still shares it; under sustained encoder pressure the oldest slot is
        // replaced while its old storage remains alive through QImage's shared
        // ownership.  This preserves safety and bounds the steady-state
        // allocation rate without retaining PipeWire buffers.
        for (std::size_t attempt = 0; attempt < self->framePool.size(); ++attempt) {
            const std::size_t index = (self->nextFrameSlot + attempt) % self->framePool.size();
            QImage &candidate = self->framePool[index];
            if (!candidate.isNull() && candidate.size() == QSize(static_cast<int>(self->width),
                                                                 static_cast<int>(self->height)) &&
                candidate.format() == imageFormat && candidate.isDetached()) {
                image = &candidate;
                self->nextFrameSlot = (index + 1U) % self->framePool.size();
                break;
            }
        }
        if (!image) {
            QImage &candidate = self->framePool[self->nextFrameSlot];
            candidate = QImage(static_cast<int>(self->width), static_cast<int>(self->height),
                               imageFormat);
            image = &candidate;
            self->nextFrameSlot = (self->nextFrameSlot + 1U) % self->framePool.size();
        }
        if (!image->isNull()) {
            const auto *source = static_cast<const unsigned char *>(plane.data) + offset;
            for (int row = 0; row < image->height(); ++row) {
                std::memcpy(image->scanLine(row),
                            source + static_cast<std::size_t>(row) * stride, rowBytes);
            }
            image->setDevicePixelRatio(1.0);
            QMutexLocker locker(&self->frameMutex);
            self->frame = *image;
            ++self->generation;
        }
        pw_stream_queue_buffer(self->stream, buffer);
    }

    AgentWaylandPortal *owner = nullptr;
    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_stream *stream = nullptr;
    spa_hook streamListener{};
    uint32_t width = 0;
    uint32_t height = 0;
    spa_video_format format = SPA_VIDEO_FORMAT_UNKNOWN;
    mutable QMutex frameMutex;
    QImage frame;
    std::array<QImage, 3> framePool;
    std::size_t nextFrameSlot = 0;
    std::uint64_t generation = 0;
    bool stopping = false;
    bool wasStreaming = false;
};

AgentWaylandPipeWireCapture::AgentWaylandPipeWireCapture(AgentWaylandPortal *owner)
    : m_impl(std::make_unique<Impl>(owner)) {}

AgentWaylandPipeWireCapture::~AgentWaylandPipeWireCapture() { stop(); }

bool AgentWaylandPipeWireCapture::start(const int fd, const uint nodeId,
                                        const QSize preferredSize, const int maxFps,
                                        QString *error) {
    return m_impl->start(fd, nodeId, preferredSize, maxFps, error);
}

void AgentWaylandPipeWireCapture::stop() {
    if (m_impl)
        m_impl->stop();
}

QImage AgentWaylandPipeWireCapture::latest(std::uint64_t *generation) const {
    return m_impl ? m_impl->latest(generation) : QImage{};
}

} // namespace remote::agent
