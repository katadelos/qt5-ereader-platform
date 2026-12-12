#pragma once

#include <QVector>
#include <Qt>

enum class TouchProtocol : quint8 {
    Single,
    TypeA,
    TypeB
};

struct TouchAxis {
    int minimum = 0;
    int maximum = 0;

    bool hasRange() const {
        return maximum > minimum;
    }

    qreal normalized(int value) const {
        return (value - minimum) / qreal(maximum - minimum);
    }
};

struct TouchCapabilities {
    TouchProtocol protocol = TouchProtocol::Single;
    int slotCount = 1;
    TouchAxis x;
    TouchAxis y;
    TouchAxis pressure;
    bool hasTouchKey = false;
    bool releaseAtLastPosition = false;
};

struct TouchContact {
    int trackingId = -1;
    int x = 0;
    int y = 0;
    int pressure = 0;
    Qt::TouchPointState state = Qt::TouchPointReleased;
    bool xKnown = false;
    bool yKnown = false;

    // Retain the tracking ID through the frame that delivers its release.
    bool active() const {
        return trackingId >= 0;
    }
};

struct TouchSnapshot {
    QVector<TouchContact> contacts;
    int currentSlot = 0;
    bool touchKeyDown = false;
    bool discardUntilRelease = false;
};
