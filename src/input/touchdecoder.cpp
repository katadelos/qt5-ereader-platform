#include "touchdecoder.h"

#include "evdev.h"

#include <algorithm>
#include <utility>

namespace {
QVector<TouchContact>::iterator findContact(QVector<TouchContact>& contacts, int trackingId) {
    return std::find_if(
        contacts.begin(), contacts.end(), [trackingId](const TouchContact& contact) {
            return contact.trackingId == trackingId;
        });
}

// A position can arrive in the same packet as a press or a release. Preserve
// that transition until the complete frame is delivered.
void markMoved(TouchContact& contact) {
    if (contact.state == Qt::TouchPointStationary) {
        contact.state = Qt::TouchPointMoved;
    }
}
}

void TouchDecoder::configure(const TouchCapabilities& capabilities, const TouchSnapshot& snapshot) {
    m_capabilities = capabilities;
    reset(snapshot);
}

void TouchDecoder::reset(const TouchSnapshot& snapshot) {
    m_contacts = snapshot.contacts;
    if (m_capabilities.protocol != TouchProtocol::TypeA) {
        m_contacts.resize(m_capabilities.slotCount);
    }
    m_currentSlot = snapshot.currentSlot;
    m_touchKeyDown = snapshot.touchKeyDown;
    m_discardUntilRelease = snapshot.discardUntilRelease;
    m_frameDirty = false;
    m_typeA = {};
    if (m_capabilities.protocol == TouchProtocol::Single) {
        m_lastPosition = QPoint(m_contacts[0].x, m_contacts[0].y);
    }
}

QVector<TouchContact> TouchDecoder::handleEvent(const input_event& event) {
    if (event.type == EV_SYN && event.code == SYN_REPORT) {
        const auto frame = m_capabilities.protocol == TouchProtocol::TypeA ? finishTypeAFrame()
                                                                           : finishSlotFrame();
        if (m_discardUntilRelease) {
            m_discardUntilRelease =
                m_touchKeyDown || std::any_of(
                                      m_contacts.cbegin(),
                                      m_contacts.cend(),
                                      [](const TouchContact& contact) { return contact.active(); });
            return {};
        }
        return frame;
    }

    switch (m_capabilities.protocol) {
    case TouchProtocol::Single:
        handleSingleTouchEvent(event);
        break;
    case TouchProtocol::TypeA:
        handleTypeAEvent(event);
        break;
    case TouchProtocol::TypeB:
        handleSlotEvent(event);
        break;
    }
    return {};
}

void TouchDecoder::handleSingleTouchEvent(const input_event& event) {
    TouchContact& contact = m_contacts[0];
    if (event.type == EV_KEY && event.code == BTN_TOUCH) {
        contact.trackingId = 0;
        contact.state = event.value != 0 ? Qt::TouchPointPressed : Qt::TouchPointReleased;
        m_frameDirty = true;
        return;
    }
    if (event.type != EV_ABS) {
        return;
    }
    switch (event.code) {
    case ABS_X:
        contact.x = event.value;
        break;
    case ABS_Y:
        contact.y = event.value;
        break;
    case ABS_PRESSURE:
        contact.pressure = event.value;
        break;
    default:
        return;
    }
    markMoved(contact);
    m_frameDirty |= contact.active();
}

void TouchDecoder::handleSlotEvent(const input_event& event) {
    if (event.type == EV_KEY && event.code == BTN_TOUCH) {
        m_touchKeyDown = event.value != 0;
        // Some streams only report the final release through BTN_TOUCH.
        if (!m_touchKeyDown) {
            for (auto& contact : m_contacts) {
                if (contact.active()) {
                    contact.state = Qt::TouchPointReleased;
                    m_frameDirty = true;
                }
            }
        }
        return;
    }
    if (event.type != EV_ABS) {
        return;
    }
    if (event.code == Evdev::Slot) {
        m_currentSlot = event.value >= 0 && event.value < m_contacts.size() ? event.value : -1;
        return;
    }
    if (m_currentSlot < 0) {
        return;
    }

    TouchContact& contact = m_contacts[m_currentSlot];
    switch (event.code) {
    case ABS_MT_TRACKING_ID:
        if (event.value < 0) {
            contact.state = Qt::TouchPointReleased;
        } else if (event.value == contact.trackingId) {
            // Elipsa 2E repeats identifiers for unchanged contacts.
            return;
        } else {
            contact.trackingId = event.value;
            contact.state = Qt::TouchPointPressed;
        }
        break;
    case ABS_MT_POSITION_X:
        contact.x = event.value;
        contact.xKnown = true;
        markMoved(contact);
        break;
    case ABS_MT_POSITION_Y:
        contact.y = event.value;
        contact.yKnown = true;
        markMoved(contact);
        break;
    case Evdev::Pressure:
        contact.pressure = event.value;
        break;
    default:
        return;
    }
    m_frameDirty |= contact.active();
}

QVector<TouchContact> TouchDecoder::finishSlotFrame() {
    if (!m_frameDirty) {
        return {};
    }
    m_frameDirty = false;
    QVector<TouchContact> frame;
    for (auto& contact : m_contacts) {
        if (!contact.active()) {
            continue;
        }
        const bool released = contact.state == Qt::TouchPointReleased;
        // Type B axes persist between contacts. Wait for both after a lost
        // frame if the kernel could not report the initial slot position.
        if (m_capabilities.protocol != TouchProtocol::TypeB || (contact.xKnown && contact.yKnown)) {
            frame.append(contact);
            if (!released) {
                contact.state = Qt::TouchPointStationary;
            }
        }
        if (released) {
            contact.trackingId = -1;
        }
    }
    if (m_capabilities.releaseAtLastPosition && !frame.isEmpty()) {
        // zForce sends unrotated coordinates on up. Correct the delivered
        // release while keeping the raw axes intact for the next contact.
        auto& point = frame.first();
        if (point.state == Qt::TouchPointReleased) {
            point.x = m_lastPosition.x();
            point.y = m_lastPosition.y();
        } else {
            m_lastPosition = QPoint(point.x, point.y);
        }
    }
    return frame;
}

void TouchDecoder::handleTypeAEvent(const input_event& event) {
    if (event.type == EV_SYN && event.code == SYN_MT_REPORT) {
        finishTypeAContact();
    } else if (event.type == EV_KEY && event.code == BTN_TOUCH) {
        m_touchKeyDown = event.value != 0;
        if (!m_touchKeyDown) {
            m_typeA = {};
        }
    } else if (event.type == EV_ABS) {
        switch (event.code) {
        case ABS_MT_TRACKING_ID:
            m_typeA.pending.trackingId = event.value;
            break;
        case ABS_MT_POSITION_X:
            m_typeA.pending.x = event.value;
            break;
        case ABS_MT_POSITION_Y:
            m_typeA.pending.y = event.value;
            break;
        case Evdev::Pressure:
            m_typeA.pending.pressure = event.value;
            break;
        default:
            break;
        }
    }
}

void TouchDecoder::finishTypeAContact() {
    const auto contact = std::exchange(m_typeA.pending, TouchContact{});
    if (!contact.active()) {
        return;
    }
    auto* existing = findContact(m_typeA.contacts, contact.trackingId);
    if (existing == m_typeA.contacts.end()) {
        m_typeA.contacts.append(contact);
    } else {
        *existing = contact;
    }
}

QVector<TouchContact> TouchDecoder::finishTypeAFrame() {
    // Type A reports complete snapshots. Match by tracking ID regardless
    // of packet order. Unmatched previous contacts are the releases.
    finishTypeAContact();
    auto previous = std::move(m_contacts);
    m_contacts = std::move(m_typeA.contacts);
    for (auto& contact : m_contacts) {
        auto* old = findContact(previous, contact.trackingId);
        if (old == previous.end()) {
            contact.state = Qt::TouchPointPressed;
            continue;
        }
        const bool unchanged =
            old->x == contact.x && old->y == contact.y && old->pressure == contact.pressure;
        contact.state = unchanged ? Qt::TouchPointStationary : Qt::TouchPointMoved;
        previous.erase(old);
    }
    for (auto& released : previous) {
        released.state = Qt::TouchPointReleased;
    }
    return m_contacts + previous;
}
