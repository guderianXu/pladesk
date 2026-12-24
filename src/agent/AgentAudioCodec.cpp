#include "agent/AgentAudioCodec.h"

#include <QMutex>
#include <QMutexLocker>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

#ifdef REMOTE_HAS_FFMPEG_AUDIO
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/version_major.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}
#endif

namespace remote::agent {

struct AgentAudioCodec::Impl {
    QMutex mutex;
    AgentAudioCodecStatus status;
#ifdef REMOTE_HAS_FFMPEG_AUDIO
    struct Encoder {
        AVCodecContext *context = nullptr;
        AVFrame *frame = nullptr;
        AVPacket *packet = nullptr;
        SwrContext *resample = nullptr;
        int channels = 0;
        std::int64_t nextPts = 0;

        ~Encoder() {
            if (resample)
                swr_free(&resample);
            if (packet)
                av_packet_free(&packet);
            if (frame)
                av_frame_free(&frame);
            if (context)
                avcodec_free_context(&context);
        }
    };
    struct Decoder {
        AVCodecContext *context = nullptr;
        AVFrame *frame = nullptr;
        AVPacket *packet = nullptr;
        SwrContext *resample = nullptr;
        int channels = 0;
        AVSampleFormat inputFormat = AV_SAMPLE_FMT_NONE;
        int inputRate = 0;
        AVChannelLayout inputLayout{};

        ~Decoder() {
            if (resample)
                swr_free(&resample);
            av_channel_layout_uninit(&inputLayout);
            if (packet)
                av_packet_free(&packet);
            if (frame)
                av_frame_free(&frame);
            if (context)
                avcodec_free_context(&context);
        }
    };
    std::unique_ptr<Encoder> encoder;
    std::unique_ptr<Decoder> decoder;
#endif
};

#ifdef REMOTE_HAS_FFMPEG_AUDIO
namespace {

QString ffmpegError(const int code) {
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof(text));
    return QString::fromUtf8(text);
}

const AVCodec *opusEncoder() {
    if (const AVCodec *codec = avcodec_find_encoder_by_name("libopus"))
        return codec;
    if (const AVCodec *codec = avcodec_find_encoder_by_name("opus"))
        return codec;
    return avcodec_find_encoder(AV_CODEC_ID_OPUS);
}

AVSampleFormat firstSampleFormat(const AVCodec *codec, const AVCodecContext *context) {
#if LIBAVCODEC_VERSION_MAJOR >= 61
    const void *formats = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(context, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &formats,
                                     &count) >= 0 && formats && count > 0)
        return static_cast<const AVSampleFormat *>(formats)[0];
#else
    Q_UNUSED(context)
    if (codec && codec->sample_fmts && codec->sample_fmts[0] != AV_SAMPLE_FMT_NONE)
        return codec->sample_fmts[0];
#endif
    return AV_SAMPLE_FMT_FLTP;
}

std::unique_ptr<AgentAudioCodec::Impl::Encoder> createEncoder(const int channels,
                                                               QString *error,
                                                               QString *backend) {
    const AVCodec *codec = opusEncoder();
    if (!codec) {
        *error = QStringLiteral("FFmpeg 未提供 Opus 编码器。");
        return {};
    }
    auto encoder = std::make_unique<AgentAudioCodec::Impl::Encoder>();
    encoder->context = avcodec_alloc_context3(codec);
    encoder->frame = av_frame_alloc();
    encoder->packet = av_packet_alloc();
    if (!encoder->context || !encoder->frame || !encoder->packet) {
        *error = QStringLiteral("无法分配 Opus 编码器。");
        return {};
    }
    encoder->channels = channels;
    encoder->context->sample_rate = AgentAudioProtocol::SampleRate;
    encoder->context->time_base = {1, static_cast<int>(AgentAudioProtocol::SampleRate)};
    encoder->context->bit_rate = channels == 1 ? 64'000 : 96'000;
    encoder->context->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    av_channel_layout_default(&encoder->context->ch_layout, channels);
    encoder->context->sample_fmt = firstSampleFormat(codec, encoder->context);
    encoder->context->flags |= AV_CODEC_FLAG_LOW_DELAY;
    const int opened = avcodec_open2(encoder->context, codec, nullptr);
    if (opened < 0) {
        *error = QStringLiteral("无法启动 Opus 编码器：%1").arg(ffmpegError(opened));
        return {};
    }
    encoder->frame->format = encoder->context->sample_fmt;
    encoder->frame->sample_rate = encoder->context->sample_rate;
    encoder->frame->nb_samples = AgentAudioCodec::DefaultFrameSamples;
    if (av_channel_layout_copy(&encoder->frame->ch_layout, &encoder->context->ch_layout) < 0 ||
        av_frame_get_buffer(encoder->frame, 0) < 0) {
        *error = QStringLiteral("无法分配 Opus 音频帧。");
        return {};
    }
    AVChannelLayout inputLayout{};
    av_channel_layout_default(&inputLayout, channels);
    const int configured = swr_alloc_set_opts2(
        &encoder->resample, &encoder->context->ch_layout, encoder->context->sample_fmt,
        encoder->context->sample_rate, &inputLayout, AV_SAMPLE_FMT_S16,
        AgentAudioProtocol::SampleRate, 0, nullptr);
    av_channel_layout_uninit(&inputLayout);
    if (configured < 0 || !encoder->resample || swr_init(encoder->resample) < 0) {
        *error = QStringLiteral("无法初始化 Opus 输入重采样器。");
        return {};
    }
    *backend = QString::fromUtf8(codec->name);
    return encoder;
}

std::unique_ptr<AgentAudioCodec::Impl::Decoder> createDecoder(const int channels,
                                                               QString *error) {
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_OPUS);
    if (!codec) {
        *error = QStringLiteral("FFmpeg 未提供 Opus 解码器。");
        return {};
    }
    auto decoder = std::make_unique<AgentAudioCodec::Impl::Decoder>();
    decoder->context = avcodec_alloc_context3(codec);
    decoder->frame = av_frame_alloc();
    decoder->packet = av_packet_alloc();
    if (!decoder->context || !decoder->frame || !decoder->packet) {
        *error = QStringLiteral("无法分配 Opus 解码器。");
        return {};
    }
    decoder->channels = channels;
    decoder->context->sample_rate = AgentAudioProtocol::SampleRate;
    av_channel_layout_default(&decoder->context->ch_layout, channels);
    decoder->context->flags |= AV_CODEC_FLAG_LOW_DELAY;
    const int opened = avcodec_open2(decoder->context, codec, nullptr);
    if (opened < 0) {
        *error = QStringLiteral("无法启动 Opus 解码器：%1").arg(ffmpegError(opened));
        return {};
    }
    return decoder;
}

bool ensureDecoderResampler(AgentAudioCodec::Impl::Decoder &decoder, const AVFrame &frame,
                            QString *error) {
    const bool unchanged = decoder.resample && decoder.inputFormat == frame.format &&
                           decoder.inputRate == frame.sample_rate &&
                           av_channel_layout_compare(&decoder.inputLayout, &frame.ch_layout) == 0;
    if (unchanged)
        return true;
    if (decoder.resample)
        swr_free(&decoder.resample);
    av_channel_layout_uninit(&decoder.inputLayout);
    if (av_channel_layout_copy(&decoder.inputLayout, &frame.ch_layout) < 0) {
        *error = QStringLiteral("无法复制 Opus 输出声道布局。");
        return false;
    }
    decoder.inputFormat = static_cast<AVSampleFormat>(frame.format);
    decoder.inputRate = frame.sample_rate;
    AVChannelLayout outputLayout{};
    av_channel_layout_default(&outputLayout, decoder.channels);
    const int configured = swr_alloc_set_opts2(
        &decoder.resample, &outputLayout, AV_SAMPLE_FMT_S16, AgentAudioProtocol::SampleRate,
        &frame.ch_layout, decoder.inputFormat, frame.sample_rate, 0, nullptr);
    av_channel_layout_uninit(&outputLayout);
    if (configured < 0 || !decoder.resample || swr_init(decoder.resample) < 0) {
        *error = QStringLiteral("无法初始化 Opus 输出重采样器。");
        return false;
    }
    return true;
}

} // namespace
#endif

AgentAudioCodec::AgentAudioCodec() : m_impl(std::make_unique<Impl>()) {
#ifdef REMOTE_HAS_FFMPEG_AUDIO
    m_impl->status.available = opusEncoder() && avcodec_find_decoder(AV_CODEC_ID_OPUS);
    m_impl->status.backend = QStringLiteral("FFmpeg Opus");
    if (!m_impl->status.available)
        m_impl->status.error = QStringLiteral("FFmpeg 缺少 Opus 编码器或解码器。");
#else
    m_impl->status.error = QStringLiteral("当前构建未包含 FFmpeg Opus 音频支持。");
#endif
}

AgentAudioCodec::~AgentAudioCodec() = default;

AgentAudioCodecStatus AgentAudioCodec::status() const {
    QMutexLocker lock(&m_impl->mutex);
    return m_impl->status;
}

std::optional<QByteArray> AgentAudioCodec::encodePcm(const QByteArray &pcm,
                                                     const std::uint8_t channels,
                                                     const std::uint16_t sampleCount) {
#ifndef REMOTE_HAS_FFMPEG_AUDIO
    Q_UNUSED(pcm)
    Q_UNUSED(channels)
    Q_UNUSED(sampleCount)
    return std::nullopt;
#else
    if ((channels != 1 && channels != 2) || !AgentAudioProtocol::validSampleCount(sampleCount) ||
        sampleCount != DefaultFrameSamples ||
        pcm.size() != static_cast<qsizetype>(sampleCount) * channels * BytesPerSample)
        return std::nullopt;
    QMutexLocker lock(&m_impl->mutex);
    QString error;
    if (!m_impl->encoder || m_impl->encoder->channels != channels) {
        QString backend;
        m_impl->encoder = createEncoder(channels, &error, &backend);
        if (!m_impl->encoder) {
            m_impl->status.available = false;
            m_impl->status.error = error;
            return std::nullopt;
        }
        m_impl->status.available = true;
        m_impl->status.backend = QStringLiteral("FFmpeg %1").arg(backend);
        m_impl->status.error.clear();
    }
    auto &encoder = *m_impl->encoder;
    if (av_frame_make_writable(encoder.frame) < 0)
        return std::nullopt;
    const auto *source = reinterpret_cast<const std::uint8_t *>(pcm.constData());
    const std::uint8_t *sources[] = {source};
    if (swr_convert(encoder.resample, encoder.frame->data, sampleCount, sources, sampleCount) !=
        sampleCount)
        return std::nullopt;
    encoder.frame->pts = encoder.nextPts;
    encoder.nextPts += sampleCount;
    const int sent = avcodec_send_frame(encoder.context, encoder.frame);
    if (sent < 0)
        return std::nullopt;
    const int received = avcodec_receive_packet(encoder.context, encoder.packet);
    if (received < 0)
        return std::nullopt;
    QByteArray output(reinterpret_cast<const char *>(encoder.packet->data), encoder.packet->size);
    av_packet_unref(encoder.packet);
    if (output.isEmpty() || output.size() > AgentAudioProtocol::MaximumPayloadBytes)
        return std::nullopt;
    return output;
#endif
}

std::optional<QByteArray> AgentAudioCodec::decodeOpus(const QByteArray &opus,
                                                      const std::uint8_t channels,
                                                      const std::uint16_t sampleCount) {
#ifndef REMOTE_HAS_FFMPEG_AUDIO
    Q_UNUSED(opus)
    Q_UNUSED(channels)
    Q_UNUSED(sampleCount)
    return std::nullopt;
#else
    if ((channels != 1 && channels != 2) || !AgentAudioProtocol::validSampleCount(sampleCount) ||
        opus.isEmpty() || opus.size() > AgentAudioProtocol::MaximumPayloadBytes)
        return std::nullopt;
    QMutexLocker lock(&m_impl->mutex);
    QString error;
    if (!m_impl->decoder || m_impl->decoder->channels != channels) {
        m_impl->decoder = createDecoder(channels, &error);
        if (!m_impl->decoder) {
            m_impl->status.available = false;
            m_impl->status.error = error;
            return std::nullopt;
        }
    }
    auto &decoder = *m_impl->decoder;
    if (av_new_packet(decoder.packet, opus.size()) < 0)
        return std::nullopt;
    std::memcpy(decoder.packet->data, opus.constData(), static_cast<std::size_t>(opus.size()));
    const int sent = avcodec_send_packet(decoder.context, decoder.packet);
    av_packet_unref(decoder.packet);
    if (sent < 0 || avcodec_receive_frame(decoder.context, decoder.frame) < 0)
        return std::nullopt;
    if (!ensureDecoderResampler(decoder, *decoder.frame, &error)) {
        av_frame_unref(decoder.frame);
        m_impl->status.error = error;
        return std::nullopt;
    }
    const int capacity = std::max<int>(sampleCount,
                                       swr_get_out_samples(decoder.resample,
                                                           decoder.frame->nb_samples));
    if (capacity <= 0 || capacity > 5'760)
        return std::nullopt;
    QByteArray pcm(static_cast<qsizetype>(capacity) * channels * BytesPerSample, Qt::Uninitialized);
    auto *destination = reinterpret_cast<std::uint8_t *>(pcm.data());
    std::uint8_t *destinations[] = {destination};
    std::array<const std::uint8_t *, AV_NUM_DATA_POINTERS> sources{};
    const int sourcePlanes = av_sample_fmt_is_planar(
                                 static_cast<AVSampleFormat>(decoder.frame->format))
                                 ? std::min<int>(decoder.frame->ch_layout.nb_channels,
                                                 static_cast<int>(sources.size()))
                                 : 1;
    for (int plane = 0; plane < sourcePlanes; ++plane)
        sources[static_cast<std::size_t>(plane)] = decoder.frame->extended_data[plane];
    const int converted = swr_convert(decoder.resample, destinations, capacity, sources.data(),
                                      decoder.frame->nb_samples);
    av_frame_unref(decoder.frame);
    if (converted <= 0)
        return std::nullopt;
    pcm.resize(static_cast<qsizetype>(converted) * channels * BytesPerSample);
    return pcm;
#endif
}

} // namespace remote::agent
