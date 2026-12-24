#include "agent/AgentDesktopStream.h"

#include "agent/AgentRtpVideoTransport.h"
#include "agent/AgentTransport.h"

#include <QMetaObject>
#include <QThread>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace remote::agent {
namespace {

constexpr int MaximumFrameRate = 60;
constexpr int MinimumJpegQuality = 1;
constexpr int MaximumJpegQuality = 100;
constexpr int MaximumScreenIndex = 63;
// At 4 Mbps, 64 KiB is already about one frame interval plus 115 ms of
// queued video.  React before the stream becomes seconds behind interaction.
constexpr int OverloadBufferedBytes = 64 * 1024;
constexpr int CaptureSuppressionBufferedBytes = 128 * 1024;
constexpr int RecoveryBufferedBytes = 16 * 1024;
constexpr int OverloadRttMs = 250;
constexpr int RecoveryRttMs = 225;
constexpr int OverloadSamplesBeforeStep = 8;
constexpr int HealthySamplesBeforeStep = 180;

[[nodiscard]] bool validDimensions(const QImage &image) {
    const auto width = image.width();
    const auto height = image.height();
    if (image.isNull() || width <= 0 || height <= 0 ||
        width > static_cast<int>(AgentVideoProtocol::MaximumWidth) ||
        height > static_cast<int>(AgentVideoProtocol::MaximumHeight))
        return false;
    return static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) <=
           AgentVideoProtocol::MaximumPixels;
}

[[nodiscard]] bool validDimensions(const std::uint32_t width, const std::uint32_t height) {
    if (width == 0 || height == 0 || width > AgentVideoProtocol::MaximumWidth ||
        height > AgentVideoProtocol::MaximumHeight)
        return false;
    return static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) <=
           AgentVideoProtocol::MaximumPixels;
}

class H264BitReader final {
  public:
    explicit H264BitReader(const QByteArray &bytes) : m_bytes(bytes) {}

    [[nodiscard]] bool bit(unsigned int *value) {
        return bits(1, value);
    }
    [[nodiscard]] bool bits(const int count, unsigned int *value) {
        if (!value || count < 0 || count > 24 || m_offset + count > m_bytes.size() * 8)
            return false;
        unsigned int result = 0;
        for (int index = 0; index < count; ++index) {
            result =
                (result << 1U) |
                ((static_cast<unsigned char>(m_bytes.at(m_offset / 8)) >> (7 - (m_offset % 8))) &
                 1U);
            ++m_offset;
        }
        *value = result;
        return true;
    }
    [[nodiscard]] bool ue(unsigned int *value) {
        int zeroes = 0;
        unsigned int next = 0;
        while (zeroes < 24 && bit(&next) && next == 0)
            ++zeroes;
        if (next != 1)
            return false;
        unsigned int suffix = 0;
        return bits(zeroes, &suffix) && ((*value = ((1U << zeroes) - 1U) + suffix), true);
    }
    [[nodiscard]] bool se(int *value) {
        if (!value)
            return false;
        unsigned int codeNum = 0;
        if (!ue(&codeNum))
            return false;
        const int magnitude = static_cast<int>((codeNum + 1U) / 2U);
        *value = (codeNum & 1U) != 0U ? magnitude : -magnitude;
        return true;
    }

  private:
    const QByteArray &m_bytes;
    int m_offset = 0;
};

[[nodiscard]] bool skipH264ScalingList(H264BitReader *reader, const int size) {
    if (!reader || size <= 0)
        return false;
    int lastScale = 8;
    int nextScale = 8;
    for (int index = 0; index < size; ++index) {
        if (nextScale != 0) {
            int deltaScale = 0;
            if (!reader->se(&deltaScale))
                return false;
            nextScale = (lastScale + deltaScale + 256) & 0xff;
        }
        lastScale = nextScale == 0 ? lastScale : nextScale;
    }
    return true;
}

[[nodiscard]] bool h264DimensionsFromSps(const QByteArray &accessUnit, std::uint32_t *width,
                                         std::uint32_t *height) {
    if (!width || !height)
        return false;
    int start = -1;
    int nalStart = -1;
    for (int index = 0; index + 4 < accessUnit.size(); ++index) {
        const bool longStart = accessUnit.at(index) == 0 && accessUnit.at(index + 1) == 0 &&
                               accessUnit.at(index + 2) == 0 && accessUnit.at(index + 3) == 1;
        const bool shortStart = accessUnit.at(index) == 0 && accessUnit.at(index + 1) == 0 &&
                                accessUnit.at(index + 2) == 1;
        if (!longStart && !shortStart)
            continue;
        nalStart = index + (longStart ? 4 : 3);
        if (nalStart < accessUnit.size() &&
            (static_cast<unsigned char>(accessUnit.at(nalStart)) & 0x1fU) == 7U) {
            start = nalStart + 1;
            break;
        }
        index = nalStart - 1;
    }
    if (start < 0)
        return false;
    int end = accessUnit.size();
    for (int index = start; index + 3 < accessUnit.size(); ++index) {
        if (accessUnit.at(index) == 0 && accessUnit.at(index + 1) == 0 &&
            ((accessUnit.at(index + 2) == 1) ||
             (index + 3 < accessUnit.size() && accessUnit.at(index + 2) == 0 &&
              accessUnit.at(index + 3) == 1))) {
            end = index;
            break;
        }
    }
    QByteArray rbsp;
    rbsp.reserve(end - start);
    int zeroes = 0;
    for (int index = start; index < end; ++index) {
        const unsigned char byte = static_cast<unsigned char>(accessUnit.at(index));
        if (zeroes >= 2 && byte == 3) {
            zeroes = 0;
            continue;
        }
        rbsp.append(static_cast<char>(byte));
        zeroes = byte == 0 ? zeroes + 1 : 0;
    }
    H264BitReader reader(rbsp);
    unsigned int profile = 0, ignored = 0, spsId = 0;
    if (!reader.bits(8, &profile) || !reader.bits(8, &ignored) || !reader.bits(8, &ignored) ||
        !reader.ue(&spsId))
        return false;
    unsigned int chromaFormatIdc = 1;
    unsigned int separateColourPlane = 0;
    // VAAPI/NVENC/Media Foundation commonly emit High-profile H.264.  Those
    // SPSes add chroma and optional scaling-list fields before the common
    // picture dimensions.  Parse and skip those fields rather than treating
    // a valid hardware access unit as an undecodable frame.
    constexpr std::array<unsigned int, 13> HighProfiles = {44U,  83U,  86U,  100U, 110U, 118U, 122U,
                                                           128U, 134U, 135U, 138U, 139U, 244U};
    if (std::find(HighProfiles.cbegin(), HighProfiles.cend(), profile) != HighProfiles.cend()) {
        if (!reader.ue(&chromaFormatIdc) || chromaFormatIdc > 3)
            return false;
        if (chromaFormatIdc == 3 && !reader.bit(&separateColourPlane))
            return false;
        unsigned int ignoredHighProfileValue = 0;
        if (!reader.ue(&ignoredHighProfileValue) || !reader.ue(&ignoredHighProfileValue) ||
            !reader.bit(&ignored) || !reader.bit(&ignored))
            return false;
        if (ignored != 0) {
            const int scalingListCount = chromaFormatIdc == 3 ? 12 : 8;
            for (int index = 0; index < scalingListCount; ++index) {
                unsigned int present = 0;
                if (!reader.bit(&present))
                    return false;
                if (present != 0 && !skipH264ScalingList(&reader, index < 6 ? 16 : 64))
                    return false;
            }
        }
    }
    unsigned int value = 0;
    if (!reader.ue(&value) || !reader.ue(&value))
        return false;
    if (value == 0) {
        if (!reader.ue(&value))
            return false;
    } else if (value == 1) {
        if (!reader.bit(&ignored) || !reader.ue(&value) || !reader.ue(&value) || !reader.ue(&value))
            return false;
        for (unsigned int index = 0; index < value; ++index) {
            unsigned int delta = 0;
            if (!reader.ue(&delta))
                return false;
        }
    }
    unsigned int widthMbs = 0, heightMapUnits = 0, frameMbsOnly = 0, crop = 0;
    if (!reader.ue(&value) || !reader.bit(&ignored) || !reader.ue(&widthMbs) ||
        !reader.ue(&heightMapUnits) || !reader.bit(&frameMbsOnly) ||
        (!frameMbsOnly && !reader.bit(&ignored)) || !reader.bit(&ignored) || !reader.bit(&crop))
        return false;
    unsigned int left = 0, right = 0, top = 0, bottom = 0;
    if (crop &&
        (!reader.ue(&left) || !reader.ue(&right) || !reader.ue(&top) || !reader.ue(&bottom)))
        return false;
    const unsigned int chromaArrayType = separateColourPlane != 0 ? 0 : chromaFormatIdc;
    const std::uint32_t cropUnitX = chromaArrayType == 1 || chromaArrayType == 2 ? 2U : 1U;
    const std::uint32_t cropUnitY = (chromaArrayType == 1 ? 2U : 1U) * (2U - frameMbsOnly);
    const std::uint32_t codedWidth = (widthMbs + 1U) * 16U;
    const std::uint32_t codedHeight = (heightMapUnits + 1U) * 16U * (2U - frameMbsOnly);
    const std::uint32_t horizontalCrop = (left + right) * cropUnitX;
    const std::uint32_t verticalCrop = (top + bottom) * cropUnitY;
    if (horizontalCrop >= codedWidth || verticalCrop >= codedHeight)
        return false;
    const std::uint32_t parsedWidth = codedWidth - horizontalCrop;
    const std::uint32_t parsedHeight = codedHeight - verticalCrop;
    if (!validDimensions(parsedWidth, parsedHeight))
        return false;
    *width = parsedWidth;
    *height = parsedHeight;
    return true;
}

[[nodiscard]] QString codecDiagnostic(const AgentMediaCodecStatus &status,
                                      const QString &operation) {
    const QString backend =
        status.backend.isEmpty() ? QStringLiteral("未知后端") : status.backend;
    if (status.unavailabilityReason.isEmpty())
        return QStringLiteral("桌面%1失败（%2）。").arg(operation, backend);
    return QStringLiteral("桌面%1失败（%2）：%3")
        .arg(operation, backend, status.unavailabilityReason);
}

[[nodiscard]] std::uint64_t nowMicros() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

} // namespace

struct AgentDesktopStream::Impl : std::enable_shared_from_this<AgentDesktopStream::Impl> {
    struct Metrics {
        std::atomic<int> route{static_cast<int>(VideoRoute::Unknown)};
        std::atomic<std::uint64_t> capturedFrames{0};
        std::atomic<std::uint64_t> encodedFrames{0};
        std::atomic<std::uint64_t> receivedFrames{0};
        std::atomic<std::uint64_t> decodedFrames{0};
        std::atomic<std::uint64_t> droppedBeforeEncode{0};
        std::atomic<std::uint64_t> droppedBeforeDecode{0};
        std::atomic<std::uint64_t> droppedBeforePresentation{0};
        std::atomic<std::uint64_t> rejectedSendFrames{0};
        std::atomic<std::uint64_t> encodedFrameBytes{0};
        std::atomic<std::uint64_t> captureDurationMicros{0};
        std::atomic<std::uint64_t> encodeQueueMicros{0};
        std::atomic<std::uint64_t> encodeDurationMicros{0};
        std::atomic<std::uint64_t> decodeQueueMicros{0};
        std::atomic<std::uint64_t> decodeDurationMicros{0};
        std::atomic<std::uint64_t> presentationQueueMicros{0};

        void reset() noexcept {
            route.store(static_cast<int>(VideoRoute::Unknown), std::memory_order_relaxed);
            capturedFrames.store(0, std::memory_order_relaxed);
            encodedFrames.store(0, std::memory_order_relaxed);
            receivedFrames.store(0, std::memory_order_relaxed);
            decodedFrames.store(0, std::memory_order_relaxed);
            droppedBeforeEncode.store(0, std::memory_order_relaxed);
            droppedBeforeDecode.store(0, std::memory_order_relaxed);
            droppedBeforePresentation.store(0, std::memory_order_relaxed);
            rejectedSendFrames.store(0, std::memory_order_relaxed);
            encodedFrameBytes.store(0, std::memory_order_relaxed);
            captureDurationMicros.store(0, std::memory_order_relaxed);
            encodeQueueMicros.store(0, std::memory_order_relaxed);
            encodeDurationMicros.store(0, std::memory_order_relaxed);
            decodeQueueMicros.store(0, std::memory_order_relaxed);
            decodeDurationMicros.store(0, std::memory_order_relaxed);
            presentationQueueMicros.store(0, std::memory_order_relaxed);
        }
    };

    struct Dispatch : std::enable_shared_from_this<Dispatch> {
        explicit Dispatch(Metrics *metricsIn) : metrics(metricsIn) {}

        std::mutex mutex;
        AgentDesktopStream *owner = nullptr;
        std::optional<std::function<void(AgentDesktopStream *)>> latestMediaAction;
        bool mediaDeliveryPosted = false;
        Metrics *metrics = nullptr;

        void post(std::function<void(AgentDesktopStream *)> action) {
            std::shared_ptr<Dispatch> self = shared_from_this();
            std::lock_guard lock(mutex);
            if (!owner)
                return;
            QMetaObject::invokeMethod(
                owner,
                [self = std::move(self), action = std::move(action)] {
                    AgentDesktopStream *target = nullptr;
                    {
                        std::lock_guard lock(self->mutex);
                        target = self->owner;
                    }
                    if (target)
                        action(target);
                },
                Qt::QueuedConnection);
        }

        // Decoding can finish faster than the Qt render thread can present
        // callbacks. Keep one queued delivery and replace its payload with the
        // newest complete image instead of growing an event backlog. Encoded
        // H.264 output must not use this path: dropping an already encoded P
        // frame would invalidate references in subsequent access units.
        void postLatestMedia(std::function<void(AgentDesktopStream *)> action) {
            std::shared_ptr<Dispatch> self = shared_from_this();
            AgentDesktopStream *target = nullptr;
            {
                std::lock_guard lock(mutex);
                if (!owner)
                    return;
                if (latestMediaAction && metrics)
                    metrics->droppedBeforePresentation.fetch_add(1, std::memory_order_relaxed);
                latestMediaAction = std::move(action);
                if (mediaDeliveryPosted)
                    return;
                mediaDeliveryPosted = true;
                target = owner;
            }
            QMetaObject::invokeMethod(
                target,
                [self = std::move(self)] {
                    AgentDesktopStream *owner = nullptr;
                    std::optional<std::function<void(AgentDesktopStream *)>> action;
                    {
                        std::lock_guard lock(self->mutex);
                        owner = self->owner;
                        action = std::move(self->latestMediaAction);
                        self->latestMediaAction.reset();
                        self->mediaDeliveryPosted = false;
                    }
                    if (owner && action)
                        (*action)(owner);
                },
                Qt::QueuedConnection);
        }

        void detach() {
            std::lock_guard lock(mutex);
            owner = nullptr;
            latestMediaAction.reset();
        }
    };

    struct RawJob {
        QImage image;
        std::uint64_t frameId = 0;
        std::uint64_t timestampMicros = 0;
        std::uint64_t queuedMicros = 0;
        std::uint64_t generation = 0;
        int jpegQuality = 0;
    };

    struct DecodeJob {
        AgentVideoFrame frame;
        std::uint64_t queuedMicros = 0;
        std::uint64_t generation = 0;
    };

    Impl(AgentDesktopStream *owner, std::shared_ptr<const AgentDesktopStreamCodec> codecIn)
        : dispatch(std::make_shared<Dispatch>(&metrics)), codec(std::move(codecIn)) {
        dispatch->owner = owner;
        worker = std::thread([this] { run(); });
    }

    ~Impl() {
        shutdown();
    }

    void enqueueRaw(RawJob job) {
        {
            std::lock_guard lock(mutex);
            if (stopping)
                return;
            if (rawJob)
                metrics.droppedBeforeEncode.fetch_add(1, std::memory_order_relaxed);
            rawJob = std::move(job);
        }
        wake.notify_one();
    }

    void enqueueDecode(DecodeJob job) {
        {
            std::lock_guard lock(mutex);
            if (stopping)
                return;
            if (decodeJob)
                metrics.droppedBeforeDecode.fetch_add(1, std::memory_order_relaxed);
            decodeJob = std::move(job);
        }
        wake.notify_one();
    }

    [[nodiscard]] bool hasPendingRawJob() {
        std::lock_guard lock(mutex);
        return rawJob.has_value();
    }

    void cancelPending() {
        std::lock_guard lock(mutex);
        rawJob.reset();
        decodeJob.reset();
    }

    void shutdown() {
        {
            std::lock_guard lock(mutex);
            if (stopping)
                return;
            stopping = true;
            rawJob.reset();
            decodeJob.reset();
        }
        wake.notify_one();
        if (worker.joinable())
            worker.join();
    }

    void run() {
        for (;;) {
            std::optional<RawJob> raw;
            std::optional<DecodeJob> decode;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return stopping || rawJob || decodeJob; });
                if (stopping)
                    return;
                if (decodeJob) {
                    decode = std::move(*decodeJob);
                    decodeJob.reset();
                } else {
                    raw = std::move(*rawJob);
                    rawJob.reset();
                }
            }
            if (raw)
                processRaw(std::move(*raw));
            else if (decode)
                processDecode(std::move(*decode));
        }
    }

    void processRaw(RawJob job) {
        const std::uint64_t encodeStartedMicros = nowMicros();
        metrics.encodeQueueMicros.store(
            encodeStartedMicros >= job.queuedMicros ? encodeStartedMicros - job.queuedMicros : 0,
            std::memory_order_relaxed);
        AgentMediaEncodeResult result;
        try {
            result = codec->encodeWithMetadata(job.image, job.jpegQuality, job.frameId,
                                               job.timestampMicros);
        } catch (...) {
            dispatch->post([generation = job.generation](AgentDesktopStream *owner) {
                owner->reportDiagnostic(QStringLiteral("桌面画面编码失败。"),
                                        generation);
            });
            return;
        }
        const std::uint64_t encodeFinishedMicros = nowMicros();
        metrics.encodeDurationMicros.store(
            encodeFinishedMicros >= encodeStartedMicros
                ? encodeFinishedMicros - encodeStartedMicros
                : 0,
            std::memory_order_relaxed);
        // Hardware encoders can accept an input frame and return EAGAIN until
        // their bounded internal pipeline has an access unit.  That is not a
        // codec error and must not poison FallbackMediaCodec into JPEG mode.
        if (result.pending)
            return;
        if (!result.frame || result.frame->encoded.isEmpty() ||
            static_cast<std::size_t>(result.frame->encoded.size()) >
                AgentVideoProtocol::MaximumEncodedFrameBytes ||
            !validDimensions(result.frame->width, result.frame->height)) {
            const QString message = codecDiagnostic(codec->status(), QStringLiteral("编码"));
            dispatch->post([generation = job.generation,
                            message = std::move(message)](AgentDesktopStream *owner) {
                owner->reportDiagnostic(message, generation);
            });
            return;
        }
        AgentVideoFrame frame;
        frame.codec = result.frame->codec;
        frame.frameId = result.frame->frameId;
        frame.captureTimestampMicros = result.frame->captureTimestampMicros;
        frame.width = result.frame->width;
        frame.height = result.frame->height;
        frame.encoded = std::move(result.frame->encoded);
        metrics.encodedFrames.fetch_add(1, std::memory_order_relaxed);
        metrics.encodedFrameBytes.store(static_cast<std::uint64_t>(frame.encoded.size()),
                                        std::memory_order_relaxed);
        dispatch->post([generation = job.generation,
                        frame = std::move(frame)](AgentDesktopStream *owner) mutable {
            owner->encodedReady(std::move(frame), generation);
        });
    }

    void processDecode(DecodeJob job) {
        const std::uint64_t decodeStartedMicros = nowMicros();
        metrics.decodeQueueMicros.store(
            decodeStartedMicros >= job.queuedMicros ? decodeStartedMicros - job.queuedMicros : 0,
            std::memory_order_relaxed);
        AgentMediaDecodeResult result;
        try {
            result = codec->decodeResult(job.frame);
        } catch (...) {
            dispatch->post([generation = job.generation](AgentDesktopStream *owner) {
                owner->reportDiagnostic(QStringLiteral("桌面画面解码失败。"),
                                        generation);
            });
            return;
        }
        const std::uint64_t decodeFinishedMicros = nowMicros();
        metrics.decodeDurationMicros.store(
            decodeFinishedMicros >= decodeStartedMicros
                ? decodeFinishedMicros - decodeStartedMicros
                : 0,
            std::memory_order_relaxed);
        // FFmpeg may consume an access unit before it has a displayable
        // frame.  This is normal decoder latency, not an invalid stream or a
        // reason to make the fallback codec select JPEG.
        if (result.pending)
            return;
        std::optional<QImage> image = std::move(result.image);
        if (!image || !validDimensions(*image) ||
            image->width() != static_cast<int>(job.frame.width) ||
            image->height() != static_cast<int>(job.frame.height)) {
            const QString message = codecDiagnostic(codec->status(), QStringLiteral("解码"));
            dispatch->post([generation = job.generation,
                            message = std::move(message)](AgentDesktopStream *owner) {
                owner->reportDiagnostic(message, generation);
            });
            return;
        }
        image->setDevicePixelRatio(1.0);
        *image = image->convertToFormat(QImage::Format_RGBA8888);
        if (image->isNull()) {
            dispatch->post([generation = job.generation](AgentDesktopStream *owner) {
                owner->reportDiagnostic(QStringLiteral("桌面画面解码失败。"),
                                        generation);
            });
            return;
        }
        metrics.decodedFrames.fetch_add(1, std::memory_order_relaxed);
        dispatch->postLatestMedia([generation = job.generation, frame = std::move(job.frame),
                                   image = std::move(*image),
                                   decodeFinishedMicros](AgentDesktopStream *owner) mutable {
            owner->decodedReady(std::move(image), std::move(frame), generation,
                                decodeFinishedMicros);
        });
    }

    Metrics metrics;
    std::shared_ptr<Dispatch> dispatch;
    std::shared_ptr<const AgentDesktopStreamCodec> codec;
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<RawJob> rawJob;
    std::optional<DecodeJob> decodeJob;
    bool stopping = false;
    std::thread worker;
};

AgentDesktopStream::AgentDesktopStream(std::shared_ptr<const AgentScreenCapture> capture,
                                       std::shared_ptr<const AgentDesktopStreamCodec> codec,
                                       QObject *parent)
    : QObject(parent), m_capture(std::move(capture)), m_captureTimer(this) {
    if (!m_capture)
        m_capture = std::make_shared<AgentScreenCapture>();
    if (!codec)
        codec = createAgentMediaCodec();
    m_impl = std::make_shared<Impl>(this, std::move(codec));
    m_captureTimer.setTimerType(Qt::PreciseTimer);
    m_captureTimer.setSingleShot(true);
    connect(&m_captureTimer, &QTimer::timeout, this, &AgentDesktopStream::captureNextFrame);
}

AgentDesktopStream::~AgentDesktopStream() {
    stop();
    m_impl->dispatch->detach();
    m_impl->shutdown();
}

AgentDesktopStream::AdaptiveSettings
AgentDesktopStream::adaptiveSettingsFor(const Settings &settings, int pressure) noexcept {
    pressure = std::clamp(pressure, 0, 3);
    AdaptiveSettings result{settings.framesPerSecond, settings.jpegQuality, 100};
    switch (pressure) {
    case 3:
        result.framesPerSecond = std::max(10, settings.framesPerSecond / 2);
        result.jpegQuality = std::max(50, settings.jpegQuality - 15);
        result.scalePercent = 85;
        break;
    case 2:
        result.framesPerSecond = std::max(12, settings.framesPerSecond * 2 / 3);
        result.jpegQuality = std::max(55, settings.jpegQuality - 8);
        result.scalePercent = 100;
        break;
    case 1:
        result.framesPerSecond = std::max(15, settings.framesPerSecond * 5 / 6);
        result.jpegQuality = std::max(60, settings.jpegQuality - 3);
        result.scalePercent = 100;
        break;
    default:
        break;
    }
    return result;
}

bool AgentDesktopStream::setSettings(Settings value) {
    if (thread() != QThread::currentThread() || value.framesPerSecond < 1 ||
        value.framesPerSecond > MaximumFrameRate || value.jpegQuality < MinimumJpegQuality ||
        value.jpegQuality > MaximumJpegQuality || value.screenIndex < 0 ||
        value.screenIndex > MaximumScreenIndex)
        return false;
    m_settings = value;
    m_effective = adaptiveSettingsFor(m_settings, m_pressure);
    if (m_sending) {
        m_captureCadenceRemainder = 0;
        scheduleNextCapture();
    }
    return true;
}

AgentMediaCodecStatus AgentDesktopStream::codecStatus() const {
    return m_impl && m_impl->codec ? m_impl->codec->status() : AgentMediaCodecStatus{};
}

AgentDesktopStream::Telemetry AgentDesktopStream::telemetry() const noexcept {
    Telemetry result;
    if (!m_impl)
        return result;
    const auto &metrics = m_impl->metrics;
    result.route = static_cast<VideoRoute>(metrics.route.load(std::memory_order_relaxed));
    result.capturedFrames = metrics.capturedFrames.load(std::memory_order_relaxed);
    result.encodedFrames = metrics.encodedFrames.load(std::memory_order_relaxed);
    result.receivedFrames = metrics.receivedFrames.load(std::memory_order_relaxed);
    result.decodedFrames = metrics.decodedFrames.load(std::memory_order_relaxed);
    result.droppedBeforeEncode = metrics.droppedBeforeEncode.load(std::memory_order_relaxed);
    result.droppedBeforeDecode = metrics.droppedBeforeDecode.load(std::memory_order_relaxed);
    result.droppedBeforePresentation =
        metrics.droppedBeforePresentation.load(std::memory_order_relaxed);
    result.rejectedSendFrames = metrics.rejectedSendFrames.load(std::memory_order_relaxed);
    result.encodedFrameBytes = metrics.encodedFrameBytes.load(std::memory_order_relaxed);
    result.captureDurationMicros = metrics.captureDurationMicros.load(std::memory_order_relaxed);
    result.encodeQueueMicros = metrics.encodeQueueMicros.load(std::memory_order_relaxed);
    result.encodeDurationMicros = metrics.encodeDurationMicros.load(std::memory_order_relaxed);
    result.decodeQueueMicros = metrics.decodeQueueMicros.load(std::memory_order_relaxed);
    result.decodeDurationMicros = metrics.decodeDurationMicros.load(std::memory_order_relaxed);
    result.presentationQueueMicros =
        metrics.presentationQueueMicros.load(std::memory_order_relaxed);
    return result;
}

bool AgentDesktopStream::startSender(AgentTransport *transport) {
    if (thread() != QThread::currentThread() || transport == nullptr ||
        transport->localRole() != AgentPeerRole::Controlled)
        return false;
    stop();
    m_impl->metrics.reset();
    m_transport = transport;
    m_sending = true;
    m_pressure = 0;
    m_overloadedSamples = 0;
    m_healthySamples = 0;
    m_lastCongestionDrops = transport->telemetry().droppedCongestionFrames;
    m_effective = adaptiveSettingsFor(m_settings, m_pressure);
    attachDestroyedSignal(transport);
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    if (AgentTransport::mediaAvailable()) {
        m_rtpVideo = std::make_unique<AgentRtpVideoTransport>(*transport);
        m_rtpVideo->attachTrack(transport->h264Track());
        m_rtpTrackConnection =
            connect(transport, &AgentTransport::h264TrackAvailable, this, [this, transport] {
                if (m_rtpVideo && m_transport == transport)
                    m_rtpVideo->attachTrack(transport->h264Track());
            });
        m_keyFrameConnection = connect(transport, &AgentTransport::keyFrameRequested, this, [this] {
            m_impl->codec->requestKeyFrame();
        });
    }
#endif
    m_captureCadenceRemainder = 0;
    scheduleNextCapture();
    return true;
}

bool AgentDesktopStream::startReceiver(AgentTransport *transport) {
    if (thread() != QThread::currentThread() || transport == nullptr ||
        transport->localRole() != AgentPeerRole::Controller)
        return false;
    stop();
    m_impl->metrics.reset();
    m_transport = transport;
    m_receiving = true;
    attachDestroyedSignal(transport);
    m_videoConnection = connect(transport, &AgentTransport::videoMessage, this,
                                &AgentDesktopStream::ingestVideoPayload);
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    if (AgentTransport::mediaAvailable()) {
        m_rtpVideoConnection = connect(transport, &AgentTransport::h264AccessUnit, this,
                                       &AgentDesktopStream::ingestRtpH264AccessUnit);
    }
#endif
    return true;
}

void AgentDesktopStream::stop() {
    ++m_generation;
    m_captureTimer.stop();
    disconnect(m_videoConnection);
    disconnect(m_rtpVideoConnection);
    disconnect(m_rtpTrackConnection);
    disconnect(m_keyFrameConnection);
    disconnect(m_destroyedConnection);
    disconnect(m_stateConnection);
    m_videoConnection = {};
    m_rtpVideoConnection = {};
    m_rtpTrackConnection = {};
    m_keyFrameConnection = {};
    m_destroyedConnection = {};
    m_stateConnection = {};
    m_transport = nullptr;
    m_sending = false;
    m_receiving = false;
    m_fragmenter.reset();
    m_reassembler.reset();
    m_rtpVideo.reset();
    m_receivingRtp = false;
    m_rtpWidth = 0;
    m_rtpHeight = 0;
    m_impl->cancelPending();
}

void AgentDesktopStream::captureNextFrame() {
    if (!m_sending || !m_transport)
        return;
    const AgentTransport::Telemetry telemetry = m_transport->telemetry();
    const bool congestionDrop = telemetry.droppedCongestionFrames > m_lastCongestionDrops;
    const bool overloaded = telemetry.videoBufferedBytes >= OverloadBufferedBytes ||
                            telemetry.rttMs >= OverloadRttMs || congestionDrop;
    const bool healthy = telemetry.videoBufferedBytes <= RecoveryBufferedBytes &&
                         (telemetry.rttMs < 0 || telemetry.rttMs <= RecoveryRttMs) &&
                         !congestionDrop;
    m_lastCongestionDrops = telemetry.droppedCongestionFrames;
    if (overloaded) {
        ++m_overloadedSamples;
        m_healthySamples = 0;
        if (m_overloadedSamples >= OverloadSamplesBeforeStep && m_pressure < 3) {
            ++m_pressure;
            m_overloadedSamples = 0;
        }
    } else if (healthy) {
        ++m_healthySamples;
        m_overloadedSamples = 0;
        if (m_healthySamples >= HealthySamplesBeforeStep && m_pressure > 0) {
            --m_pressure;
            m_healthySamples = 0;
        }
    } else {
        // The gap between overload and recovery thresholds is intentional.
        // It prevents a large IDR burst from making the stream alternate
        // between adjacent resolution/quality profiles every few frames.
        m_overloadedSamples = 0;
        m_healthySamples = 0;
    }
    const AdaptiveSettings next = adaptiveSettingsFor(m_settings, m_pressure);
    if (next.framesPerSecond != m_effective.framesPerSecond)
        m_captureCadenceRemainder = 0;
    m_effective = next;
    scheduleNextCapture();
    // The transport retains a complete in-flight frame and replaces only a
    // later complete frame.  Do not keep feeding it captures while SCTP is
    // already carrying enough video to make the newest frame stale; this
    // lets the retained frame finish and enables the 30-frame IDR recovery
    // cadence after an unordered-fragment loss.
    if (telemetry.videoBufferedBytes >= CaptureSuppressionBufferedBytes)
        return;
    // The encode worker owns the previous frame while the codec is busy and
    // keeps at most one additional raw frame in the mailbox.  Do not capture
    // another image while that mailbox is occupied: the next timer tick will
    // retry after the worker consumes it.  This avoids a CPU/GPU readback and
    // QImage copy for a frame that would immediately be replaced anyway.
    if (m_impl->hasPendingRawJob())
        return;
    const std::uint64_t captureStartedMicros = nowMicros();
    const AgentScreenCaptureResult result = m_capture->capture(m_settings.screenIndex);
    const std::uint64_t captureFinishedMicros = nowMicros();
    m_impl->metrics.captureDurationMicros.store(
        captureFinishedMicros >= captureStartedMicros
            ? captureFinishedMicros - captureStartedMicros
            : 0,
        std::memory_order_relaxed);
    const QString desktopState = agentDesktopStateToken(result.desktopState);
    if (desktopState != m_lastDesktopState) {
        m_lastDesktopState = desktopState;
        emit desktopStateChanged(desktopState);
    }
    if (!result.succeeded()) {
        reportDiagnostic(result.error, m_generation);
        return;
    }
    // DXGI can positively report that it reused the previous desktop image.
    // Do not turn that unchanged image into a new logical frame: doing so
    // would consume JPEG/SCTP bandwidth while defeating dirty-frame capture.
    if (result.unchanged)
        return;
    m_impl->metrics.capturedFrames.fetch_add(1, std::memory_order_relaxed);
    Impl::RawJob job;
    job.image = result.image;
    if (m_effective.scalePercent != 100) {
        const QSize target(std::max(1, result.image.width() * m_effective.scalePercent / 100),
                           std::max(1, result.image.height() * m_effective.scalePercent / 100));
        job.image = result.image.scaled(target, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    }
    job.frameId = ++m_nextFrameId;
    job.timestampMicros = captureFinishedMicros;
    job.queuedMicros = captureFinishedMicros;
    job.generation = m_generation;
    job.jpegQuality = m_effective.jpegQuality;
    m_impl->enqueueRaw(std::move(job));
}

void AgentDesktopStream::scheduleNextCapture() {
    if (!m_sending || m_effective.framesPerSecond <= 0)
        return;
    // QTimer uses integer milliseconds.  Alternate the short and long
    // intervals so 60 FPS is 16.666… ms on average instead of a 16 ms timer
    // that silently targets 62.5 FPS.
    const int framesPerSecond = m_effective.framesPerSecond;
    const int baseMilliseconds = 1000 / framesPerSecond;
    m_captureCadenceRemainder += 1000 % framesPerSecond;
    const int extraMillisecond = m_captureCadenceRemainder / framesPerSecond;
    m_captureCadenceRemainder %= framesPerSecond;
    m_captureTimer.start(std::max(1, baseMilliseconds + extraMillisecond));
}

void AgentDesktopStream::ingestVideoPayload(const QByteArray &payload) {
    if (!m_receiving)
        return;
    // RTP and SCTP never carry the same frame: the sender selects one route
    // before transmission. A fallback batch therefore atomically switches
    // this receiver back to the existing framed DataChannel path.
    if (m_receivingRtp) {
        m_receivingRtp = false;
        m_reassembler.reset();
    }
    AgentVideoFrame frame;
    const AgentVideoPushResult result = m_reassembler.ingest(payload, &frame);
    if (result == AgentVideoPushResult::Rejected) {
        reportDiagnostic(QStringLiteral("已拒绝格式错误的桌面视频分片。"),
                         m_generation);
    } else if (result == AgentVideoPushResult::Completed) {
        m_lastDiagnostic.clear();
        m_impl->metrics.route.store(static_cast<int>(VideoRoute::DataChannel),
                                    std::memory_order_relaxed);
        m_impl->metrics.receivedFrames.fetch_add(1, std::memory_order_relaxed);
        m_impl->enqueueDecode({std::move(frame), nowMicros(), m_generation});
    }
}

void AgentDesktopStream::ingestRtpH264AccessUnit(const QByteArray &accessUnit,
                                                 const std::uint32_t rtpTimestamp) {
    if (!m_receiving || accessUnit.isEmpty() ||
        static_cast<std::size_t>(accessUnit.size()) >
            AgentRtpVideoTransport::MaximumAccessUnitBytes)
        return;
    // H264RtpDepacketizer produces Annex-B (long start-code) access units.
    // Frame dimensions are established by the H.264 SPS at the decoder; zero
    // explicitly marks RTP's lack of the legacy DataChannel frame envelope.
    m_receivingRtp = true;
    m_impl->metrics.route.store(static_cast<int>(VideoRoute::Rtp), std::memory_order_relaxed);
    m_reassembler.reset();
    if (std::uint32_t width = 0, height = 0; h264DimensionsFromSps(accessUnit, &width, &height)) {
        m_rtpWidth = width;
        m_rtpHeight = height;
    }
    if (!validDimensions(m_rtpWidth, m_rtpHeight)) {
        reportDiagnostic(QStringLiteral("RTP H.264 数据在有效 SPS 之前到达。"),
                         m_generation);
        return;
    }
    AgentVideoFrame frame;
    frame.codec = AgentVideoCodec::H264;
    frame.frameId = ++m_nextFrameId;
    frame.captureTimestampMicros = nowMicros();
    frame.width = m_rtpWidth;
    frame.height = m_rtpHeight;
    frame.encoded = accessUnit;
    Q_UNUSED(rtpTimestamp)
    m_impl->metrics.receivedFrames.fetch_add(1, std::memory_order_relaxed);
    m_impl->enqueueDecode({std::move(frame), nowMicros(), m_generation});
}

void AgentDesktopStream::encodedReady(AgentVideoFrame frame, const std::uint64_t generation) {
    if (!m_sending || generation != m_generation || !m_transport)
        return;
    const auto fragments = m_fragmenter.fragment(frame);
    if (!fragments)
        reportDiagnostic(QStringLiteral("桌面视频帧无法发送。"), generation);
    else if (frame.codec == AgentVideoCodec::H264 && m_rtpVideo) {
        const auto submission = m_rtpVideo->sendH264AccessUnit(frame.encoded, *fragments);
        if (submission.route == AgentRtpVideoTransport::Route::Rejected) {
            m_impl->metrics.rejectedSendFrames.fetch_add(1, std::memory_order_relaxed);
            reportDiagnostic(QStringLiteral("桌面 H.264 视频帧无法发送。"), generation);
        } else {
            m_impl->metrics.route.store(
                static_cast<int>(submission.route == AgentRtpVideoTransport::Route::Rtp
                                     ? VideoRoute::Rtp
                                     : VideoRoute::DataChannel),
                std::memory_order_relaxed);
            m_lastDiagnostic.clear();
        }
    } else if (!m_transport->sendVideoBatch(*fragments)) {
        m_impl->metrics.rejectedSendFrames.fetch_add(1, std::memory_order_relaxed);
        reportDiagnostic(QStringLiteral("桌面视频帧无法发送。"), generation);
    } else {
        m_impl->metrics.route.store(static_cast<int>(VideoRoute::DataChannel),
                                    std::memory_order_relaxed);
        m_lastDiagnostic.clear();
    }
}

void AgentDesktopStream::decodedReady(QImage image, AgentVideoFrame frame,
                                      const std::uint64_t generation,
                                      const std::uint64_t decodeFinishedMicros) {
    if (!m_receiving || generation != m_generation)
        return;
    const std::uint64_t deliveredMicros = nowMicros();
    m_impl->metrics.presentationQueueMicros.store(
        deliveredMicros >= decodeFinishedMicros ? deliveredMicros - decodeFinishedMicros : 0,
        std::memory_order_relaxed);
    m_lastDiagnostic.clear();
    emit frameReceived(image, frame.frameId, frame.captureTimestampMicros);
}

void AgentDesktopStream::reportDiagnostic(QString message, const std::uint64_t generation) {
    if (generation != m_generation || message.isEmpty() || message == m_lastDiagnostic)
        return;
    m_lastDiagnostic = std::move(message);
    emit diagnostic(m_lastDiagnostic);
}

void AgentDesktopStream::attachDestroyedSignal(AgentTransport *transport) {
    m_destroyedConnection = connect(transport, &QObject::destroyed, this, [this] { stop(); });
    m_stateConnection = connect(
        transport, &AgentTransport::stateChanged, this, [this](const AgentTransport::State state) {
            if (state == AgentTransport::State::Disconnected ||
                state == AgentTransport::State::Failed || state == AgentTransport::State::Closed)
                stop();
        });
}

} // namespace remote::agent
