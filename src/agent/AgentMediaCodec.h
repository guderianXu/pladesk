#pragma once

#include "AgentVideoProtocol.h"

#include <QByteArray>
#include <QImage>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace remote::agent {

struct AgentMediaCodecStatus {
    AgentVideoCodec codec = AgentVideoCodec::Jpeg;
    QString backend;
    bool hardwareAccelerated = false;
    QString unavailabilityReason;
};

struct AgentMediaCodecPreferences {
    AgentVideoCodec preferredCodec = AgentVideoCodec::H264;
    bool preferHardware = true;
    int jpegQuality = 75;
};

// H.264 desktop detail depends primarily on source pixels, not the JPEG
// quality control retained for the fallback codec. Keep a bounded bitrate
// that scales smoothly from small desktops through 4K.
struct AgentMediaRatePolicy final {
    [[nodiscard]] static constexpr std::int64_t h264BitRate(const std::uint32_t width,
                                                            const std::uint32_t height) noexcept {
        constexpr std::int64_t MinimumBitRate = 4'000'000;
        constexpr std::int64_t MaximumBitRate = 20'000'000;
        const std::int64_t pixels = static_cast<std::int64_t>(width) * height;
        const std::int64_t scaled = pixels * 3;
        return scaled < MinimumBitRate   ? MinimumBitRate
               : scaled > MaximumBitRate ? MaximumBitRate
                                         : scaled;
    }
};

struct AgentMediaEncodedFrame {
    AgentVideoCodec codec = AgentVideoCodec::Jpeg;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    QByteArray encoded;
    // Set by encodeWithMetadata. A delayed hardware encoder returns the
    // capture identity belonging to the access unit, not the most recently
    // submitted input image.
    std::uint64_t frameId = 0;
    std::uint64_t captureTimestampMicros = 0;
};

struct AgentMediaEncodeResult {
    std::optional<AgentMediaEncodedFrame> frame;
    // The encoder accepted (or is still draining) input but has no complete
    // access unit yet. This is normal for asynchronous hardware backends and
    // must not cause a JPEG fallback.
    bool pending = false;

    [[nodiscard]] bool failed() const noexcept {
        return !frame && !pending;
    }
};

struct AgentMediaDecodeResult {
    std::optional<QImage> image;
    // A decoder may have accepted an access unit but need a later packet
    // before it can emit a displayable frame.  This is not a fatal session
    // error and callers must wait for more input without switching codecs.
    bool pending = false;

    [[nodiscard]] bool failed() const noexcept {
        return !image && !pending;
    }
};

// A small, FFmpeg-independent adapter for its send/receive contract.  It
// keeps the production code and deterministic state-machine tests on the
// same rules: receive must be drained before send, and EAGAIN from send must
// be followed by another complete drain before one retry.
class AgentMediaCodecStateMachine final {
  public:
    enum class IoResult { Ok, Again, End, Failed };
    enum class SubmitResult { Submitted, Pending, Failed };

    // At 60 FPS, eight asynchronous submissions can already represent more
    // than 130 ms of obsolete desktop state before network and presentation
    // latency are counted.  Keep only the frame being encoded and one newer
    // replacement candidate.
    static constexpr std::size_t MaximumPendingFrames = 2;

    [[nodiscard]] static constexpr bool canAcceptFrame(const std::size_t pendingFrames) noexcept {
        return pendingFrames < MaximumPendingFrames;
    }

    [[nodiscard]] static constexpr bool
    sessionRequiresRebuild(const AgentVideoCodec activeCodec, const std::uint32_t activeWidth,
                           const std::uint32_t activeHeight, const AgentVideoCodec nextCodec,
                           const std::uint32_t nextWidth, const std::uint32_t nextHeight) {
        return activeCodec != nextCodec || activeWidth != nextWidth || activeHeight != nextHeight;
    }

    template <typename Receive> [[nodiscard]] static IoResult drain(Receive &&receive) {
        for (;;) {
            const IoResult result = receive();
            if (result != IoResult::Ok)
                return result;
        }
    }

    template <typename Receive, typename Send>
    [[nodiscard]] static SubmitResult submit(Receive &&receive, Send &&send) {
        if (drain(receive) != IoResult::Again)
            return SubmitResult::Failed;
        IoResult result = send();
        if (result == IoResult::Again) {
            if (drain(receive) != IoResult::Again)
                return SubmitResult::Failed;
            result = send();
        }
        if (result == IoResult::Ok)
            return SubmitResult::Submitted;
        // A still-full implementation is allowed to reject this newest input
        // for low latency, but the next invocation will drain again.
        return result == IoResult::Again ? SubmitResult::Pending : SubmitResult::Failed;
    }

    template <typename PendingCount, typename DropOldest>
    [[nodiscard]] static bool discardOldestUntilBounded(PendingCount &&pendingCount,
                                                        DropOldest &&dropOldest) {
        for (std::size_t drops = 0; pendingCount() >= MaximumPendingFrames; ++drops) {
            if (drops >= MaximumPendingFrames)
                return false;
            dropOldest();
        }
        return true;
    }
};

class AgentMediaCodec {
  public:
    // A lost unordered SCTP video fragment invalidates its access unit.  Keep
    // recovery bounded by emitting an IDR at least twice per second at the
    // normal 60 FPS cadence, with parameter sets repeated on those IDRs.
    static constexpr int LowLatencyH264KeyframeInterval = 30;

    virtual ~AgentMediaCodec() = default;

    [[nodiscard]] virtual AgentMediaCodecStatus status() const = 0;
    // RTCP PLI/FIR requests are edge-triggered. Implementations with a
    // persistent inter-frame encoder consume this request on the next
    // accepted input; stateless JPEG/software fallbacks may ignore it.
    virtual void requestKeyFrame() const {}
    [[nodiscard]] virtual std::optional<AgentMediaEncodedFrame> encode(const QImage &image,
                                                                       int jpegQuality) const = 0;
    [[nodiscard]] virtual AgentMediaEncodeResult encodeResult(const QImage &image,
                                                              int jpegQuality) const {
        return {encode(image, jpegQuality), false};
    }
    [[nodiscard]] virtual AgentMediaEncodeResult
    encodeWithMetadata(const QImage &image, int jpegQuality, std::uint64_t frameId,
                       std::uint64_t captureTimestampMicros) const {
        auto result = encodeResult(image, jpegQuality);
        if (result.frame) {
            result.frame->frameId = frameId;
            result.frame->captureTimestampMicros = captureTimestampMicros;
        }
        return result;
    }
    [[nodiscard]] virtual std::optional<QImage> decode(const AgentVideoFrame &frame) const = 0;
    [[nodiscard]] virtual AgentMediaDecodeResult decodeResult(const AgentVideoFrame &frame) const {
        return {decode(frame), false};
    }
};

[[nodiscard]] std::shared_ptr<const AgentMediaCodec>
createAgentMediaCodec(AgentMediaCodecPreferences preferences = {});

} // namespace remote::agent
