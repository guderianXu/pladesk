#include "render/MobilePointerGesture.h"

#include <cmath>

namespace remote::render {

QList<MobilePointerGesture::Action>
MobilePointerGesture::update(const QList<QPointF> &activeContacts)
{
    QList<Action> actions;

    if (m_mode == Mode::Idle) {
        if (activeContacts.isEmpty())
            return actions;
        if (activeContacts.size() == 1) {
            m_mode = Mode::Single;
            m_startPosition = activeContacts.constFirst();
            m_lastPosition = m_startPosition;
            actions.push_back({ActionType::Move, m_lastPosition, 0});
            return actions;
        }
        m_mode = Mode::Multi;
        m_lastCentroid = centroid(activeContacts);
        m_scrollRemainder = 0.0;
        m_multiGestureMoved = false;
        return actions;
    }

    if (m_mode == Mode::Single) {
        if (activeContacts.isEmpty()) {
            if (m_leftButtonDown) {
                actions.push_back({ActionType::LeftUp, m_lastPosition, 0});
            } else {
                actions.push_back({ActionType::LeftDown, m_lastPosition, 0});
                actions.push_back({ActionType::LeftUp, m_lastPosition, 0});
            }
            reset();
            return actions;
        }
        if (activeContacts.size() >= 2) {
            if (m_leftButtonDown)
                actions.push_back({ActionType::LeftUp, m_lastPosition, 0});
            m_leftButtonDown = false;
            m_mode = Mode::Multi;
            m_lastCentroid = centroid(activeContacts);
            m_scrollRemainder = 0.0;
            m_multiGestureMoved = false;
            return actions;
        }

        const QPointF currentPosition = activeContacts.constFirst();
        const QPointF distance = currentPosition - m_startPosition;
        if (!m_leftButtonDown
            && std::hypot(distance.x(), distance.y()) >= kDragThresholdPixels) {
            actions.push_back({ActionType::Move, m_startPosition, 0});
            actions.push_back({ActionType::LeftDown, m_startPosition, 0});
            m_leftButtonDown = true;
        }
        m_lastPosition = currentPosition;
        actions.push_back({ActionType::Move, currentPosition, 0});
        return actions;
    }

    // Once a gesture becomes multi-touch, wait for every finger to lift. This
    // prevents the last remaining contact from starting an accidental drag.
    if (activeContacts.isEmpty()) {
        if (!m_multiGestureMoved) {
            actions.push_back({ActionType::Move, m_lastCentroid, 0});
            actions.push_back({ActionType::RightDown, m_lastCentroid, 0});
            actions.push_back({ActionType::RightUp, m_lastCentroid, 0});
        }
        reset();
        return actions;
    }
    if (activeContacts.size() < 2)
        return actions;

    const QPointF currentCentroid = centroid(activeContacts);
    m_scrollRemainder += currentCentroid.y() - m_lastCentroid.y();
    m_lastCentroid = currentCentroid;

    const int steps = static_cast<int>(m_scrollRemainder / kScrollStepPixels);
    if (steps != 0) {
        m_scrollRemainder -= static_cast<qreal>(steps) * kScrollStepPixels;
        m_multiGestureMoved = true;
        // Follow the requested direct gesture mapping: moving both fingers
        // down sends a positive wheel step, and moving them up sends a
        // negative step. RemoteFrameItem translates that sign to the RDP
        // WHEEL_NEGATIVE flag.
        actions.push_back({ActionType::Wheel, currentCentroid, steps});
    }
    return actions;
}

QList<MobilePointerGesture::Action> MobilePointerGesture::cancel()
{
    QList<Action> actions;
    if (m_leftButtonDown)
        actions.push_back({ActionType::LeftUp, m_lastPosition, 0});
    reset();
    return actions;
}

QPointF MobilePointerGesture::centroid(const QList<QPointF> &contacts)
{
    QPointF sum;
    for (const QPointF &point : contacts)
        sum += point;
    return contacts.isEmpty() ? QPointF{} : sum / contacts.size();
}

void MobilePointerGesture::reset() noexcept
{
    m_mode = Mode::Idle;
    m_startPosition = {};
    m_lastPosition = {};
    m_lastCentroid = {};
    m_scrollRemainder = 0.0;
    m_leftButtonDown = false;
    m_multiGestureMoved = false;
}

} // namespace remote::render
