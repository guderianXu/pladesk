#pragma once

#include <QList>
#include <QPointF>

namespace remote::render {

// Converts a stream of active touch contacts into a small, platform-neutral
// set of remote pointer actions. A short one-finger gesture clicks; movement
// crosses a small threshold before starting a primary-button drag. A
// two-finger drag scrolls and a stationary two-finger tap performs a secondary
// click without first sending an accidental primary click.
class MobilePointerGesture final {
public:
    enum class ActionType {
        Move,
        LeftDown,
        LeftUp,
        RightDown,
        RightUp,
        Wheel,
    };

    struct Action {
        ActionType type = ActionType::Move;
        QPointF position;
        int wheelSteps = 0;
    };

    [[nodiscard]] QList<Action> update(const QList<QPointF> &activeContacts);
    [[nodiscard]] QList<Action> cancel();
    [[nodiscard]] bool active() const noexcept { return m_mode != Mode::Idle; }

private:
    enum class Mode {
        Idle,
        Single,
        Multi,
    };

    [[nodiscard]] static QPointF centroid(const QList<QPointF> &contacts);
    void reset() noexcept;

    static constexpr qreal kScrollStepPixels = 22.0;
    static constexpr qreal kDragThresholdPixels = 7.0;

    Mode m_mode = Mode::Idle;
    QPointF m_startPosition;
    QPointF m_lastPosition;
    QPointF m_lastCentroid;
    qreal m_scrollRemainder = 0.0;
    bool m_leftButtonDown = false;
    bool m_multiGestureMoved = false;
};

} // namespace remote::render
