#include "agent/AgentTransport.h"

#include "AgentCrypto.h"

#include <QMetaObject>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

#ifdef REMOTE_HAS_LIBDATACHANNEL
#include <rtc/rtc.hpp>
#endif

namespace remote::agent {
namespace {

constexpr std::size_t MaximumQueuedControlBytes = 1024 * 1024;
constexpr std::size_t MaximumQueuedControlMessages = 256;
constexpr std::size_t MaximumQueuedVideoMessages = 512;
constexpr std::size_t MaximumQueuedVideoBytes = 16 * 1024 * 1024 + 64 * 1024;
constexpr std::size_t MaximumQueuedClipboardMessages = 192;
constexpr std::size_t MaximumQueuedClipboardBytes = 41 * 1024 * 1024;
constexpr std::size_t MaximumQueuedFileMessages = 24;
constexpr std::size_t MaximumQueuedFileBytes = 2 * 1024 * 1024;
constexpr std::size_t MaximumQueuedAudioMessages = 12;
constexpr std::size_t MaximumQueuedAudioBytes = 64 * 1024;
#ifdef REMOTE_HAS_LIBDATACHANNEL
constexpr std::size_t BulkBufferedAmountHighWatermark = 2 * 1024 * 1024;
constexpr std::size_t BulkBufferedAmountLowWatermark = 512 * 1024;
constexpr std::size_t ControlBufferedAmountHighWatermark = 16 * 1024;
constexpr std::size_t ControlBufferedAmountLowWatermark = 4 * 1024;
constexpr std::size_t AudioBufferedAmountHighWatermark = 32 * 1024;
constexpr std::size_t AudioBufferedAmountLowWatermark = 8 * 1024;
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
constexpr std::uint8_t H264PayloadType = 102;
constexpr std::uint32_t H264Ssrc = 0x524d5431U; // "RMT1"
constexpr std::size_t H264MaximumFragmentBytes = 1200;

class RtpPacketObserver final : public rtc::MediaHandler {
  public:
    explicit RtpPacketObserver(std::shared_ptr<std::atomic<std::uint64_t>> count = {},
                               std::function<void()> observed = {})
        : m_count(std::move(count)), m_observed(std::move(observed)) {}

    void incoming(rtc::message_vector &messages, const rtc::message_callback &) override {
        observe(messages);
    }

    void outgoing(rtc::message_vector &messages, const rtc::message_callback &) override {
        observe(messages);
    }

  private:
    void observe(const rtc::message_vector &messages) {
        bool sawRtp = false;
        for (const auto &message : messages) {
            if (message && message->size() >= sizeof(rtc::RtpHeader) && !rtc::IsRtcp(*message) &&
                reinterpret_cast<const rtc::RtpHeader *>(message->data())->version() == 2) {
                sawRtp = true;
                break;
            }
        }
        if (!sawRtp)
            return;
        if (m_count)
            m_count->fetch_add(1, std::memory_order_relaxed);
        if (m_observed)
            m_observed();
    }

    std::shared_ptr<std::atomic<std::uint64_t>> m_count;
    std::function<void()> m_observed;
};
#endif

QByteArray bytes(std::vector<unsigned char> value) {
    return {reinterpret_cast<const char *>(value.data()), static_cast<qsizetype>(value.size())};
}
#endif

} // namespace

struct AgentTransport::Impl : std::enable_shared_from_this<AgentTransport::Impl> {
    struct QueuedControlPacket {
        std::vector<unsigned char> bytes;
        bool replaceable = false;
    };
    struct Dispatch : std::enable_shared_from_this<Dispatch> {
        std::mutex mutex;
        AgentTransport *owner = nullptr;

        void post(std::function<void(AgentTransport *)> action) {
            std::shared_ptr<Dispatch> self = shared_from_this();
            std::lock_guard lock(mutex);
            if (!owner)
                return;
            QMetaObject::invokeMethod(
                owner,
                [self = std::move(self), action = std::move(action)] {
                    AgentTransport *target = nullptr;
                    {
                        std::lock_guard innerLock(self->mutex);
                        target = self->owner;
                    }
                    if (target)
                        action(target);
                },
                Qt::QueuedConnection);
        }

        void detach() {
            std::lock_guard lock(mutex);
            owner = nullptr;
        }
    };

    Impl(AgentTransport *owner, AgentPeerRole localRole)
        : dispatch(std::make_shared<Dispatch>()), role(localRole) {
        dispatch->owner = owner;
    }

    ~Impl() {
        shutdown();
    }

    bool queueControl(std::vector<unsigned char> packet, const bool replaceable) {
        std::lock_guard lock(mutex);
        if (closed)
            return false;
        if (replaceable && !controlQueue.empty() && controlQueue.back().replaceable) {
            const std::size_t previousSize = controlQueue.back().bytes.size();
            if (queuedControlBytes - previousSize + packet.size() > MaximumQueuedControlBytes)
                return false;
            queuedControlBytes = queuedControlBytes - previousSize + packet.size();
            controlQueue.back().bytes = std::move(packet);
            return true;
        }
        if (controlQueue.size() >= MaximumQueuedControlMessages ||
            queuedControlBytes + packet.size() > MaximumQueuedControlBytes)
            return false;
        queuedControlBytes += packet.size();
        controlQueue.push_back({std::move(packet), replaceable});
        return true;
    }

    bool queueVideoBatch(std::vector<std::vector<unsigned char>> batch) {
        std::lock_guard lock(mutex);
        if (closed)
            return false;
        // Never splice two encoded frames together. If the current frame is
        // only partially flushed, retain it and replace only the queued next
        // frame so latency stays bounded without making either frame
        // impossible to reassemble.
        if (videoBatch && videoBatchIndex < videoBatch->size()) {
            if (videoBatchIndex == 0) {
                // No fragment of this frame has reached SCTP, so replacing it
                // cannot create an unreassemblable remote frame.
                videoBatch = std::move(batch);
                ++droppedStaleFrames;
                return true;
            }
            if (pendingVideoBatch) {
                ++droppedStaleFrames;
#ifdef REMOTE_HAS_LIBDATACHANNEL
                if (video && video->bufferedAmount() > BulkBufferedAmountHighWatermark)
                    ++droppedCongestionFrames;
#endif
            }
            pendingVideoBatch = std::move(batch);
        } else {
            videoBatch = std::move(batch);
            videoBatchIndex = 0;
        }
        return true;
    }

    bool queueGamepad(const std::uint8_t slot, std::vector<unsigned char> packet) {
        if (slot >= gamepadQueue.size())
            return false;
        std::lock_guard lock(mutex);
        if (closed)
            return false;
        gamepadQueue[slot] = std::move(packet);
        return true;
    }

    bool queueClipboardBatch(std::vector<std::vector<unsigned char>> batch) {
        if (batch.empty() || batch.size() > MaximumQueuedClipboardMessages)
            return false;
        std::size_t totalBytes = 0;
        for (const auto &packet : batch) {
            if (packet.empty() || packet.size() > MaximumQueuedClipboardBytes - totalBytes)
                return false;
            totalBytes += packet.size();
        }
        std::lock_guard lock(mutex);
        if (closed)
            return false;
        if (clipboardBatch && clipboardBatchIndex < clipboardBatch->size()) {
            if (clipboardBatchIndex == 0)
                clipboardBatch = std::move(batch);
            else
                pendingClipboardBatch = std::move(batch);
        } else {
            clipboardBatch = std::move(batch);
            clipboardBatchIndex = 0;
        }
        return true;
    }

    bool queueFile(std::vector<unsigned char> packet) {
        if (packet.empty() || packet.size() > MaximumQueuedFileBytes)
            return false;
        std::lock_guard lock(mutex);
        if (closed || fileQueue.size() >= MaximumQueuedFileMessages ||
            queuedFileBytes > MaximumQueuedFileBytes - packet.size())
            return false;
        queuedFileBytes += packet.size();
        fileQueue.push_back(std::move(packet));
        return true;
    }

    bool queueAudio(std::vector<unsigned char> packet) {
        if (packet.empty() || packet.size() > MaximumQueuedAudioBytes)
            return false;
        std::lock_guard lock(mutex);
        if (closed)
            return false;
        // Audio is real-time: keeping an old packet under congestion only
        // increases lip-sync delay. Retain at most a short playout window.
        while (!audioQueue.empty() &&
               (audioQueue.size() >= MaximumQueuedAudioMessages ||
                queuedAudioBytes > MaximumQueuedAudioBytes - packet.size())) {
            queuedAudioBytes -= audioQueue.front().size();
            audioQueue.pop_front();
        }
        if (queuedAudioBytes > MaximumQueuedAudioBytes - packet.size())
            return false;
        queuedAudioBytes += packet.size();
        audioQueue.push_back(std::move(packet));
        return true;
    }

#ifdef REMOTE_HAS_LIBDATACHANNEL
    static rtc::binary rtcBytes(const std::vector<unsigned char> &packet) {
        rtc::binary result(packet.size());
        std::memcpy(result.data(), packet.data(), packet.size());
        return result;
    }

    void attachChannel(const std::shared_ptr<rtc::DataChannel> &channel,
                       const AgentChannel expectedChannel) {
        const std::string expectedLabel = expectedChannel == AgentChannel::Control
                                              ? "remote.control.v1"
                                          : expectedChannel == AgentChannel::Video
                                              ? "remote.video.v1"
                                          : expectedChannel == AgentChannel::Gamepad
                                              ? "remote.gamepad.v1"
                                          : expectedChannel == AgentChannel::Clipboard
                                              ? "remote.clipboard.v1"
                                          : expectedChannel == AgentChannel::File
                                              ? "remote.file.v1"
                                              : "remote.audio.v1";
        if (!channel || channel->label() != expectedLabel) {
            if (channel)
                channel->close();
            dispatch->post([](AgentTransport *owner) {
                emit owner->errorOccurred(QStringLiteral("对端打开了未知的 Agent 通道。"));
            });
            return;
        }
        {
            std::lock_guard lock(mutex);
            if (expectedChannel == AgentChannel::Control)
                control = channel;
            else if (expectedChannel == AgentChannel::Video)
                video = channel;
            else if (expectedChannel == AgentChannel::Gamepad)
                gamepad = channel;
            else if (expectedChannel == AgentChannel::Clipboard)
                clipboard = channel;
            else if (expectedChannel == AgentChannel::File)
                file = channel;
            else
                audio = channel;
        }
        const std::weak_ptr<Impl> weak = shared_from_this();
        channel->setBufferedAmountLowThreshold(
            expectedChannel == AgentChannel::Control
                ? ControlBufferedAmountLowWatermark
            : expectedChannel == AgentChannel::Audio ? AudioBufferedAmountLowWatermark
                                                     : BulkBufferedAmountLowWatermark);
        channel->onOpen([weak, expectedChannel] {
            if (const auto self = weak.lock())
                self->flush(expectedChannel);
        });
        channel->onBufferedAmountLow([weak, expectedChannel] {
            if (const auto self = weak.lock())
                self->flush(expectedChannel);
        });
        channel->onMessage([weak, expectedChannel](rtc::message_variant message) {
            const auto self = weak.lock();
            if (!self)
                return;
            const auto *binary = std::get_if<rtc::binary>(&message);
            if (!binary) {
                self->dispatch->post([](AgentTransport *owner) {
                    emit owner->errorOccurred(
                        QStringLiteral("Agent 通道只接受通过认证的二进制数据。"));
                });
                return;
            }
            const auto packet = std::span<const unsigned char>(
                reinterpret_cast<const unsigned char *>(binary->data()), binary->size());
            std::shared_ptr<AgentPacketCodec> codec;
            {
                std::lock_guard lock(self->mutex);
                codec = self->codec;
            }
            if (!codec) {
                self->dispatch->post([](AgentTransport *owner) {
                    emit owner->errorOccurred(QStringLiteral(
                        "Agent session key was not established before data arrived."));
                    owner->close();
                });
                return;
            }
            auto decoded = codec->open(packet);
            if (!decoded || decoded.channel != expectedChannel) {
                self->dispatch->post([](AgentTransport *owner) {
                    emit owner->errorOccurred(
                        QStringLiteral("已拒绝无效或重复发送的 Agent 数据包。"));
                });
                return;
            }
            auto payload = bytes(std::move(decoded.payload));
            self->dispatch->post(
                [expectedChannel, payload = std::move(payload)](AgentTransport *owner) {
                    if (expectedChannel == AgentChannel::Control)
                        emit owner->controlMessage(payload);
                    else if (expectedChannel == AgentChannel::Video)
                        emit owner->videoMessage(payload);
                    else if (expectedChannel == AgentChannel::Gamepad)
                        emit owner->gamepadMessage(payload);
                    else if (expectedChannel == AgentChannel::Clipboard)
                        emit owner->clipboardMessage(payload);
                    else if (expectedChannel == AgentChannel::File)
                        emit owner->fileMessage(payload);
                    else
                        emit owner->audioMessage(payload);
                });
        });
        channel->onError([weak](std::string error) {
            if (const auto self = weak.lock())
                self->dispatch->post(
                    [error = QString::fromStdString(error)](AgentTransport *owner) {
                        emit owner->errorOccurred(error);
                    });
        });
    }

#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    void completePendingAnswer() {
        std::shared_ptr<rtc::PeerConnection> answerPeer;
        {
            std::lock_guard lock(mutex);
            if (!answerPending || closed || !peer)
                return;
            answerPending = false;
            answerPeer = peer;
        }
        // libdatachannel may invoke onTrack while it still owns its
        // remote-description lock. Complete the answer on our Qt queue to
        // avoid recursively entering setLocalDescription from that callback.
        dispatch->post([answerPeer = std::move(answerPeer)](AgentTransport *owner) {
            try {
                answerPeer->setLocalDescription(rtc::Description::Type::Answer);
            } catch (const std::exception &exception) {
                owner->setState(AgentTransport::State::Failed);
                emit owner->errorOccurred(QString::fromUtf8(exception.what()));
            }
        });
    }

    void attachH264Receiver(const std::shared_ptr<rtc::Track> &track) {
        if (!track || track->mid() != "video")
            return;
        const std::weak_ptr<Impl> weak = shared_from_this();
        // Incoming handlers run from the tail toward the head. Put RTCP at
        // the tail so it consumes control packets before H264 sees media;
        // the observer then sees raw RTP and the head depacketizes it.
        auto receiving =
            std::make_shared<rtc::H264RtpDepacketizer>(rtc::NalUnit::Separator::LongStartSequence);
        receiving->addToChain(std::make_shared<RtpPacketObserver>(
            std::shared_ptr<std::atomic<std::uint64_t>>{}, [weak] {
                if (const auto self = weak.lock())
                    self->dispatch->post(
                        [](AgentTransport *owner) { emit owner->h264RtpPacketReceived(); });
            }));
        receiving->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
        track->setMediaHandler(std::move(receiving));
        track->onFrame([weak](rtc::binary data, rtc::FrameInfo info) {
            if (const auto self = weak.lock()) {
                const QByteArray accessUnit(reinterpret_cast<const char *>(data.data()),
                                            static_cast<qsizetype>(data.size()));
                self->dispatch->post(
                    [accessUnit, timestamp = info.timestamp](AgentTransport *owner) {
                        emit owner->h264AccessUnit(accessUnit, timestamp);
                    });
            }
        });
        {
            std::lock_guard lock(mutex);
            h264Track = track;
        }
        dispatch->post([](AgentTransport *owner) { emit owner->h264TrackAvailable(); });
    }

    bool attachH264Sender(const std::shared_ptr<rtc::Track> &track) {
        // The controlled peer answers the controller's receive-only m-line.
        // `onTrack` exposes that negotiated m-line, but no local SSRC is
        // created for it automatically.  Without setting one here,
        // sendFrame() can appear to succeed while RTP is never emitted.
        if (!track || role != AgentPeerRole::Controlled || track->mid() != "video")
            return false;
        auto description = track->description();
        if (description.direction() == rtc::Description::Direction::RecvOnly ||
            !description.hasPayloadType(H264PayloadType))
            return false;
        const auto *rtpMap = description.rtpMap(H264PayloadType);
        if (!rtpMap || rtpMap->format != "H264")
            return false;
        if (!description.hasSSRC(H264Ssrc)) {
            description.addSSRC(H264Ssrc, "remote-agent");
            track->setDescription(std::move(description));
        }
        const std::weak_ptr<Impl> weak = shared_from_this();
        auto config = std::make_shared<rtc::RtpPacketizationConfig>(
            H264Ssrc, "remote-agent", H264PayloadType, rtc::H264RtpPacketizer::ClockRate);
        auto packetizer = std::make_shared<rtc::H264RtpPacketizer>(
            rtc::NalUnit::Separator::LongStartSequence, config, H264MaximumFragmentBytes);
        packetizer->addToChain(std::make_shared<rtc::RtcpSrReporter>(config));
        packetizer->addToChain(std::make_shared<rtc::RtcpNackResponder>());
        packetizer->addToChain(std::make_shared<rtc::PliHandler>([weak] {
            if (const auto self = weak.lock())
                self->dispatch->post(
                    [](AgentTransport *owner) { emit owner->keyFrameRequested(); });
        }));
        packetizer->addToChain(std::make_shared<RtpPacketObserver>(h264OutboundPackets));
        track->setMediaHandler(std::move(packetizer));
        {
            std::lock_guard lock(mutex);
            h264Track = track;
            h264PacketizationConfig = config;
        }
        dispatch->post([](AgentTransport *owner) { emit owner->h264NackResponderAvailable(); });
        dispatch->post([](AgentTransport *owner) { emit owner->h264TrackAvailable(); });
        return true;
    }

    std::shared_ptr<rtc::Track> createH264SenderTrack() {
        if (!peer)
            return {};
        rtc::Description::Video video("video", rtc::Description::Direction::SendOnly);
        video.addH264Codec(H264PayloadType, "42e01f");
        video.addSSRC(H264Ssrc, "remote-agent");
        auto track = peer->addTrack(std::move(video));
        return attachH264Sender(track) ? track : std::shared_ptr<rtc::Track>{};
    }

    std::shared_ptr<rtc::Track> createH264ReceiverTrack() {
        if (!peer)
            return {};
        rtc::Description::Video video("video", rtc::Description::Direction::RecvOnly);
        video.addH264Codec(H264PayloadType, "42e01f");
        auto track = peer->addTrack(std::move(video));
        attachH264Receiver(track);
        return track;
    }
#endif

    void flush(const AgentChannel channelKind) {
        if (channelKind == AgentChannel::Video) {
            flushVideo();
            return;
        }
        if (channelKind == AgentChannel::Clipboard) {
            flushClipboard();
            return;
        }
        if (channelKind == AgentChannel::File) {
            flushFile();
            return;
        }
        if (channelKind == AgentChannel::Audio) {
            flushAudio();
            return;
        }
        for (;;) {
            std::shared_ptr<rtc::DataChannel> channel;
            std::vector<unsigned char> packet;
            {
                std::lock_guard lock(mutex);
                if (closed)
                    return;
                channel = channelKind == AgentChannel::Control ? control : gamepad;
                const std::size_t highWatermark = channelKind == AgentChannel::Control
                                                      ? ControlBufferedAmountHighWatermark
                                                      : BulkBufferedAmountHighWatermark;
                if (!channel || !channel->isOpen() || channel->bufferedAmount() > highWatermark)
                    return;
                if (channelKind == AgentChannel::Control) {
                    if (controlQueue.empty())
                        return;
                    packet = std::move(controlQueue.front().bytes);
                    queuedControlBytes -= packet.size();
                    controlQueue.pop_front();
                } else {
                    const auto pending =
                        std::find_if(gamepadQueue.begin(), gamepadQueue.end(),
                                     [](const auto &entry) { return entry.has_value(); });
                    if (pending == gamepadQueue.end())
                        return;
                    packet = std::move(**pending);
                    pending->reset();
                }
            }
            // A false result means libdatachannel accepted the message into its
            // own send buffer. Do not enqueue a duplicate.
            try {
                channel->send(rtcBytes(packet));
            } catch (const std::exception &exception) {
                dispatch->post([error = QString::fromUtf8(exception.what())](
                                   AgentTransport *owner) { emit owner->errorOccurred(error); });
                return;
            } catch (...) {
                dispatch->post([](AgentTransport *owner) {
                    emit owner->errorOccurred(QStringLiteral("Agent 控制数据发送失败。"));
                });
                return;
            }
        }
    }

    void flushVideo() {
        {
            std::lock_guard lock(mutex);
            if (closed || videoFlushActive)
                return;
            videoFlushActive = true;
        }

        for (;;) {
            std::shared_ptr<rtc::DataChannel> channel;
            std::vector<unsigned char> packet;
            {
                std::lock_guard lock(mutex);
                if (closed) {
                    videoBatch.reset();
                    pendingVideoBatch.reset();
                    videoBatchIndex = 0;
                    videoFlushActive = false;
                    return;
                }
                if (!videoBatch || videoBatchIndex >= videoBatch->size()) {
                    if (pendingVideoBatch) {
                        videoBatch = std::move(pendingVideoBatch);
                        pendingVideoBatch.reset();
                        videoBatchIndex = 0;
                    } else {
                        videoBatch.reset();
                        videoBatchIndex = 0;
                        videoFlushActive = false;
                        return;
                    }
                }
                channel = video;
                if (!channel || !channel->isOpen() ||
                    channel->bufferedAmount() > BulkBufferedAmountHighWatermark) {
                    videoFlushActive = false;
                    return;
                }
                packet = std::move((*videoBatch)[videoBatchIndex]);
                ++videoBatchIndex;
            }
            try {
                channel->send(rtcBytes(packet));
            } catch (const std::exception &exception) {
                dispatch->post([error = QString::fromUtf8(exception.what())](
                                   AgentTransport *owner) { emit owner->errorOccurred(error); });
                std::lock_guard lock(mutex);
                videoFlushActive = false;
                return;
            } catch (...) {
                dispatch->post([](AgentTransport *owner) {
                    emit owner->errorOccurred(QStringLiteral("Agent 视频数据发送失败。"));
                });
                std::lock_guard lock(mutex);
                videoFlushActive = false;
                return;
            }
        }
    }

    void flushClipboard() {
        {
            std::lock_guard lock(mutex);
            if (closed || clipboardFlushActive)
                return;
            clipboardFlushActive = true;
        }

        for (;;) {
            std::shared_ptr<rtc::DataChannel> channel;
            std::vector<unsigned char> packet;
            {
                std::lock_guard lock(mutex);
                if (closed) {
                    clipboardBatch.reset();
                    pendingClipboardBatch.reset();
                    clipboardBatchIndex = 0;
                    clipboardFlushActive = false;
                    return;
                }
                if (!clipboardBatch || clipboardBatchIndex >= clipboardBatch->size()) {
                    if (pendingClipboardBatch) {
                        clipboardBatch = std::move(pendingClipboardBatch);
                        pendingClipboardBatch.reset();
                        clipboardBatchIndex = 0;
                    } else {
                        clipboardBatch.reset();
                        clipboardBatchIndex = 0;
                        clipboardFlushActive = false;
                        return;
                    }
                }
                channel = clipboard;
                if (!channel || !channel->isOpen() ||
                    channel->bufferedAmount() > BulkBufferedAmountHighWatermark) {
                    clipboardFlushActive = false;
                    return;
                }
                packet = std::move((*clipboardBatch)[clipboardBatchIndex]);
                ++clipboardBatchIndex;
            }
            try {
                channel->send(rtcBytes(packet));
            } catch (const std::exception &exception) {
                dispatch->post([error = QString::fromUtf8(exception.what())](
                                   AgentTransport *owner) { emit owner->errorOccurred(error); });
                std::lock_guard lock(mutex);
                clipboardFlushActive = false;
                return;
            } catch (...) {
                dispatch->post([](AgentTransport *owner) {
                    emit owner->errorOccurred(QStringLiteral("Agent 剪贴板数据发送失败。"));
                });
                std::lock_guard lock(mutex);
                clipboardFlushActive = false;
                return;
            }
        }
    }

    void flushFile() {
        {
            std::lock_guard lock(mutex);
            if (closed || fileFlushActive)
                return;
            fileFlushActive = true;
        }
        for (;;) {
            std::shared_ptr<rtc::DataChannel> channel;
            std::vector<unsigned char> packet;
            {
                std::lock_guard lock(mutex);
                if (closed || fileQueue.empty()) {
                    if (closed) {
                        fileQueue.clear();
                        queuedFileBytes = 0;
                    }
                    fileFlushActive = false;
                    return;
                }
                channel = file;
                if (!channel || !channel->isOpen() ||
                    channel->bufferedAmount() > BulkBufferedAmountHighWatermark) {
                    fileFlushActive = false;
                    return;
                }
                packet = std::move(fileQueue.front());
                queuedFileBytes -= packet.size();
                fileQueue.pop_front();
            }
            try {
                channel->send(rtcBytes(packet));
            } catch (const std::exception &exception) {
                dispatch->post([error = QString::fromUtf8(exception.what())](
                                   AgentTransport *owner) { emit owner->errorOccurred(error); });
                std::lock_guard lock(mutex);
                fileFlushActive = false;
                return;
            } catch (...) {
                dispatch->post([](AgentTransport *owner) {
                    emit owner->errorOccurred(QStringLiteral("Agent 文件数据发送失败。"));
                });
                std::lock_guard lock(mutex);
                fileFlushActive = false;
                return;
            }
        }
    }

    void flushAudio() {
        {
            std::lock_guard lock(mutex);
            if (closed || audioFlushActive)
                return;
            audioFlushActive = true;
        }
        for (;;) {
            std::shared_ptr<rtc::DataChannel> channel;
            std::vector<unsigned char> packet;
            {
                std::lock_guard lock(mutex);
                if (closed || audioQueue.empty()) {
                    if (closed) {
                        audioQueue.clear();
                        queuedAudioBytes = 0;
                    }
                    audioFlushActive = false;
                    return;
                }
                channel = audio;
                if (!channel || !channel->isOpen() ||
                    channel->bufferedAmount() > AudioBufferedAmountHighWatermark) {
                    audioFlushActive = false;
                    return;
                }
                packet = std::move(audioQueue.front());
                queuedAudioBytes -= packet.size();
                audioQueue.pop_front();
            }
            try {
                channel->send(rtcBytes(packet));
            } catch (const std::exception &exception) {
                dispatch->post([error = QString::fromUtf8(exception.what())](
                                   AgentTransport *owner) { emit owner->errorOccurred(error); });
                std::lock_guard lock(mutex);
                audioFlushActive = false;
                return;
            } catch (...) {
                dispatch->post([](AgentTransport *owner) {
                    emit owner->errorOccurred(QStringLiteral("Agent 音频数据发送失败。"));
                });
                std::lock_guard lock(mutex);
                audioFlushActive = false;
                return;
            }
        }
    }

    AgentTransport::Telemetry telemetry() {
        AgentTransport::Telemetry result;
        std::lock_guard lock(mutex);
        result.droppedStaleFrames = droppedStaleFrames;
        result.droppedCongestionFrames = droppedCongestionFrames;
        if (!peer)
            return result;

        if (video)
            result.videoBufferedBytes = video->bufferedAmount();
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
        // H.264 normally travels over the SRTP media track, not the legacy
        // video DataChannel.  Ignoring the track queue made the adaptive
        // capture loop believe that an overloaded RTP path had no backlog,
        // so it kept encoding frames that were already stale by the time
        // they reached the controller.
        if (role == AgentPeerRole::Controlled && h264Track)
            result.videoBufferedBytes =
                std::max(result.videoBufferedBytes, h264Track->bufferedAmount());
#endif
        const auto now = std::chrono::steady_clock::now();
        const auto sent = static_cast<std::uint64_t>(peer->bytesSent());
        if (lastStatsAt) {
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - *lastStatsAt);
            if (elapsed.count() > 0 && sent >= lastBytesSent)
                result.sendBitrateBitsPerSecond =
                    (sent - lastBytesSent) * 8000U / static_cast<std::uint64_t>(elapsed.count());
        }
        lastStatsAt = now;
        lastBytesSent = sent;
        if (const auto rtt = peer->rtt())
            result.rttMs = rtt->count();

        rtc::Candidate local;
        rtc::Candidate remote;
        if (!peer->getSelectedCandidatePair(&local, &remote))
            return result;
        if (local.type() == rtc::Candidate::Type::Unknown ||
            remote.type() == rtc::Candidate::Type::Unknown)
            return result;
        const bool relayed = local.type() == rtc::Candidate::Type::Relayed ||
                             remote.type() == rtc::Candidate::Type::Relayed;
        if (!relayed) {
            result.pathType = AgentTransport::PathType::P2P;
            return result;
        }
        const rtc::Candidate &relay =
            local.type() == rtc::Candidate::Type::Relayed ? local : remote;
        switch (relay.transportType()) {
        case rtc::Candidate::TransportType::Udp:
            result.pathType = AgentTransport::PathType::TurnUdp;
            break;
        case rtc::Candidate::TransportType::TcpActive:
        case rtc::Candidate::TransportType::TcpPassive:
        case rtc::Candidate::TransportType::TcpSo:
            result.pathType = AgentTransport::PathType::TurnTcp;
            break;
        default:
            break;
        }
        return result;
    }
#endif

    void shutdown() {
        {
            std::lock_guard lock(mutex);
            if (closed)
                return;
            closed = true;
            controlQueue.clear();
            queuedControlBytes = 0;
            videoBatch.reset();
            pendingVideoBatch.reset();
            videoBatchIndex = 0;
            videoFlushActive = false;
            clipboardBatch.reset();
            pendingClipboardBatch.reset();
            clipboardBatchIndex = 0;
            clipboardFlushActive = false;
            fileQueue.clear();
            queuedFileBytes = 0;
            fileFlushActive = false;
            audioQueue.clear();
            queuedAudioBytes = 0;
            audioFlushActive = false;
            for (auto &packet : gamepadQueue)
                packet.reset();
#ifdef REMOTE_HAS_LIBDATACHANNEL
            if (control)
                control->resetCallbacks();
            if (video)
                video->resetCallbacks();
            if (gamepad)
                gamepad->resetCallbacks();
            if (clipboard)
                clipboard->resetCallbacks();
            if (file)
                file->resetCallbacks();
            if (audio)
                audio->resetCallbacks();
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
            if (h264Track)
                h264Track->resetCallbacks();
#endif
            if (peer)
                peer->resetCallbacks();
#endif
        }
#ifdef REMOTE_HAS_LIBDATACHANNEL
        if (control)
            control->close();
        if (video)
            video->close();
        if (gamepad)
            gamepad->close();
        if (clipboard)
            clipboard->close();
        if (file)
            file->close();
        if (audio)
            audio->close();
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
        if (h264Track)
            h264Track->close();
#endif
        if (peer)
            peer->close();
#endif
    }

    std::shared_ptr<Dispatch> dispatch;
    AgentPeerRole role;
    std::shared_ptr<AgentPacketCodec> codec;
    std::mutex mutex;
    bool closed = false;
    std::deque<QueuedControlPacket> controlQueue;
    std::size_t queuedControlBytes = 0;
    std::optional<std::vector<std::vector<unsigned char>>> videoBatch;
    std::optional<std::vector<std::vector<unsigned char>>> pendingVideoBatch;
    std::size_t videoBatchIndex = 0;
    bool videoFlushActive = false;
    std::optional<std::vector<std::vector<unsigned char>>> clipboardBatch;
    std::optional<std::vector<std::vector<unsigned char>>> pendingClipboardBatch;
    std::size_t clipboardBatchIndex = 0;
    bool clipboardFlushActive = false;
    std::deque<std::vector<unsigned char>> fileQueue;
    std::size_t queuedFileBytes = 0;
    bool fileFlushActive = false;
    std::deque<std::vector<unsigned char>> audioQueue;
    std::size_t queuedAudioBytes = 0;
    bool audioFlushActive = false;
    std::array<std::optional<std::vector<unsigned char>>, 4> gamepadQueue;
    bool answerPending = false;
    std::uint64_t droppedStaleFrames = 0;
    std::uint64_t droppedCongestionFrames = 0;
#ifdef REMOTE_HAS_LIBDATACHANNEL
    std::shared_ptr<rtc::PeerConnection> peer;
    std::shared_ptr<rtc::DataChannel> control;
    std::shared_ptr<rtc::DataChannel> video;
    std::shared_ptr<rtc::DataChannel> gamepad;
    std::shared_ptr<rtc::DataChannel> clipboard;
    std::shared_ptr<rtc::DataChannel> file;
    std::shared_ptr<rtc::DataChannel> audio;
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    std::shared_ptr<rtc::Track> h264Track;
    std::shared_ptr<rtc::RtpPacketizationConfig> h264PacketizationConfig;
    std::shared_ptr<std::atomic<std::uint64_t>> h264OutboundPackets =
        std::make_shared<std::atomic<std::uint64_t>>(0);
#endif
    std::optional<std::chrono::steady_clock::time_point> lastStatsAt;
    std::uint64_t lastBytesSent = 0;
#endif
};

AgentTransport::AgentTransport(const AgentPeerRole localRole, QObject *parent)
    : QObject(parent), m_localRole(localRole), m_impl(std::make_shared<Impl>(this, localRole)) {
    qRegisterMetaType<State>();
}

AgentTransport::~AgentTransport() {
    m_impl->dispatch->detach();
    m_impl->shutdown();
}

bool AgentTransport::available() noexcept {
#ifdef REMOTE_HAS_LIBDATACHANNEL
    return true;
#else
    return false;
#endif
}

AgentTransport::State AgentTransport::state() const noexcept {
    return m_state;
}

AgentTransport::Telemetry AgentTransport::telemetry() const {
#ifdef REMOTE_HAS_LIBDATACHANNEL
    return m_impl->telemetry();
#else
    std::lock_guard lock(m_impl->mutex);
    Telemetry result;
    result.droppedStaleFrames = m_impl->droppedStaleFrames;
    result.droppedCongestionFrames = m_impl->droppedCongestionFrames;
    return result;
#endif
}

std::shared_ptr<rtc::Track> AgentTransport::h264Track() const {
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    std::lock_guard lock(m_impl->mutex);
    return m_impl->h264Track;
#else
    return {};
#endif
}

std::uint64_t AgentTransport::h264OutboundRtpPackets() const noexcept {
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    return m_impl->h264OutboundPackets->load(std::memory_order_relaxed);
#else
    return 0;
#endif
}

bool AgentTransport::sendH264RtpFrame(QByteArray accessUnit, const std::uint32_t rtpTimestamp) {
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    std::shared_ptr<rtc::Track> track;
    std::shared_ptr<rtc::RtpPacketizationConfig> packetizationConfig;
    {
        std::lock_guard lock(m_impl->mutex);
        track = m_impl->h264Track;
        packetizationConfig = m_impl->h264PacketizationConfig;
    }
    if (!track || !packetizationConfig || !track->isOpen())
        return false;
    // Track::sendFrame() does not surface whether the terminal transport
    // accepted its outgoing handler result. Set the RTP timestamp explicitly
    // and use Channel::send(), whose boolean is that acceptance result.
    packetizationConfig->timestamp = rtpTimestamp;
    rtc::binary frame(static_cast<std::size_t>(accessUnit.size()));
    std::memcpy(frame.data(), accessUnit.constData(), frame.size());
    return track->send(std::move(frame));
#else
    Q_UNUSED(accessUnit)
    Q_UNUSED(rtpTimestamp)
    return false;
#endif
}

bool AgentTransport::setSessionKey(QByteArray mediaKey) {
    if (mediaKey.size() != 32 || m_state == State::Connected || m_state == State::Closed)
        return false;
    try {
        auto codec = std::make_shared<AgentPacketCodec>(
            std::span<const unsigned char>(
                reinterpret_cast<const unsigned char *>(mediaKey.constData()),
                static_cast<std::size_t>(mediaKey.size())),
            m_localRole);
        mediaKey.fill('\0');
        std::lock_guard lock(m_impl->mutex);
        if (m_impl->codec)
            return false;
        m_impl->codec = std::move(codec);
        return true;
    } catch (const std::exception &exception) {
        mediaKey.fill('\0');
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    }
}

bool AgentTransport::start(const std::vector<AgentIceServer> &iceServers) {
    if (m_state != State::Idle)
        return false;
#ifndef REMOTE_HAS_LIBDATACHANNEL
    Q_UNUSED(iceServers)
    setState(State::Failed);
    emit errorOccurred(QStringLiteral("当前版本未包含 Agent 传输组件，请安装项目固定版本的 "
                                      "libdatachannel 依赖后重新构建。"));
    return false;
#else
    try {
        rtc::Configuration configuration;
        configuration.disableAutoNegotiation = true;
        configuration.maxMessageSize = AgentPacketCodec::MaximumPayloadSize + 64;
        for (const auto &entry : iceServers) {
            for (const QString &url : entry.urls) {
                rtc::IceServer server(url.toStdString());
                server.username = entry.username.toStdString();
                server.password = entry.credential.toStdString();
                configuration.iceServers.push_back(std::move(server));
            }
        }
        m_impl->peer = std::make_shared<rtc::PeerConnection>(std::move(configuration));
        const std::weak_ptr<Impl> weak = m_impl;
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
        if (m_localRole == AgentPeerRole::Controller) {
            // This sits between SRTP unprotection and libdatachannel's SSRC
            // dispatcher. It is a bounded diagnostic seam, not telemetry.
            m_impl->peer->setMediaHandler(std::make_shared<RtpPacketObserver>(
                std::shared_ptr<std::atomic<std::uint64_t>>{}, [weak] {
                    if (const auto self = weak.lock())
                        self->dispatch->post(
                            [](AgentTransport *owner) { emit owner->h264SrtpPacketReceived(); });
                }));
        }
#endif
        m_impl->peer->onLocalDescription([weak](rtc::Description description) {
            if (const auto self = weak.lock()) {
                const QString type = QString::fromStdString(description.typeString());
                const QString sdp = QString::fromStdString(description.generateSdp());
                self->dispatch->post([type, sdp](AgentTransport *owner) {
                    emit owner->localDescription(type, sdp);
                });
            }
        });
        m_impl->peer->onLocalCandidate([weak](rtc::Candidate candidate) {
            if (const auto self = weak.lock()) {
                const QString value = QString::fromStdString(candidate.candidate());
                const QString mid = QString::fromStdString(candidate.mid());
                self->dispatch->post([value, mid](AgentTransport *owner) {
                    emit owner->localCandidate(value, mid);
                });
            }
        });
        m_impl->peer->onStateChange([weak](const rtc::PeerConnection::State state) {
            if (const auto self = weak.lock()) {
                self->dispatch->post([state](AgentTransport *owner) {
                    switch (state) {
                    case rtc::PeerConnection::State::New:
                        owner->setState(State::Gathering);
                        break;
                    case rtc::PeerConnection::State::Connecting:
                        owner->setState(State::Connecting);
                        break;
                    case rtc::PeerConnection::State::Connected:
                        owner->setState(State::Connected);
                        break;
                    case rtc::PeerConnection::State::Disconnected:
                        owner->setState(State::Disconnected);
                        break;
                    case rtc::PeerConnection::State::Failed:
                        owner->setState(State::Failed);
                        break;
                    case rtc::PeerConnection::State::Closed:
                        owner->setState(State::Closed);
                        break;
                    }
                });
            }
        });
        m_impl->peer->onDataChannel([weak](std::shared_ptr<rtc::DataChannel> channel) {
            if (const auto self = weak.lock()) {
                if (channel->label() == "remote.control.v1")
                    self->attachChannel(channel, AgentChannel::Control);
                else if (channel->label() == "remote.video.v1")
                    self->attachChannel(channel, AgentChannel::Video);
                else if (channel->label() == "remote.gamepad.v1")
                    self->attachChannel(channel, AgentChannel::Gamepad);
                else if (channel->label() == "remote.clipboard.v1")
                    self->attachChannel(channel, AgentChannel::Clipboard);
                else if (channel->label() == "remote.file.v1")
                    self->attachChannel(channel, AgentChannel::File);
                else if (channel->label() == "remote.audio.v1")
                    self->attachChannel(channel, AgentChannel::Audio);
                else {
                    channel->close();
                    self->dispatch->post([](AgentTransport *owner) {
                        emit owner->errorOccurred(
                            QStringLiteral("对端打开了未知的 Agent 通道。"));
                    });
                }
            }
        });
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
        m_impl->peer->onTrack([weak](std::shared_ptr<rtc::Track> track) {
            if (const auto self = weak.lock()) {
                if (self->role == AgentPeerRole::Controlled) {
                    self->attachH264Sender(track);
                    // The answer SDP must be generated only after the
                    // controlled peer's SSRC is placed on this m-line.
                    self->completePendingAnswer();
                }
            }
        });
#endif
        if (m_localRole == AgentPeerRole::Controller) {
            m_impl->attachChannel(m_impl->peer->createDataChannel("remote.control.v1"),
                                  AgentChannel::Control);
            rtc::DataChannelInit videoInit;
            // An incomplete desktop frame is disposable.  Zero retransmits
            // prevents a lost old fragment from stalling newer video frames.
            videoInit.reliability.unordered = videoChannelUnordered();
            videoInit.reliability.maxRetransmits = videoMaxRetransmits();
            m_impl->attachChannel(m_impl->peer->createDataChannel("remote.video.v1", videoInit),
                                  AgentChannel::Video);
            rtc::DataChannelInit gamepadInit;
            gamepadInit.reliability.unordered = gamepadChannelUnordered();
            gamepadInit.reliability.maxRetransmits = gamepadMaxRetransmits();
            m_impl->attachChannel(m_impl->peer->createDataChannel("remote.gamepad.v1", gamepadInit),
                                  AgentChannel::Gamepad);
            m_impl->attachChannel(m_impl->peer->createDataChannel("remote.clipboard.v1"),
                                  AgentChannel::Clipboard);
            m_impl->attachChannel(m_impl->peer->createDataChannel("remote.file.v1"),
                                  AgentChannel::File);
            rtc::DataChannelInit audioInit;
            audioInit.reliability.unordered = audioChannelUnordered();
            audioInit.reliability.maxRetransmits = audioMaxRetransmits();
            m_impl->attachChannel(m_impl->peer->createDataChannel("remote.audio.v1", audioInit),
                                  AgentChannel::Audio);
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
            // The offer exposes a receive-only H.264 section. Controlled
            // installs the sender handler for that section before its answer.
            m_impl->createH264ReceiverTrack();
#endif
            m_impl->peer->setLocalDescription(rtc::Description::Type::Offer);
        }
        setState(State::Gathering);
        return true;
    } catch (const std::exception &exception) {
        setState(State::Failed);
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    }
#endif
}

bool AgentTransport::setRemoteDescription(QString type, QString sdp) {
#ifndef REMOTE_HAS_LIBDATACHANNEL
    Q_UNUSED(type)
    Q_UNUSED(sdp)
    return false;
#else
    if (!m_impl->peer || (type != QStringLiteral("offer") && type != QStringLiteral("answer")) ||
        sdp.isEmpty())
        return false;
    try {
        const bool shouldAnswer =
            m_localRole == AgentPeerRole::Controlled && type == QStringLiteral("offer");
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
        if (shouldAnswer) {
            std::lock_guard lock(m_impl->mutex);
            m_impl->answerPending = true;
        }
#endif
        m_impl->peer->setRemoteDescription(rtc::Description(sdp.toStdString(), type.toStdString()));
        if (shouldAnswer) {
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
            // onTrack completes the answer after configuring the unique
            // controlled sender. DataChannel-only builds have no media track.
#else
            m_impl->peer->setLocalDescription(rtc::Description::Type::Answer);
#endif
        }
        return true;
    } catch (const std::exception &exception) {
        setState(State::Failed);
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    }
#endif
}

bool AgentTransport::addRemoteCandidate(QString candidate, QString mid) {
#ifndef REMOTE_HAS_LIBDATACHANNEL
    Q_UNUSED(candidate)
    Q_UNUSED(mid)
    return false;
#else
    if (!m_impl->peer || candidate.isEmpty() || candidate.size() > 4096 || mid.size() > 64)
        return false;
    try {
        m_impl->peer->addRemoteCandidate(
            rtc::Candidate(candidate.toStdString(), mid.toStdString()));
        return true;
    } catch (const std::exception &exception) {
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    }
#endif
}

bool AgentTransport::sendControl(QByteArray payload) {
    return sendControlImpl(std::move(payload), false);
}

bool AgentTransport::sendLatestControl(QByteArray payload) {
    return sendControlImpl(std::move(payload), true);
}

bool AgentTransport::sendControlImpl(QByteArray payload, const bool replaceable) {
    if (payload.size() < 0 ||
        static_cast<std::size_t>(payload.size()) > AgentPacketCodec::MaximumPayloadSize)
        return false;
    std::shared_ptr<AgentPacketCodec> codec;
    {
        std::lock_guard lock(m_impl->mutex);
        codec = m_impl->codec;
    }
    if (!codec)
        return false;
    std::vector<unsigned char> packet;
    try {
        packet = codec->seal(AgentChannel::Control,
                             {reinterpret_cast<const unsigned char *>(payload.constData()),
                              static_cast<std::size_t>(payload.size())});
    } catch (const std::exception &exception) {
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    } catch (...) {
        emit errorOccurred(QStringLiteral("Agent 控制数据认证封装失败。"));
        return false;
    }
#ifdef REMOTE_HAS_LIBDATACHANNEL
    if (!m_impl->queueControl(std::move(packet), replaceable))
        return false;
    m_impl->flush(AgentChannel::Control);
    return true;
#else
    return m_impl->queueControl(std::move(packet), replaceable);
#endif
}

bool AgentTransport::sendVideoBatch(const std::vector<QByteArray> &payloads) {
    // Desktop video is controlled -> controller.  Keeping the legacy SCTP
    // path under the same role guard prevents a controller-side RTP failure
    // from silently becoming a second outbound video stream.
    if (m_localRole != AgentPeerRole::Controlled)
        return false;
    if (payloads.empty() || payloads.size() > MaximumQueuedVideoMessages)
        return false;
    std::size_t totalBytes = 0;
    for (const QByteArray &payload : payloads) {
        if (payload.isEmpty() || payload.size() < 0 ||
            static_cast<std::size_t>(payload.size()) > AgentPacketCodec::MaximumPayloadSize ||
            totalBytes > MaximumQueuedVideoBytes - static_cast<std::size_t>(payload.size()))
            return false;
        totalBytes += static_cast<std::size_t>(payload.size());
    }
    std::shared_ptr<AgentPacketCodec> codec;
    {
        std::lock_guard lock(m_impl->mutex);
        codec = m_impl->codec;
    }
    if (!codec)
        return false;
    std::vector<std::vector<unsigned char>> packets;
    packets.reserve(payloads.size());
    try {
        for (const QByteArray &payload : payloads) {
            packets.push_back(codec->seal(
                AgentChannel::Video, {reinterpret_cast<const unsigned char *>(payload.constData()),
                                      static_cast<std::size_t>(payload.size())}));
        }
    } catch (const std::exception &exception) {
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    } catch (...) {
        emit errorOccurred(QStringLiteral("Agent 视频数据认证封装失败。"));
        return false;
    }
    if (!m_impl->queueVideoBatch(std::move(packets)))
        return false;
#ifdef REMOTE_HAS_LIBDATACHANNEL
    m_impl->flush(AgentChannel::Video);
#endif
    return true;
}

bool AgentTransport::sendVideo(QByteArray payload) {
    return sendVideoBatch({std::move(payload)});
}

bool AgentTransport::sendGamepad(const std::uint8_t slot, QByteArray payload) {
    if (slot >= 4 || payload.isEmpty() || payload.size() < 0 ||
        static_cast<std::size_t>(payload.size()) > AgentPacketCodec::MaximumPayloadSize)
        return false;
    std::shared_ptr<AgentPacketCodec> codec;
    {
        std::lock_guard lock(m_impl->mutex);
        codec = m_impl->codec;
    }
    if (!codec)
        return false;
    std::vector<unsigned char> packet;
    try {
        packet = codec->seal(AgentChannel::Gamepad,
                             {reinterpret_cast<const unsigned char *>(payload.constData()),
                              static_cast<std::size_t>(payload.size())});
    } catch (const std::exception &exception) {
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    } catch (...) {
        emit errorOccurred(QStringLiteral("Agent 手柄数据认证封装失败。"));
        return false;
    }
    if (!m_impl->queueGamepad(slot, std::move(packet)))
        return false;
#ifdef REMOTE_HAS_LIBDATACHANNEL
    m_impl->flush(AgentChannel::Gamepad);
#endif
    return true;
}

bool AgentTransport::sendClipboardBatch(const std::vector<QByteArray> &payloads) {
    if (payloads.empty() || payloads.size() > MaximumQueuedClipboardMessages)
        return false;
    std::shared_ptr<AgentPacketCodec> codec;
    {
        std::lock_guard lock(m_impl->mutex);
        codec = m_impl->codec;
    }
    if (!codec)
        return false;
    std::vector<std::vector<unsigned char>> packets;
    packets.reserve(payloads.size());
    std::size_t totalBytes = 0;
    try {
        for (const QByteArray &payload : payloads) {
            if (payload.isEmpty() || payload.size() < 0 ||
                static_cast<std::size_t>(payload.size()) > AgentPacketCodec::MaximumPayloadSize ||
                totalBytes > MaximumQueuedClipboardBytes -
                                 static_cast<std::size_t>(payload.size()))
                return false;
            totalBytes += static_cast<std::size_t>(payload.size());
            packets.push_back(codec->seal(
                AgentChannel::Clipboard,
                {reinterpret_cast<const unsigned char *>(payload.constData()),
                 static_cast<std::size_t>(payload.size())}));
        }
    } catch (const std::exception &exception) {
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    } catch (...) {
        emit errorOccurred(QStringLiteral("Agent 剪贴板数据认证封装失败。"));
        return false;
    }
    if (!m_impl->queueClipboardBatch(std::move(packets)))
        return false;
#ifdef REMOTE_HAS_LIBDATACHANNEL
    m_impl->flush(AgentChannel::Clipboard);
#endif
    return true;
}

bool AgentTransport::sendFileMessage(QByteArray payload) {
    if (payload.isEmpty() || payload.size() < 0 ||
        static_cast<std::size_t>(payload.size()) > AgentPacketCodec::MaximumPayloadSize)
        return false;
    std::shared_ptr<AgentPacketCodec> codec;
    {
        std::lock_guard lock(m_impl->mutex);
        codec = m_impl->codec;
    }
    if (!codec)
        return false;
    std::vector<unsigned char> packet;
    try {
        packet = codec->seal(AgentChannel::File,
                             {reinterpret_cast<const unsigned char *>(payload.constData()),
                              static_cast<std::size_t>(payload.size())});
    } catch (const std::exception &exception) {
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    } catch (...) {
        emit errorOccurred(QStringLiteral("Agent 文件数据认证封装失败。"));
        return false;
    }
    if (!m_impl->queueFile(std::move(packet)))
        return false;
#ifdef REMOTE_HAS_LIBDATACHANNEL
    m_impl->flush(AgentChannel::File);
#endif
    return true;
}

bool AgentTransport::sendAudio(QByteArray payload) {
    if (m_localRole != AgentPeerRole::Controlled || payload.isEmpty() || payload.size() < 0 ||
        static_cast<std::size_t>(payload.size()) > AgentPacketCodec::MaximumPayloadSize)
        return false;
    std::shared_ptr<AgentPacketCodec> codec;
    {
        std::lock_guard lock(m_impl->mutex);
        codec = m_impl->codec;
    }
    if (!codec)
        return false;
    std::vector<unsigned char> packet;
    try {
        packet = codec->seal(AgentChannel::Audio,
                             {reinterpret_cast<const unsigned char *>(payload.constData()),
                              static_cast<std::size_t>(payload.size())});
    } catch (const std::exception &exception) {
        emit errorOccurred(QString::fromUtf8(exception.what()));
        return false;
    } catch (...) {
        emit errorOccurred(QStringLiteral("Agent 音频数据认证封装失败。"));
        return false;
    }
    if (!m_impl->queueAudio(std::move(packet)))
        return false;
#ifdef REMOTE_HAS_LIBDATACHANNEL
    m_impl->flush(AgentChannel::Audio);
#endif
    return true;
}

void AgentTransport::close() {
    if (m_state == State::Closed)
        return;
    m_impl->shutdown();
    setState(State::Closed);
}

void AgentTransport::setState(const State state) {
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(state);
}

} // namespace remote::agent
