#include "agent/AgentMediaCodec.h"

#include <QBuffer>
#include <QIODevice>
#include <QScopeGuard>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <utility>

#ifdef REMOTE_HAS_FFMPEG_HWCODEC
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}
#endif

namespace remote::agent {
namespace {

[[nodiscard]] bool validDimensions(const int width, const int height) noexcept {
    if (width <= 0 || height <= 0 || width > static_cast<int>(AgentVideoProtocol::MaximumWidth) ||
        height > static_cast<int>(AgentVideoProtocol::MaximumHeight))
        return false;
    return static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) <=
           AgentVideoProtocol::MaximumPixels;
}

[[nodiscard]] bool validDimensions(const std::uint32_t width, const std::uint32_t height) noexcept {
    if (width == 0 || height == 0 || width > AgentVideoProtocol::MaximumWidth ||
        height > AgentVideoProtocol::MaximumHeight)
        return false;
    return static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) <=
           AgentVideoProtocol::MaximumPixels;
}

[[nodiscard]] bool directlyEncodableImageFormat(const QImage::Format format) noexcept {
    return format == QImage::Format_RGBA8888 || format == QImage::Format_RGBX8888 ||
           format == QImage::Format_ARGB32 || format == QImage::Format_RGB32;
}

[[nodiscard]] std::optional<QImage> normalizedJpegImage(const QImage &source) {
    if (!validDimensions(source.width(), source.height()))
        return std::nullopt;
    QImage image = directlyEncodableImageFormat(source.format())
                       ? source
                       : source.convertToFormat(QImage::Format_RGBA8888);
    if (image.isNull())
        return std::nullopt;
    image.setDevicePixelRatio(1.0);
    return image;
}

#ifdef REMOTE_HAS_FFMPEG_HWCODEC

[[nodiscard]] AVPixelFormat imagePixelFormat(const QImage::Format format) noexcept {
    switch (format) {
    case QImage::Format_RGBA8888: return AV_PIX_FMT_RGBA;
    case QImage::Format_RGBX8888: return AV_PIX_FMT_RGB0;
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
    case QImage::Format_ARGB32: return AV_PIX_FMT_BGRA;
    case QImage::Format_RGB32: return AV_PIX_FMT_BGR0;
#endif
    default: return AV_PIX_FMT_NONE;
    }
}

[[nodiscard]] std::optional<QImage> normalizedEvenImage(const QImage &source) {
    auto image = normalizedJpegImage(source);
    if (!image)
        return std::nullopt;
    const int width = image->width() & ~1;
    const int height = image->height() & ~1;
    if (width < 2 || height < 2 || !validDimensions(width, height))
        return std::nullopt;
    if (width != image->width() || height != image->height())
        *image = image->copy(0, 0, width, height);
    image->setDevicePixelRatio(1.0);
    return image;
}

[[nodiscard]] bool hasAnnexBStartCode(const QByteArray &encoded) noexcept {
    const auto size = static_cast<std::size_t>(encoded.size());
    if (size < 4)
        return false;
    const auto *bytes = reinterpret_cast<const unsigned char *>(encoded.constData());
    if (bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 1)
        return size > 4;
    return bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 1 && size > 3;
}

#endif

class QtJpegMediaCodec final : public AgentMediaCodec {
  public:
    explicit QtJpegMediaCodec(QString reason = {})
        : m_status{AgentVideoCodec::Jpeg, QStringLiteral("Qt JPEG fallback"), false,
                   std::move(reason)} {}

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return m_status;
    }

    [[nodiscard]] std::optional<AgentMediaEncodedFrame>
    encode(const QImage &source, const int jpegQuality) const override {
        const auto image = normalizedJpegImage(source);
        if (!image)
            return std::nullopt;
        QByteArray encoded;
        QBuffer buffer(&encoded);
        if (!buffer.open(QIODevice::WriteOnly) ||
            !image->save(&buffer, "JPEG", std::clamp(jpegQuality, 1, 100)) || encoded.isEmpty() ||
            static_cast<std::size_t>(encoded.size()) > AgentVideoProtocol::MaximumEncodedFrameBytes)
            return std::nullopt;
        return AgentMediaEncodedFrame{
            AgentVideoCodec::Jpeg, static_cast<std::uint32_t>(image->width()),
            static_cast<std::uint32_t>(image->height()), std::move(encoded)};
    }

    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &frame) const override {
        if (frame.codec != AgentVideoCodec::Jpeg || frame.encoded.isEmpty() ||
            static_cast<std::size_t>(frame.encoded.size()) >
                AgentVideoProtocol::MaximumEncodedFrameBytes ||
            !validDimensions(frame.width, frame.height))
            return std::nullopt;
        QImage image = QImage::fromData(frame.encoded, "JPEG");
        if (image.isNull() || image.width() != static_cast<int>(frame.width) ||
            image.height() != static_cast<int>(frame.height) ||
            !validDimensions(image.width(), image.height()))
            return std::nullopt;
        image = image.convertToFormat(QImage::Format_RGBA8888);
        if (image.isNull())
            return std::nullopt;
        image.setDevicePixelRatio(1.0);
        return image;
    }

  private:
    AgentMediaCodecStatus m_status;
};

class FallbackMediaCodec final : public AgentMediaCodec {
  public:
    FallbackMediaCodec(std::shared_ptr<const AgentMediaCodec> primary,
                       std::shared_ptr<const AgentMediaCodec> fallback)
        : m_primary(std::move(primary)), m_fallback(std::move(fallback)),
          m_status(m_primary->status()) {}

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        std::lock_guard lock(m_mutex);
        return m_status;
    }

    void requestKeyFrame() const override {
        if (m_primary)
            m_primary->requestKeyFrame();
    }

    [[nodiscard]] std::optional<AgentMediaEncodedFrame>
    encode(const QImage &image, const int jpegQuality) const override {
        const auto result = encodeResult(image, jpegQuality);
        return result.frame;
    }

    [[nodiscard]] AgentMediaEncodeResult encodeResult(const QImage &image,
                                                      const int jpegQuality) const override {
        if (m_primary) {
            const auto result = m_primary->encodeResult(image, jpegQuality);
            if (result.frame || result.pending)
                return result;
        }
        const auto fallback = m_fallback->encodeResult(image, jpegQuality);
        if (!fallback.frame)
            return fallback;
        {
            std::lock_guard lock(m_mutex);
            const auto primaryStatus = m_primary ? m_primary->status() : AgentMediaCodecStatus{};
            m_status = m_fallback->status();
            const QString detail = primaryStatus.unavailabilityReason;
            m_status.unavailabilityReason =
                detail.isEmpty()
                    ? QStringLiteral(
                          "Selected hardware codec failed at runtime; using JPEG fallback.")
                    : QStringLiteral(
                          "Selected hardware codec failed at runtime: %1; using JPEG fallback.")
                          .arg(detail);
        }
        return fallback;
    }

    [[nodiscard]] AgentMediaEncodeResult
    encodeWithMetadata(const QImage &image, const int jpegQuality, const std::uint64_t frameId,
                       const std::uint64_t captureTimestampMicros) const override {
        if (m_primary) {
            const auto result =
                m_primary->encodeWithMetadata(image, jpegQuality, frameId, captureTimestampMicros);
            if (result.frame || result.pending)
                return result;
        }
        const auto fallback =
            m_fallback->encodeWithMetadata(image, jpegQuality, frameId, captureTimestampMicros);
        if (!fallback.frame)
            return fallback;
        {
            std::lock_guard lock(m_mutex);
            const auto primaryStatus = m_primary ? m_primary->status() : AgentMediaCodecStatus{};
            m_status = m_fallback->status();
            const QString detail = primaryStatus.unavailabilityReason;
            m_status.unavailabilityReason =
                detail.isEmpty()
                    ? QStringLiteral(
                          "Selected hardware codec failed at runtime; using JPEG fallback.")
                    : QStringLiteral(
                          "Selected hardware codec failed at runtime: %1; using JPEG fallback.")
                          .arg(detail);
        }
        return fallback;
    }

    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &frame) const override {
        if (frame.codec == AgentVideoCodec::Jpeg)
            return m_fallback->decode(frame);
        return m_primary ? m_primary->decode(frame) : std::nullopt;
    }

  private:
    std::shared_ptr<const AgentMediaCodec> m_primary;
    std::shared_ptr<const AgentMediaCodec> m_fallback;
    mutable std::mutex m_mutex;
    mutable AgentMediaCodecStatus m_status;
};

#ifdef REMOTE_HAS_FFMPEG_HWCODEC

[[nodiscard]] QString ffmpegError(const int error) {
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(error, buffer, sizeof(buffer));
    return QString::fromUtf8(buffer);
}

struct FfmpegDecoderSession final {
    AgentVideoCodec mediaCodec = AgentVideoCodec::Jpeg;
    AVCodecID codecId = AV_CODEC_ID_NONE;
    int width = 0;
    int height = 0;
    AVCodecContext *codec = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *decoded = nullptr;
    SwsContext *scale = nullptr;

    ~FfmpegDecoderSession() {
        if (scale)
            sws_freeContext(scale);
        if (decoded)
            av_frame_free(&decoded);
        if (packet)
            av_packet_free(&packet);
        if (codec)
            avcodec_free_context(&codec);
    }
};

// FFmpeg decoders retain reference pictures.  Reusing this session is both
// substantially cheaper than opening one per access unit and necessary for
// P-frame decoding after an IDR.  A codec or size transition deliberately
// starts a fresh session; the sender emits an IDR for the matching transition.
class FfmpegFrameDecoder final {
  public:
    [[nodiscard]] AgentMediaDecodeResult decodeResult(const AgentVideoFrame &frame) const {
        if ((frame.codec != AgentVideoCodec::H264 && frame.codec != AgentVideoCodec::Hevc) ||
            frame.encoded.isEmpty() ||
            static_cast<std::size_t>(frame.encoded.size()) >
                AgentVideoProtocol::MaximumEncodedFrameBytes ||
            !validDimensions(frame.width, frame.height) || !hasAnnexBStartCode(frame.encoded))
            return {};

        const AVCodecID codecId =
            frame.codec == AgentVideoCodec::H264 ? AV_CODEC_ID_H264 : AV_CODEC_ID_HEVC;
        std::lock_guard lock(m_mutex);
        if (!m_session || AgentMediaCodecStateMachine::sessionRequiresRebuild(
                              m_session->mediaCodec, static_cast<std::uint32_t>(m_session->width),
                              static_cast<std::uint32_t>(m_session->height), frame.codec,
                              frame.width, frame.height)) {
            m_session = std::make_unique<FfmpegDecoderSession>();
            m_session->mediaCodec = frame.codec;
            m_session->codecId = codecId;
            m_session->width = static_cast<int>(frame.width);
            m_session->height = static_cast<int>(frame.height);
            const AVCodec *decoder = avcodec_find_decoder(codecId);
            if (!decoder)
                return {};
            m_session->codec = avcodec_alloc_context3(decoder);
            m_session->packet = av_packet_alloc();
            m_session->decoded = av_frame_alloc();
            if (!m_session->codec || !m_session->packet || !m_session->decoded) {
                m_session.reset();
                return {};
            }
            // Frame threading deliberately retains multiple decoded pictures.
            // The sender emits no B-frames, so one low-delay decode thread is
            // preferable to presenting an older frame several intervals later.
            m_session->codec->flags |= AV_CODEC_FLAG_LOW_DELAY;
            m_session->codec->flags2 |= AV_CODEC_FLAG2_FAST;
            m_session->codec->thread_count = 1;
            m_session->codec->thread_type = FF_THREAD_SLICE;
            if (avcodec_open2(m_session->codec, decoder, nullptr) < 0) {
                m_session.reset();
                return {};
            }
        }
        FfmpegDecoderSession &session = *m_session;
        std::optional<QImage> decodedImage;
        const auto receive = [&]() -> AgentMediaCodecStateMachine::IoResult {
            const int result = avcodec_receive_frame(session.codec, session.decoded);
            if (result == AVERROR(EAGAIN))
                return AgentMediaCodecStateMachine::IoResult::Again;
            if (result == AVERROR_EOF)
                return AgentMediaCodecStateMachine::IoResult::End;
            if (result < 0)
                return AgentMediaCodecStateMachine::IoResult::Failed;
            if (session.decoded->width != static_cast<int>(frame.width) ||
                session.decoded->height != static_cast<int>(frame.height)) {
                av_frame_unref(session.decoded);
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            session.scale = sws_getCachedContext(
                session.scale, session.decoded->width, session.decoded->height,
                static_cast<AVPixelFormat>(session.decoded->format), session.decoded->width,
                session.decoded->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!session.scale) {
                av_frame_unref(session.decoded);
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            QImage image(session.decoded->width, session.decoded->height, QImage::Format_RGBA8888);
            if (image.isNull()) {
                av_frame_unref(session.decoded);
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            uint8_t *destination[] = {image.bits(), nullptr, nullptr, nullptr};
            int destinationStride[] = {static_cast<int>(image.bytesPerLine()), 0, 0, 0};
            const int scaled =
                sws_scale(session.scale, session.decoded->data, session.decoded->linesize, 0,
                          session.decoded->height, destination, destinationStride);
            av_frame_unref(session.decoded);
            if (scaled <= 0)
                return AgentMediaCodecStateMachine::IoResult::Failed;
            image.setDevicePixelRatio(1.0);
            decodedImage = std::move(image);
            return AgentMediaCodecStateMachine::IoResult::Ok;
        };
        const auto send = [&]() -> AgentMediaCodecStateMachine::IoResult {
            if (av_new_packet(session.packet, frame.encoded.size()) < 0)
                return AgentMediaCodecStateMachine::IoResult::Failed;
            std::memcpy(session.packet->data, frame.encoded.constData(),
                        static_cast<std::size_t>(frame.encoded.size()));
            const int result = avcodec_send_packet(session.codec, session.packet);
            av_packet_unref(session.packet);
            if (result == AVERROR(EAGAIN))
                return AgentMediaCodecStateMachine::IoResult::Again;
            if (result == AVERROR_EOF)
                return AgentMediaCodecStateMachine::IoResult::End;
            return result < 0 ? AgentMediaCodecStateMachine::IoResult::Failed
                              : AgentMediaCodecStateMachine::IoResult::Ok;
        };
        const auto submitted = AgentMediaCodecStateMachine::submit(receive, send);
        if (submitted == AgentMediaCodecStateMachine::SubmitResult::Failed)
            return {};
        // Anything drained before this packet belongs to an older ingress
        // job.  The public decode API returns only one image and has no
        // output metadata channel, so retaining it here would incorrectly
        // associate that old image with the current AgentVideoFrame.  Drop it
        // explicitly for low latency; the post-submit drain below can only
        // produce output for the current packet.
        decodedImage.reset();
        if (submitted == AgentMediaCodecStateMachine::SubmitResult::Submitted &&
            AgentMediaCodecStateMachine::drain(receive) !=
                AgentMediaCodecStateMachine::IoResult::Again)
            return {};
        const bool pending = !decodedImage.has_value();
        return {std::move(decodedImage), pending};
    }

    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &frame) const {
        return decodeResult(frame).image;
    }

  private:
    mutable std::mutex m_mutex;
    mutable std::unique_ptr<FfmpegDecoderSession> m_session;
};

class FfmpegSoftwareDecodeCodec final : public AgentMediaCodec {
  public:
    explicit FfmpegSoftwareDecodeCodec(QString reason)
        : m_jpeg(std::make_shared<QtJpegMediaCodec>()),
          m_status{AgentVideoCodec::Jpeg,
                   QStringLiteral("FFmpeg software H264/HEVC decode + Qt JPEG encode"), false,
                   std::move(reason)} {}

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return m_status;
    }

    [[nodiscard]] std::optional<AgentMediaEncodedFrame>
    encode(const QImage &image, const int jpegQuality) const override {
        return m_jpeg->encode(image, jpegQuality);
    }

    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &frame) const override {
        if (frame.codec == AgentVideoCodec::Jpeg)
            return m_jpeg->decode(frame);
        return m_decoder.decode(frame);
    }

    [[nodiscard]] AgentMediaDecodeResult decodeResult(const AgentVideoFrame &frame) const override {
        if (frame.codec == AgentVideoCodec::Jpeg)
            return {m_jpeg->decode(frame), false};
        return m_decoder.decodeResult(frame);
    }

  private:
    std::shared_ptr<const AgentMediaCodec> m_jpeg;
    AgentMediaCodecStatus m_status;
    mutable FfmpegFrameDecoder m_decoder;
};

struct FfmpegEncoderSession final {
    struct PendingFrame {
        std::int64_t pts = 0;
        std::uint64_t frameId = 0;
        std::uint64_t captureTimestampMicros = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    AVCodecContext *codec = nullptr;
    AVBufferRef *device = nullptr;
    AVBufferRef *frames = nullptr;
    AVFrame *software = nullptr;
    AVPacket *packet = nullptr;
    SwsContext *scale = nullptr;
    AVPixelFormat sourcePixelFormat = AV_PIX_FMT_NONE;
    int width = 0;
    int height = 0;
    std::int64_t nextPts = 0;
    int framesSinceKeyframe = 0;
    std::deque<PendingFrame> pendingFrames;
    std::deque<AgentMediaEncodedFrame> readyFrames;

    ~FfmpegEncoderSession() {
        if (scale)
            sws_freeContext(scale);
        if (packet)
            av_packet_free(&packet);
        if (software)
            av_frame_free(&software);
        if (codec)
            avcodec_free_context(&codec);
        if (frames)
            av_buffer_unref(&frames);
        if (device)
            av_buffer_unref(&device);
    }
};

[[nodiscard]] std::unique_ptr<FfmpegEncoderSession>
openVaapiEncoder(const AgentVideoCodec codec, const int width, const int height,
                 const QByteArray &devicePath, QString &error) {
    const char *name = codec == AgentVideoCodec::H264 ? "h264_vaapi" : "hevc_vaapi";
    const AVCodec *encoder = avcodec_find_encoder_by_name(name);
    if (!encoder) {
        error = QStringLiteral("FFmpeg 编码器 %1 不可用。").arg(QString::fromLatin1(name));
        return nullptr;
    }
    auto session = std::make_unique<FfmpegEncoderSession>();
    session->codec = avcodec_alloc_context3(encoder);
    if (!session->codec) {
        error = QStringLiteral("FFmpeg 无法分配编码器上下文。");
        return nullptr;
    }
    session->codec->width = width;
    session->codec->height = height;
    session->codec->time_base = AVRational{1, 60};
    session->codec->framerate = AVRational{60, 1};
    session->codec->pix_fmt = AV_PIX_FMT_VAAPI;
    session->codec->gop_size = AgentMediaCodec::LowLatencyH264KeyframeInterval;
    session->codec->keyint_min = 1;
    session->codec->max_b_frames = 0;
    const std::int64_t targetBitRate = AgentMediaRatePolicy::h264BitRate(width, height);
    session->codec->bit_rate = targetBitRate;
    session->codec->rc_max_rate = targetBitRate;
    session->codec->rc_buffer_size = static_cast<int>(targetBitRate / 10);
    session->codec->rc_initial_buffer_occupancy = session->codec->rc_buffer_size / 2;
    session->codec->flags |= AV_CODEC_FLAG_LOW_DELAY;
    if (const int result = av_hwdevice_ctx_create(&session->device, AV_HWDEVICE_TYPE_VAAPI,
                                                  devicePath.constData(), nullptr, 0);
        result < 0) {
        error = QStringLiteral("在 %1 上初始化 VAAPI 设备失败：%2")
                    .arg(QString::fromLatin1(devicePath), ffmpegError(result));
        return nullptr;
    }
    session->frames = av_hwframe_ctx_alloc(session->device);
    if (!session->frames) {
        error = QStringLiteral("VAAPI 帧上下文分配失败。");
        return nullptr;
    }
    auto *frames = reinterpret_cast<AVHWFramesContext *>(session->frames->data);
    frames->format = AV_PIX_FMT_VAAPI;
    frames->sw_format = AV_PIX_FMT_NV12;
    frames->width = width;
    frames->height = height;
    frames->initial_pool_size = 4;
    if (const int result = av_hwframe_ctx_init(session->frames); result < 0) {
        error = QStringLiteral("VAAPI 帧上下文初始化失败：%1")
                    .arg(ffmpegError(result));
        return nullptr;
    }
    session->codec->hw_device_ctx = av_buffer_ref(session->device);
    session->codec->hw_frames_ctx = av_buffer_ref(session->frames);
    if (!session->codec->hw_device_ctx || !session->codec->hw_frames_ctx) {
        error = QStringLiteral("VAAPI 帧上下文引用失败。");
        return nullptr;
    }
    // CQP ignores the configured bitrate and can flood the low-latency
    // transport on detailed desktop changes. Prefer bounded CBR; drivers that
    // expose VAAPI through FFmpeg accept this common mode or fail the hardware
    // probe explicitly instead of silently producing unstable quality.
    av_opt_set(session->codec->priv_data, "rc_mode", "CBR", 0);
    av_opt_set(session->codec->priv_data, "repeat-headers", "1", 0);
    av_opt_set(session->codec->priv_data, "aud", "1", 0);
    av_opt_set(session->codec->priv_data, "idr_interval", "1", 0);
    if (const int result = avcodec_open2(session->codec, encoder, nullptr); result < 0) {
        error = QStringLiteral("FFmpeg 无法打开 %1：%2")
                    .arg(QString::fromLatin1(name), ffmpegError(result));
        return nullptr;
    }
    return session;
}

class FfmpegVaapiCodec final : public AgentMediaCodec {
  public:
    FfmpegVaapiCodec(const AgentVideoCodec codec, QByteArray devicePath)
        : m_status{codec,
                   QStringLiteral("FFmpeg VAAPI (%1)")
                       .arg(codec == AgentVideoCodec::H264 ? QStringLiteral("h264_vaapi")
                                                           : QStringLiteral("hevc_vaapi")),
                   true,
                   {}},
          m_devicePath(std::move(devicePath)) {}

    [[nodiscard]] static std::shared_ptr<const FfmpegVaapiCodec> probe(const AgentVideoCodec codec,
                                                                       QString &error) {
        constexpr std::array<const char *, 2> DevicePaths = {"/dev/dri/renderD128",
                                                             "/dev/dri/renderD129"};
        QImage probeImage(128, 128, QImage::Format_RGBA8888);
        probeImage.fill(Qt::black);
        QString lastError;
        for (const auto *path : DevicePaths) {
            auto candidate = std::make_shared<FfmpegVaapiCodec>(codec, QByteArray(path));
            if (candidate->encodeHardware(probeImage))
                return candidate;
            if (!lastError.isEmpty())
                lastError += QStringLiteral("; ");
            lastError +=
                QStringLiteral("%1: %2").arg(QString::fromLatin1(path), candidate->m_lastError);
        }
        error = lastError.isEmpty() ? QStringLiteral("VAAPI 编码探测失败。") : lastError;
        return nullptr;
    }

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return m_status;
    }

    void requestKeyFrame() const override {
        m_forceKeyFrame.store(true, std::memory_order_release);
    }

    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &image,
                                                               const int) const override {
        return encodeHardware(image);
    }

    [[nodiscard]] AgentMediaEncodeResult
    encodeWithMetadata(const QImage &image, const int, const std::uint64_t frameId,
                       const std::uint64_t captureTimestampMicros) const override {
        return encodePersistent(image, frameId, captureTimestampMicros);
    }

    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &frame) const override {
        if (frame.codec == AgentVideoCodec::Jpeg)
            return std::nullopt;
        return m_decoder.decode(frame);
    }

    [[nodiscard]] AgentMediaDecodeResult decodeResult(const AgentVideoFrame &frame) const override {
        return frame.codec == AgentVideoCodec::Jpeg ? AgentMediaDecodeResult{}
                                                    : m_decoder.decodeResult(frame);
    }

  private:
    [[nodiscard]] AgentMediaEncodeResult
    encodePersistent(const QImage &source, const std::uint64_t frameId,
                     const std::uint64_t captureTimestampMicros) const {
        const auto image = normalizedEvenImage(source);
        if (!image)
            return {fail(QStringLiteral("硬件编码要求图像尺寸有效且宽高为偶数。")),
                    false};

        const AVPixelFormat sourceFormat = imagePixelFormat(image->format());
        if (sourceFormat == AV_PIX_FMT_NONE)
            return {fail(QStringLiteral("VAAPI 不支持当前源图像格式。")), false};

        std::lock_guard lock(m_encoderMutex);
        if (!m_encoderSession || m_encoderSession->width != image->width() ||
            m_encoderSession->height != image->height()) {
            QString error;
            auto next = openVaapiEncoder(m_status.codec, image->width(), image->height(),
                                         m_devicePath, error);
            if (!next)
                return {fail(std::move(error)), false};
            next->width = image->width();
            next->height = image->height();
            next->software = av_frame_alloc();
            next->packet = av_packet_alloc();
            if (!next->software || !next->packet)
                return {fail(QStringLiteral("VAAPI 持久帧分配失败。")), false};
            next->software->format = AV_PIX_FMT_NV12;
            next->software->width = image->width();
            next->software->height = image->height();
            if (av_frame_get_buffer(next->software, 32) < 0)
                return {fail(QStringLiteral("VAAPI 持久 NV12 缓冲区分配失败。")), false};
            next->scale = sws_getContext(image->width(), image->height(), sourceFormat,
                                         image->width(), image->height(), AV_PIX_FMT_NV12,
                                         SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!next->scale)
                return {fail(QStringLiteral("VAAPI 源图像转换初始化失败。")), false};
            next->sourcePixelFormat = sourceFormat;
            m_encoderSession = std::move(next);
        } else if (m_encoderSession->sourcePixelFormat != sourceFormat) {
            SwsContext *nextScale = sws_getContext(
                image->width(), image->height(), sourceFormat, image->width(), image->height(),
                AV_PIX_FMT_NV12, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!nextScale)
                return {fail(QStringLiteral("VAAPI 源格式转换初始化失败。")),
                        false};
            sws_freeContext(m_encoderSession->scale);
            m_encoderSession->scale = nextScale;
            m_encoderSession->sourcePixelFormat = sourceFormat;
        }

        FfmpegEncoderSession &session = *m_encoderSession;
        const auto receivePacket = [&]() -> AgentMediaCodecStateMachine::IoResult {
            const int result = avcodec_receive_packet(session.codec, session.packet);
            if (result == AVERROR(EAGAIN))
                return AgentMediaCodecStateMachine::IoResult::Again;
            if (result == AVERROR_EOF)
                return AgentMediaCodecStateMachine::IoResult::End;
            if (result < 0) {
                m_lastError =
                    QStringLiteral("VAAPI 数据包读取失败：%1").arg(ffmpegError(result));
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            const std::int64_t packetPts = session.packet->pts != AV_NOPTS_VALUE
                                               ? session.packet->pts
                                               : session.packet->dts;
            const auto metadata =
                std::find_if(session.pendingFrames.begin(), session.pendingFrames.end(),
                             [packetPts](const FfmpegEncoderSession::PendingFrame &candidate) {
                                 return candidate.pts == packetPts;
                             });
            if (packetPts == AV_NOPTS_VALUE || metadata == session.pendingFrames.end() ||
                session.packet->size <= 0 ||
                static_cast<std::size_t>(session.packet->size) >
                    AgentVideoProtocol::MaximumEncodedFrameBytes) {
                av_packet_unref(session.packet);
                m_lastError = QStringLiteral("VAAPI 生成了无效的访问单元。");
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            FfmpegEncoderSession::PendingFrame frameMetadata = std::move(*metadata);
            session.pendingFrames.erase(metadata);
            QByteArray encoded(reinterpret_cast<const char *>(session.packet->data),
                               session.packet->size);
            av_packet_unref(session.packet);
            if (!hasAnnexBStartCode(encoded)) {
                m_lastError = QStringLiteral("VAAPI 编码器未生成 Annex-B 输出。");
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            session.readyFrames.push_back(
                {m_status.codec, frameMetadata.width, frameMetadata.height, std::move(encoded),
                 frameMetadata.frameId, frameMetadata.captureTimestampMicros});
            return AgentMediaCodecStateMachine::IoResult::Ok;
        };

        if (AgentMediaCodecStateMachine::drain(receivePacket) !=
            AgentMediaCodecStateMachine::IoResult::Again)
            return {fail(m_lastError.isEmpty()
                             ? QStringLiteral("VAAPI 编码会话意外结束。")
                             : m_lastError),
                    false};
        if (!AgentMediaCodecStateMachine::canAcceptFrame(session.pendingFrames.size())) {
            if (session.readyFrames.empty())
                return {{}, true};
            AgentMediaEncodedFrame ready = std::move(session.readyFrames.front());
            session.readyFrames.pop_front();
            return {{std::move(ready)}, false};
        }

        if (av_frame_make_writable(session.software) < 0)
            return {fail(QStringLiteral("VAAPI 源帧不可写。")), false};
        const uint8_t *sourceData[] = {image->constBits(), nullptr, nullptr, nullptr};
        int sourceStride[] = {static_cast<int>(image->bytesPerLine()), 0, 0, 0};
        if (sws_scale(session.scale, sourceData, sourceStride, 0, image->height(),
                      session.software->data, session.software->linesize) <= 0)
            return {fail(QStringLiteral("VAAPI 源帧转换为 NV12 失败。")), false};

        AVFrame *hardware = av_frame_alloc();
        if (!hardware)
            return {fail(QStringLiteral("VAAPI 帧分配失败。")), false};
        const auto hardwareGuard = qScopeGuard([&hardware] { av_frame_free(&hardware); });
        if (av_hwframe_get_buffer(session.frames, hardware, 0) < 0 ||
            av_hwframe_transfer_data(hardware, session.software, 0) < 0)
            return {fail(QStringLiteral("VAAPI 帧上传失败。")), false};

        const std::int64_t pts = session.nextPts;
        const bool requestIdr = session.framesSinceKeyframe == 0 ||
                                m_forceKeyFrame.exchange(false, std::memory_order_acq_rel);
        hardware->pts = pts;
        hardware->pict_type = requestIdr ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
        int result = avcodec_send_frame(session.codec, hardware);
        if (result == AVERROR(EAGAIN)) {
            if (AgentMediaCodecStateMachine::drain(receivePacket) !=
                AgentMediaCodecStateMachine::IoResult::Again)
                return {fail(QStringLiteral("VAAPI 编码器重试前无法排空数据。")),
                        false};
            result = avcodec_send_frame(session.codec, hardware);
        }
        if (result < 0)
            return {fail(QStringLiteral("VAAPI 帧编码失败：%1").arg(ffmpegError(result))),
                    false};

        session.pendingFrames.push_back(
            {pts, frameId, captureTimestampMicros, static_cast<std::uint32_t>(image->width()),
             static_cast<std::uint32_t>(image->height())});
        ++session.nextPts;
        session.framesSinceKeyframe =
            requestIdr ? 1
                       : (session.framesSinceKeyframe + 1) %
                             AgentMediaCodec::LowLatencyH264KeyframeInterval;

        const auto drained = AgentMediaCodecStateMachine::drain(receivePacket);
        if (drained != AgentMediaCodecStateMachine::IoResult::Again)
            return {fail(m_lastError.isEmpty()
                             ? QStringLiteral("VAAPI 编码会话在排空数据时结束。")
                             : m_lastError),
                    false};
        if (session.readyFrames.empty())
            return {{}, true};
        AgentMediaEncodedFrame ready = std::move(session.readyFrames.front());
        session.readyFrames.pop_front();
        return {{std::move(ready)}, false};
    }

    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encodeHardware(const QImage &source) const {
        const auto image = normalizedEvenImage(source);
        if (!image) {
            m_lastError = QStringLiteral("硬件编码要求图像尺寸有效且宽高为偶数。");
            return std::nullopt;
        }
        QString error;
        auto session =
            openVaapiEncoder(m_status.codec, image->width(), image->height(), m_devicePath, error);
        if (!session) {
            m_lastError = std::move(error);
            return std::nullopt;
        }
        AVFrame *software = av_frame_alloc();
        if (!software) {
            m_lastError = QStringLiteral("FFmpeg 软件帧分配失败。");
            return std::nullopt;
        }
        const auto softwareGuard = qScopeGuard([&software] { av_frame_free(&software); });
        software->format = AV_PIX_FMT_NV12;
        software->width = image->width();
        software->height = image->height();
        if (av_frame_get_buffer(software, 32) < 0)
            return fail(QStringLiteral("FFmpeg NV12 帧分配失败。"));
        const AVPixelFormat sourceFormat = imagePixelFormat(image->format());
        if (sourceFormat == AV_PIX_FMT_NONE)
            return fail(QStringLiteral("VAAPI 不支持当前源图像格式。"));
        SwsContext *scale = sws_getContext(image->width(), image->height(), sourceFormat,
                                           image->width(), image->height(), AV_PIX_FMT_NV12,
                                           SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!scale)
            return fail(QStringLiteral("FFmpeg RGBA 转 NV12 初始化失败。"));
        const auto scaleGuard = qScopeGuard([&scale] { sws_freeContext(scale); });
        const uint8_t *sourceData[] = {image->constBits(), nullptr, nullptr, nullptr};
        int sourceStride[] = {static_cast<int>(image->bytesPerLine()), 0, 0, 0};
        if (sws_scale(scale, sourceData, sourceStride, 0, image->height(), software->data,
                      software->linesize) <= 0)
            return fail(QStringLiteral("FFmpeg RGBA 转 NV12 失败。"));
        AVFrame *hardware = av_frame_alloc();
        if (!hardware)
            return fail(QStringLiteral("VAAPI 帧分配失败。"));
        const auto hardwareGuard = qScopeGuard([&hardware] { av_frame_free(&hardware); });
        if (av_hwframe_get_buffer(session->frames, hardware, 0) < 0 ||
            av_hwframe_transfer_data(hardware, software, 0) < 0)
            return fail(QStringLiteral("VAAPI 帧上传失败。"));
        hardware->pts = 0;
        if (const int result = avcodec_send_frame(session->codec, hardware); result < 0)
            return fail(QStringLiteral("VAAPI 帧编码失败：%1").arg(ffmpegError(result)));
        AVPacket *packet = av_packet_alloc();
        if (!packet)
            return fail(QStringLiteral("FFmpeg 数据包分配失败。"));
        const auto packetGuard = qScopeGuard([&packet] { av_packet_free(&packet); });
        QByteArray encoded;
        bool flushSent = false;
        for (;;) {
            const int result = avcodec_receive_packet(session->codec, packet);
            if (result == AVERROR(EAGAIN)) {
                if (flushSent)
                    break;
                const int flushResult = avcodec_send_frame(session->codec, nullptr);
                if (flushResult < 0 && flushResult != AVERROR_EOF)
                    return fail(QStringLiteral("VAAPI 编码器刷新失败：%1")
                                    .arg(ffmpegError(flushResult)));
                flushSent = true;
                continue;
            }
            if (result == AVERROR_EOF)
                break;
            if (result < 0)
                return fail(
                    QStringLiteral("VAAPI 数据包读取失败：%1").arg(ffmpegError(result)));
            if (packet->size <= 0 ||
                static_cast<std::size_t>(encoded.size()) + static_cast<std::size_t>(packet->size) >
                    AgentVideoProtocol::MaximumEncodedFrameBytes)
                return fail(QStringLiteral("VAAPI 编码帧超过协议大小限制。"));
            encoded.append(reinterpret_cast<const char *>(packet->data), packet->size);
            av_packet_unref(packet);
        }
        if (!hasAnnexBStartCode(encoded))
            return fail(QStringLiteral("VAAPI 编码器未生成 Annex-B 输出。"));
        return AgentMediaEncodedFrame{m_status.codec, static_cast<std::uint32_t>(image->width()),
                                      static_cast<std::uint32_t>(image->height()),
                                      std::move(encoded)};
    }

    [[nodiscard]] std::optional<AgentMediaEncodedFrame> fail(QString message) const {
        m_lastError = std::move(message);
        m_status.unavailabilityReason = m_lastError;
        return std::nullopt;
    }

    mutable AgentMediaCodecStatus m_status;
    QByteArray m_devicePath;
    mutable QString m_lastError;
    mutable std::mutex m_encoderMutex;
    mutable std::unique_ptr<FfmpegEncoderSession> m_encoderSession;
    mutable std::atomic<bool> m_forceKeyFrame{false};
    mutable FfmpegFrameDecoder m_decoder;
};

#if defined(Q_OS_WIN)

[[nodiscard]] AVPixelFormat preferredSoftwarePixelFormat(const AVCodec *encoder) {
#if LIBAVCODEC_VERSION_MAJOR >= 61
    const void *supportedConfigs = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(nullptr, encoder, AV_CODEC_CONFIG_PIX_FORMAT, 0,
                                     &supportedConfigs, &count) < 0 ||
        !supportedConfigs || count <= 0)
        return AV_PIX_FMT_NV12;
    const auto *pixelFormats = static_cast<const AVPixelFormat *>(supportedConfigs);
#else
    if (!encoder->pix_fmts)
        return AV_PIX_FMT_NV12;
    const auto *pixelFormats = encoder->pix_fmts;
#endif
    for (const auto format : {AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P}) {
        for (const AVPixelFormat *candidate = pixelFormats; *candidate != AV_PIX_FMT_NONE;
             ++candidate) {
            if (*candidate == format)
                return format;
        }
    }
    return pixelFormats[0];
}

[[nodiscard]] std::unique_ptr<FfmpegEncoderSession>
openWindowsH264Encoder(const QByteArray &name, const int width, const int height, QString &error) {
    const AVCodec *encoder = avcodec_find_encoder_by_name(name.constData());
    if (!encoder) {
        error = QStringLiteral("当前版本未编译 FFmpeg 编码器 %1。")
                    .arg(QString::fromLatin1(name));
        return nullptr;
    }
    auto session = std::make_unique<FfmpegEncoderSession>();
    session->codec = avcodec_alloc_context3(encoder);
    if (!session->codec) {
        error = QStringLiteral("FFmpeg 无法为 %1 分配编码器上下文。")
                    .arg(QString::fromLatin1(name));
        return nullptr;
    }
    session->codec->width = width;
    session->codec->height = height;
    session->codec->time_base = AVRational{1, 60};
    session->codec->framerate = AVRational{60, 1};
    session->codec->pix_fmt = preferredSoftwarePixelFormat(encoder);
    session->codec->gop_size = AgentMediaCodec::LowLatencyH264KeyframeInterval;
    session->codec->keyint_min = 1;
    session->codec->max_b_frames = 0;
    const std::int64_t targetBitRate = AgentMediaRatePolicy::h264BitRate(width, height);
    session->codec->bit_rate = targetBitRate;
    session->codec->rc_max_rate = targetBitRate;
    // A one-second VBV is appropriate for file encoding but visibly delays
    // interaction.  Bound rate-control buffering to roughly 100 ms at the
    // configured 4 Mbps target.
    session->codec->rc_buffer_size = static_cast<int>(targetBitRate / 10);
    session->codec->rc_initial_buffer_occupancy = session->codec->rc_buffer_size / 2;
    session->codec->flags |= AV_CODEC_FLAG_LOW_DELAY;

    // These are deliberately best-effort: FFmpeg exposes different private
    // options per vendor, while the portable context settings above enforce
    // our latency, B-frame and GOP invariants for every accepted backend.
    av_opt_set(session->codec->priv_data, "tune", "zerolatency", 0);
    av_opt_set(session->codec->priv_data, "zerolatency", "1", 0);
    av_opt_set(session->codec->priv_data, "repeat-headers", "1", 0);
    av_opt_set(session->codec->priv_data, "repeat_headers", "1", 0);
    av_opt_set(session->codec->priv_data, "forced_idr", "1", 0);
    av_opt_set_int(session->codec->priv_data, "bf", 0, 0);
    if (name == QByteArrayLiteral("h264_nvenc")) {
        av_opt_set(session->codec->priv_data, "preset", "p3", 0);
        av_opt_set(session->codec->priv_data, "tune", "ull", 0);
        av_opt_set(session->codec->priv_data, "rc", "cbr", 0);
        av_opt_set_int(session->codec->priv_data, "rc-lookahead", 0, 0);
        av_opt_set_int(session->codec->priv_data, "surfaces", 2, 0);
        av_opt_set_int(session->codec->priv_data, "delay", 0, 0);
        av_opt_set_int(session->codec->priv_data, "spatial-aq", 1, 0);
        av_opt_set_int(session->codec->priv_data, "aq-strength", 8, 0);
        av_opt_set_int(session->codec->priv_data, "temporal-aq", 0, 0);
    } else if (name == QByteArrayLiteral("h264_qsv")) {
        av_opt_set(session->codec->priv_data, "preset", "faster", 0);
        av_opt_set_int(session->codec->priv_data, "async_depth", 1, 0);
        av_opt_set_int(session->codec->priv_data, "look_ahead", 0, 0);
        av_opt_set_int(session->codec->priv_data, "look_ahead_depth", 0, 0);
        av_opt_set_int(session->codec->priv_data, "low_delay_brc", 1, 0);
    } else if (name == QByteArrayLiteral("h264_amf")) {
        av_opt_set(session->codec->priv_data, "usage", "ultralowlatency", 0);
        av_opt_set(session->codec->priv_data, "quality", "balanced", 0);
        av_opt_set_int(session->codec->priv_data, "async_depth", 1, 0);
        av_opt_set_int(session->codec->priv_data, "preanalysis", 0, 0);
        av_opt_set_int(session->codec->priv_data, "preencode", 0, 0);
    } else if (name == QByteArrayLiteral("h264_mf")) {
        av_opt_set_int(session->codec->priv_data, "hw_encoding", 1, 0);
        av_opt_set(session->codec->priv_data, "scenario", "display_remoting", 0);
    }
    if (const int result = avcodec_open2(session->codec, encoder, nullptr); result < 0) {
        error = QStringLiteral("FFmpeg 无法打开 %1：%2")
                    .arg(QString::fromLatin1(name), ffmpegError(result));
        return nullptr;
    }
    return session;
}

class FfmpegWindowsH264Codec final : public AgentMediaCodec {
  public:
    FfmpegWindowsH264Codec(QByteArray encoderName, QString backend)
        : m_encoderName(std::move(encoderName)),
          m_status{AgentVideoCodec::H264, std::move(backend), true, {}} {}

    [[nodiscard]] static std::shared_ptr<const FfmpegWindowsH264Codec> probe(QString &error) {
        constexpr std::array Candidates = {
            std::pair{"h264_nvenc", "FFmpeg NVIDIA NVENC H.264 (h264_nvenc)"},
            std::pair{"h264_qsv", "FFmpeg Intel Quick Sync H.264 (h264_qsv)"},
            std::pair{"h264_amf", "FFmpeg AMD AMF H.264 (h264_amf)"},
            std::pair{"h264_mf", "FFmpeg Media Foundation H.264 (h264_mf)"},
        };
        QImage probeImage(128, 128, QImage::Format_RGBA8888);
        probeImage.fill(Qt::black);
        QStringList failures;
        for (const auto &[name, backend] : Candidates) {
            auto candidate = std::make_shared<FfmpegWindowsH264Codec>(QByteArray(name),
                                                                      QString::fromLatin1(backend));
            for (int attempt = 0; attempt < 8; ++attempt) {
                const auto probe = candidate->encodeHardware(probeImage, 0, 0);
                if (probe.frame) {
                    // The probe access unit is not sent.  Start the production
                    // stream from a fresh IDR rather than returning a P-frame
                    // whose reference picture exists only inside this probe.
                    candidate->resetEncoderSession();
                    return candidate;
                }
                if (probe.failed())
                    break;
            }
            failures.append(
                QStringLiteral("%1: %2").arg(QString::fromLatin1(name), candidate->m_lastError));
        }
        error = failures.isEmpty() ? QStringLiteral("未执行 Windows H.264 硬件编码器探测。")
                                   : failures.join(QStringLiteral("; "));
        return nullptr;
    }

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return m_status;
    }

    void requestKeyFrame() const override {
        m_forceKeyFrame.store(true, std::memory_order_release);
    }

    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &image,
                                                               const int) const override {
        return encodeResult(image, 0).frame;
    }

    [[nodiscard]] AgentMediaEncodeResult encodeResult(const QImage &image,
                                                      const int) const override {
        return encodeHardware(image, 0, 0);
    }

    [[nodiscard]] AgentMediaEncodeResult
    encodeWithMetadata(const QImage &image, const int, const std::uint64_t frameId,
                       const std::uint64_t captureTimestampMicros) const override {
        return encodeHardware(image, frameId, captureTimestampMicros);
    }

    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &frame) const override {
        return frame.codec == AgentVideoCodec::Jpeg ? std::nullopt : m_decoder.decode(frame);
    }

    [[nodiscard]] AgentMediaDecodeResult decodeResult(const AgentVideoFrame &frame) const override {
        return frame.codec == AgentVideoCodec::Jpeg ? AgentMediaDecodeResult{}
                                                    : m_decoder.decodeResult(frame);
    }

  private:
    [[nodiscard]] AgentMediaEncodeResult
    encodeHardware(const QImage &source, const std::uint64_t frameId,
                   const std::uint64_t captureTimestampMicros) const {
        const auto image = normalizedEvenImage(source);
        if (!image)
            return fail(QStringLiteral("H.264 硬件编码要求图像尺寸有效且宽高为偶数。"));
        std::lock_guard lock(m_encoderMutex);
        if (!m_encoderSession || m_encoderSession->width != image->width() ||
            m_encoderSession->height != image->height()) {
            QString error;
            auto next =
                openWindowsH264Encoder(m_encoderName, image->width(), image->height(), error);
            if (!next)
                return fail(std::move(error));
            next->width = image->width();
            next->height = image->height();
            next->software = av_frame_alloc();
            next->packet = av_packet_alloc();
            if (!next->software || !next->packet)
                return fail(QStringLiteral("FFmpeg 持久帧分配失败。"));
            next->software->format = next->codec->pix_fmt;
            next->software->width = image->width();
            next->software->height = image->height();
            if (av_frame_get_buffer(next->software, 32) < 0)
                return fail(QStringLiteral("FFmpeg 持久源帧分配失败。"));
            const AVPixelFormat sourceFormat = imagePixelFormat(image->format());
            if (sourceFormat == AV_PIX_FMT_NONE)
                return fail(QStringLiteral("H.264 不支持当前源图像格式。"));
            next->scale = sws_getContext(image->width(), image->height(), sourceFormat,
                                         image->width(), image->height(), next->codec->pix_fmt,
                                         SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!next->scale)
                return fail(QStringLiteral("FFmpeg RGBA 转换初始化失败。"));
            next->sourcePixelFormat = sourceFormat;
            m_encoderSession = std::move(next);
        } else if (m_encoderSession->sourcePixelFormat != imagePixelFormat(image->format())) {
            const AVPixelFormat sourceFormat = imagePixelFormat(image->format());
            if (sourceFormat == AV_PIX_FMT_NONE)
                return fail(QStringLiteral("H.264 不支持当前源图像格式。"));
            SwsContext *nextScale = sws_getContext(
                image->width(), image->height(), sourceFormat, image->width(), image->height(),
                m_encoderSession->codec->pix_fmt, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!nextScale)
                return fail(QStringLiteral("FFmpeg 源格式转换初始化失败。"));
            sws_freeContext(m_encoderSession->scale);
            m_encoderSession->scale = nextScale;
            m_encoderSession->sourcePixelFormat = sourceFormat;
        }
        FfmpegEncoderSession &session = *m_encoderSession;
        const auto drainPackets = [&]() -> AgentMediaCodecStateMachine::IoResult {
            const int result = avcodec_receive_packet(session.codec, session.packet);
            if (result == AVERROR(EAGAIN))
                return AgentMediaCodecStateMachine::IoResult::Again;
            if (result == AVERROR_EOF)
                return AgentMediaCodecStateMachine::IoResult::End;
            if (result < 0) {
                m_lastError = QStringLiteral("%1 packet read failed: %2")
                                  .arg(QString::fromLatin1(m_encoderName), ffmpegError(result));
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            const std::int64_t packetPts =
                session.packet->pts != AV_NOPTS_VALUE ? session.packet->pts : session.packet->dts;
            if (packetPts == AV_NOPTS_VALUE || session.packet->size <= 0 ||
                static_cast<std::size_t>(session.packet->size) >
                    AgentVideoProtocol::MaximumEncodedFrameBytes) {
                av_packet_unref(session.packet);
                m_lastError = QStringLiteral("%1 encoded frame exceeded the protocol limit.")
                                  .arg(QString::fromLatin1(m_encoderName));
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            const auto metadata =
                std::find_if(session.pendingFrames.begin(), session.pendingFrames.end(),
                             [packetPts](const FfmpegEncoderSession::PendingFrame &candidate) {
                                 return candidate.pts == packetPts;
                             });
            if (metadata == session.pendingFrames.end()) {
                av_packet_unref(session.packet);
                m_lastError = QStringLiteral("%1 produced an untracked access unit.")
                                  .arg(QString::fromLatin1(m_encoderName));
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            FfmpegEncoderSession::PendingFrame frameMetadata = std::move(*metadata);
            session.pendingFrames.erase(metadata);
            QByteArray encoded(reinterpret_cast<const char *>(session.packet->data),
                               session.packet->size);
            av_packet_unref(session.packet);
            if (!hasAnnexBStartCode(encoded)) {
                m_lastError = QStringLiteral("%1 did not produce Annex-B H.264 output.")
                                  .arg(QString::fromLatin1(m_encoderName));
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            session.readyFrames.push_back(
                {AgentVideoCodec::H264, frameMetadata.width, frameMetadata.height,
                 std::move(encoded), frameMetadata.frameId, frameMetadata.captureTimestampMicros});
            return AgentMediaCodecStateMachine::IoResult::Ok;
        };
        if (AgentMediaCodecStateMachine::drain(drainPackets) !=
            AgentMediaCodecStateMachine::IoResult::Again)
            return fail(m_lastError.isEmpty()
                            ? QStringLiteral("%1 encoder session ended unexpectedly.")
                                  .arg(QString::fromLatin1(m_encoderName))
                            : m_lastError);
        // Metadata is a mirror of frames already accepted by the hardware.
        // Removing metadata does not cancel that hardware work and can also
        // make a later transmitted P-frame depend on a discarded reference.
        // When the real encoder pipeline is full, reject this newest source
        // image and let the stream's latest-only raw mailbox replace it.
        if (!AgentMediaCodecStateMachine::canAcceptFrame(session.pendingFrames.size())) {
            if (session.readyFrames.empty())
                return {{}, true};
            AgentMediaEncodedFrame frame = std::move(session.readyFrames.front());
            session.readyFrames.pop_front();
            return {{std::move(frame)}, false};
        }
        if (av_frame_make_writable(session.software) < 0)
            return fail(QStringLiteral("FFmpeg 持久源帧不可写。"));
        const uint8_t *sourceData[] = {image->constBits(), nullptr, nullptr, nullptr};
        int sourceStride[] = {static_cast<int>(image->bytesPerLine()), 0, 0, 0};
        if (sws_scale(session.scale, sourceData, sourceStride, 0, image->height(),
                      session.software->data, session.software->linesize) <= 0)
            return fail(QStringLiteral("FFmpeg RGBA 转换失败。"));
        const bool requestIdr = session.framesSinceKeyframe == 0 ||
                                m_forceKeyFrame.exchange(false, std::memory_order_acq_rel);
        const std::int64_t pts = session.nextPts;
        session.software->pts = pts;
        session.software->pict_type = requestIdr ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
        const auto sendFrame = [&]() -> AgentMediaCodecStateMachine::IoResult {
            const int result = avcodec_send_frame(session.codec, session.software);
            if (result == AVERROR(EAGAIN))
                return AgentMediaCodecStateMachine::IoResult::Again;
            if (result == AVERROR_EOF)
                return AgentMediaCodecStateMachine::IoResult::End;
            if (result < 0) {
                m_lastError = QStringLiteral("%1 frame encode failed: %2")
                                  .arg(QString::fromLatin1(m_encoderName), ffmpegError(result));
                return AgentMediaCodecStateMachine::IoResult::Failed;
            }
            return AgentMediaCodecStateMachine::IoResult::Ok;
        };
        const auto submitted = AgentMediaCodecStateMachine::submit(drainPackets, sendFrame);
        if (submitted == AgentMediaCodecStateMachine::SubmitResult::Failed)
            return fail(m_lastError.isEmpty()
                            ? QStringLiteral("%1 encoder did not accept the input frame.")
                                  .arg(QString::fromLatin1(m_encoderName))
                            : m_lastError);
        if (submitted == AgentMediaCodecStateMachine::SubmitResult::Pending) {
            if (session.readyFrames.empty())
                return {{}, true};
            AgentMediaEncodedFrame frame = std::move(session.readyFrames.front());
            session.readyFrames.pop_front();
            return {{std::move(frame)}, false};
        }
        ++session.nextPts;
        session.pendingFrames.push_back({pts, frameId, captureTimestampMicros,
                                         static_cast<std::uint32_t>(image->width()),
                                         static_cast<std::uint32_t>(image->height())});
        session.framesSinceKeyframe =
            requestIdr ? 1
                       : (session.framesSinceKeyframe + 1) %
                             AgentMediaCodec::LowLatencyH264KeyframeInterval;
        // Do not flush here: flushing ends the encoder and forced the old
        // implementation to recreate its hardware session for every frame.
        if (AgentMediaCodecStateMachine::drain(drainPackets) !=
            AgentMediaCodecStateMachine::IoResult::Again)
            return fail(m_lastError.isEmpty()
                            ? QStringLiteral("%1 encoder session ended unexpectedly.")
                                  .arg(QString::fromLatin1(m_encoderName))
                            : m_lastError);
        if (session.readyFrames.empty())
            return {{}, true};
        AgentMediaEncodedFrame frame = std::move(session.readyFrames.front());
        session.readyFrames.pop_front();
        return {{std::move(frame)}, false};
    }

    [[nodiscard]] AgentMediaEncodeResult fail(QString message) const {
        m_lastError = std::move(message);
        m_status.unavailabilityReason = m_lastError;
        return {{}, false};
    }

    void resetEncoderSession() const {
        std::lock_guard lock(m_encoderMutex);
        m_encoderSession.reset();
    }

    QByteArray m_encoderName;
    mutable AgentMediaCodecStatus m_status;
    mutable QString m_lastError;
    mutable FfmpegFrameDecoder m_decoder;
    mutable std::mutex m_encoderMutex;
    mutable std::unique_ptr<FfmpegEncoderSession> m_encoderSession;
    mutable std::atomic<bool> m_forceKeyFrame{false};
};

#endif

#endif

} // namespace

std::shared_ptr<const AgentMediaCodec>
createAgentMediaCodec(const AgentMediaCodecPreferences preferences) {
    const auto jpeg = std::make_shared<QtJpegMediaCodec>();
    if (preferences.preferredCodec == AgentVideoCodec::Jpeg) {
#ifdef REMOTE_HAS_FFMPEG_HWCODEC
        return std::make_shared<FfmpegSoftwareDecodeCodec>(
            QStringLiteral("已选择 JPEG 编码；可使用 FFmpeg 软件解码 H.264/HEVC。"));
#else
        return jpeg;
#endif
    }

#ifdef REMOTE_HAS_FFMPEG_HWCODEC
    if (!preferences.preferHardware) {
        return std::make_shared<FfmpegSoftwareDecodeCodec>(
            QStringLiteral("Hardware encode preference disabled; using software FFmpeg H264/HEVC "
                           "decode and JPEG encode."));
    }
#else
    if (!preferences.preferHardware)
        return std::make_shared<QtJpegMediaCodec>(
            QStringLiteral("当前版本未编译 FFmpeg 支持，只能使用 JPEG。"));
#endif

#ifdef REMOTE_HAS_FFMPEG_HWCODEC
#if defined(Q_OS_LINUX)
    QString reason;
    if (const auto hardware = FfmpegVaapiCodec::probe(preferences.preferredCodec, reason))
        return std::make_shared<FallbackMediaCodec>(hardware, jpeg);
    return std::make_shared<FfmpegSoftwareDecodeCodec>(
        QStringLiteral("%1; using software FFmpeg H264/HEVC decode and Qt JPEG encode.")
            .arg(reason));
#elif defined(Q_OS_WIN)
    if (preferences.preferredCodec == AgentVideoCodec::H264) {
        QString reason;
        if (const auto hardware = FfmpegWindowsH264Codec::probe(reason))
            return std::make_shared<FallbackMediaCodec>(hardware, jpeg);
        return std::make_shared<FfmpegSoftwareDecodeCodec>(
            QStringLiteral("Windows H.264 hardware probe failed: %1; using software FFmpeg "
                           "H264/HEVC decode and Qt JPEG encode.")
                .arg(reason));
    }
    return std::make_shared<FfmpegSoftwareDecodeCodec>(
        QStringLiteral("No Windows HEVC hardware encoder probe is implemented; using software "
                       "FFmpeg H264/HEVC decode and Qt JPEG encode."));
#else
    return std::make_shared<FfmpegSoftwareDecodeCodec>(
        QStringLiteral("FFmpeg hardware encoder path is unavailable on this platform; using "
                       "software H264/HEVC decode and Qt JPEG encode."));
#endif
#else
    return std::make_shared<QtJpegMediaCodec>(
        QStringLiteral("当前版本未编译 FFmpeg 支持，只能使用 JPEG。"));
#endif
}

} // namespace remote::agent
