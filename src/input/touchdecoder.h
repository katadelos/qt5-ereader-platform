#pragma once

#include "touchtypes.h"

#include <QPoint>

struct input_event;

// Convert evdev events into complete Qt contact frames. An empty result
// means the packet is incomplete or the gesture belongs to a previous session.
class TouchDecoder {
public:
    void configure(const TouchCapabilities& capabilities, const TouchSnapshot& snapshot);
    void reset(const TouchSnapshot& snapshot = {});
    QVector<TouchContact> handleEvent(const input_event& event);

    void discardUntilRelease() {
        m_discardUntilRelease = true;
    }

private:
    void handleSingleTouchEvent(const input_event& event);
    void handleSlotEvent(const input_event& event);
    void handleTypeAEvent(const input_event& event);
    void finishTypeAContact();
    QVector<TouchContact> finishTypeAFrame();
    QVector<TouchContact> finishSlotFrame();

    TouchCapabilities m_capabilities;
    QVector<TouchContact> m_contacts;
    bool m_frameDirty = false;
    bool m_discardUntilRelease = false;
    bool m_touchKeyDown = false;
    int m_currentSlot = 0;
    QPoint m_lastPosition;

    struct TypeAState {
        TouchContact pending;
        QVector<TouchContact> contacts;
    } m_typeA;
};
