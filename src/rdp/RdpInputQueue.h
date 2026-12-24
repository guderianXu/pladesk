#pragma once

#include <QString>
#include <algorithm>
#include <deque>
#include <utility>

namespace remote {

enum class RdpInputKind { Focus, Key, Pointer, Resize, Clipboard };
struct RdpInputEvent {
    RdpInputKind kind = RdpInputKind::Key;
    int qtKey = 0;
    bool pressed = false;
    bool autoRepeat = false;
    bool bypassPasteGate = false;
    QString text;
    quint16 pointerFlags = 0;
    quint16 x = 0;
    quint16 y = 0;
    quint32 width = 0;
    quint32 height = 0;
    quint32 desktopScaleFactor = 100;
    quint64 attemptId = 0;
};

using RdpInputQueue = std::deque<RdpInputEvent>;

inline void appendRdpInput(RdpInputQueue &queue, RdpInputEvent event, quint16 moveFlag)
{
    // Never merge across a button, wheel, key or session boundary.
    if (event.kind == RdpInputKind::Pointer && event.pointerFlags == moveFlag && !queue.empty()) {
        auto &last = queue.back();
        if (last.kind == event.kind && last.pointerFlags == moveFlag
            && last.attemptId == event.attemptId && last.bypassPasteGate == event.bypassPasteGate) {
            last.x = event.x;
            last.y = event.y;
            return;
        }
    }
    queue.push_back(std::move(event));
}

// Called under the same mutex as the consumer's swap and ResetEvent.
// Only the empty-to-nonempty transition needs to signal the manual-reset event.
[[nodiscard]] inline bool queueRdpInput(RdpInputQueue &queue, RdpInputEvent event, quint16 moveFlag)
{
    const bool wake = queue.empty();
    const auto matches = [&event](const RdpInputEvent &other) {
        return other.kind == event.kind && other.attemptId == event.attemptId;
    };
    if (event.kind == RdpInputKind::Focus && std::any_of(queue.begin(), queue.end(), matches))
        return false;
    if (event.kind == RdpInputKind::Resize || event.kind == RdpInputKind::Clipboard)
        std::erase_if(queue, matches);
    appendRdpInput(queue, std::move(event), moveFlag);
    return wake;
}

} // namespace remote
