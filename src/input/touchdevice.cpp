#include "touchdevice.h"

#include "evdev.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <cerrno>
#include <fcntl.h>

namespace {
constexpr int DeviceNameSize = 256;
constexpr int MaximumSlots = 32;
constexpr int ZForceSensorWidth = 1200;
constexpr int ZForceSensorHeight = 1600;

bool detectProtocol(int descriptor, TouchCapabilities& capabilities) {
    // Kobo kernels can return zeroed limits for unsupported axes. Use the
    // capability bitmap to distinguish slots, snapshots and single touch.
    Evdev::AxisBits axes;
    Evdev::KeyBits keys;
    if (!axes.readCapabilities(descriptor, EV_ABS)) {
        return false;
    }
    capabilities.hasTouchKey =
        keys.readCapabilities(descriptor, EV_KEY) && keys.contains(BTN_TOUCH);
    if (!axes.contains(ABS_MT_POSITION_X) || !axes.contains(ABS_MT_POSITION_Y)) {
        capabilities.protocol = TouchProtocol::Single;
        return axes.contains(ABS_X) && axes.contains(ABS_Y) && capabilities.hasTouchKey;
    }
    if (!axes.contains(Evdev::Slot)) {
        capabilities.protocol = TouchProtocol::TypeA;
        return axes.contains(ABS_MT_TRACKING_ID);
    }

    input_absinfo slot = {};
    if (ioctl(descriptor, EVIOCGABS(Evdev::Slot), &slot) < 0 || slot.minimum != 0 ||
        slot.maximum < 0 || slot.maximum >= MaximumSlots) {
        return false;
    }
    capabilities.protocol = TouchProtocol::TypeB;
    capabilities.slotCount = slot.maximum + 1;
    return true;
}

TouchAxis readRange(int descriptor, unsigned axis) {
    input_absinfo info = {};
    if (ioctl(descriptor, EVIOCGABS(axis), &info) < 0) {
        return {};
    }
    return {info.minimum, info.maximum};
}

void applyZForceQuirks(TouchCapabilities& capabilities, const QSize& screenSize, bool swapXY) {
    capabilities.releaseAtLastPosition = capabilities.protocol == TouchProtocol::Single;
    // Netronix advertises sensor limits but sends rotated panel pixels in
    // customer-UI mode. Replace only the known broken range with raw axes.
    if (capabilities.x.minimum == 0 && capabilities.x.maximum == ZForceSensorWidth &&
        capabilities.y.minimum == 0 && capabilities.y.maximum == ZForceSensorHeight) {
        const QSize rawSize = swapXY ? screenSize.transposed() : screenSize;
        capabilities.x.maximum = rawSize.width() - 1;
        capabilities.y.maximum = rawSize.height() - 1;
    }
}

// EVIOCGMTSLOTS takes an axis code followed by one int per slot. The ioctl
// number encodes the length and is missing from some device SDK headers.
struct SlotValues {
    int axis;
    int values[MaximumSlots];

    bool read(const TouchDevice& device) {
        const int count = device.capabilities().slotCount;
        const auto request = _IOC(_IOC_READ, 'E', 0x0a, (count + 1) * sizeof(int));
        return ioctl(device.fd(), request, this) >= 0;
    }
};
}

QStringList TouchDevice::candidates() {
    const QDir inputDirectory(QStringLiteral("/sys/class/input"));
    QStringList preferred;
    QStringList remaining;
    for (const QString& event :
         inputDirectory.entryList({QStringLiteral("event*")}, QDir::Dirs, QDir::Name)) {
        const QString device = QStringLiteral("/dev/input/") + event;
        QFile nameFile(inputDirectory.filePath(event + QStringLiteral("/device/name")));
        const QString name = nameFile.open(QIODevice::ReadOnly)
                                 ? QString::fromLocal8Bit(nameFile.readAll()).trimmed().toLower()
                                 : QString();
        if (name.contains(QStringLiteral("cypress")) || name.contains(QStringLiteral("cyttsp")) ||
            name.contains(QStringLiteral("truetouch")) ||
            name.contains(QStringLiteral("elan touchscreen")) ||
            name.contains(QStringLiteral("zforce")) || name.contains(QStringLiteral("neonode"))) {
            preferred.append(device);
        } else {
            remaining.append(device);
        }
    }
    preferred.append(remaining);
    return preferred;
}

bool TouchDevice::open(const QString& device, const QSize& screenSize, bool swapXY) {
    if (device.isEmpty()) {
        return false;
    }

    FileDescriptor descriptor(
        ::open(device.toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    const int deviceFd = descriptor.get();
    TouchCapabilities capabilities;
    if (deviceFd < 0 || !detectProtocol(deviceFd, capabilities)) {
        return false;
    }

    const bool single = capabilities.protocol == TouchProtocol::Single;
    capabilities.x = readRange(deviceFd, single ? ABS_X : ABS_MT_POSITION_X);
    capabilities.y = readRange(deviceFd, single ? ABS_Y : ABS_MT_POSITION_Y);
    capabilities.pressure = readRange(deviceFd, single ? ABS_PRESSURE : Evdev::Pressure);
    if (!capabilities.x.hasRange() || !capabilities.y.hasRange()) {
        return false;
    }
    char name[DeviceNameSize] = {};
    if (ioctl(deviceFd, EVIOCGNAME(sizeof(name)), name) >= 0 &&
        QByteArray(name) == "zForce-ir-touch") {
        applyZForceQuirks(capabilities, screenSize, swapXY);
    }

    // Nickel keeps its wireless event loop alive while k2 owns the display.
    // Keep our taps out of its input queue; closing our fd releases the grab.
    if (ioctl(deviceFd, EVIOCGRAB, 1) < 0) {
        qWarning("ereader.touch: could not acquire exclusive touchscreen input");
        return false;
    }

    m_fd.reset(descriptor.release());
    m_capabilities = capabilities;
    m_slotStateReadable = true;
    return true;
}

bool TouchDevice::setGrabbed(bool grabbed) const {
    return ioctl(fd(), EVIOCGRAB, grabbed ? 1 : 0) == 0;
}

bool TouchDevice::readTouchKey(bool& pressed) const {
    Evdev::KeyBits keys;
    if (!m_capabilities.hasTouchKey || !keys.readPressedKeys(fd())) {
        return false;
    }
    pressed = keys.contains(BTN_TOUCH);
    return true;
}

bool TouchDevice::synchronize(TouchSnapshot& snapshot) {
    snapshot = {};
    switch (m_capabilities.protocol) {
    case TouchProtocol::Single:
        snapshot.contacts.resize(1);
        return synchronizeSingleTouch(snapshot);
    case TouchProtocol::TypeB:
        snapshot.contacts.resize(m_capabilities.slotCount);
        return synchronizeSlots(snapshot);
    case TouchProtocol::TypeA:
        // Type A reports complete frames. Only a held gesture needs tracking.
        return !m_capabilities.hasTouchKey || synchronizeTouchKey(snapshot);
    }
    return false;
}

bool TouchDevice::synchronizeTouchKey(TouchSnapshot& snapshot) const {
    if (!readTouchKey(snapshot.touchKeyDown)) {
        qWarning("ereader.touch: cannot read touchscreen contact state");
        return false;
    }
    snapshot.discardUntilRelease = snapshot.touchKeyDown;
    return true;
}

bool TouchDevice::synchronizeSingleTouch(TouchSnapshot& snapshot) const {
    input_absinfo xInfo = {};
    input_absinfo yInfo = {};
    bool pressed = false;
    if (ioctl(fd(), EVIOCGABS(ABS_X), &xInfo) < 0 || ioctl(fd(), EVIOCGABS(ABS_Y), &yInfo) < 0 ||
        !readTouchKey(pressed)) {
        qWarning("ereader.touch: could not synchronize absolute touchscreen state");
        return false;
    }
    TouchContact& contact = snapshot.contacts[0];
    contact.x = xInfo.value;
    contact.y = yInfo.value;
    input_absinfo pressure = {};
    if (m_capabilities.pressure.hasRange() &&
        ioctl(fd(), EVIOCGABS(ABS_PRESSURE), &pressure) == 0) {
        contact.pressure = pressure.value;
    }
    contact.trackingId = pressed ? 0 : -1;
    contact.state = pressed ? Qt::TouchPointStationary : Qt::TouchPointReleased;
    // A gesture already in progress belongs to the preceding screen/session.
    snapshot.discardUntilRelease = pressed;
    return true;
}

bool TouchDevice::synchronizeSlots(TouchSnapshot& snapshot) {
    input_absinfo slot = {};
    if (ioctl(fd(), EVIOCGABS(Evdev::Slot), &slot) < 0 || slot.value < 0 ||
        slot.value >= m_capabilities.slotCount) {
        qWarning("ereader.touch: could not synchronize the current touchscreen slot");
        return false;
    }
    snapshot.currentSlot = slot.value;
    if (!m_slotStateReadable) {
        return synchronizeTouchKey(snapshot);
    }

    SlotValues xPositions{ABS_MT_POSITION_X};
    SlotValues yPositions{ABS_MT_POSITION_Y};
    SlotValues pressures{Evdev::Pressure};
    SlotValues trackingIds{ABS_MT_TRACKING_ID};
    const bool haveX = xPositions.read(*this);
    if (!haveX && (errno == EINVAL || errno == ENOTTY)) {
        // Some slot devices only expose BTN_TOUCH for recovery. Coordinates
        // stay unknown until both real axis events arrive.
        m_slotStateReadable = false;
        qWarning("ereader.touch: kernel cannot query slots; waiting for observed coordinates");
        return synchronizeTouchKey(snapshot);
    }
    if (!haveX || !yPositions.read(*this) ||
        (m_capabilities.pressure.hasRange() && !pressures.read(*this)) ||
        !trackingIds.read(*this)) {
        qWarning("ereader.touch: could not read touchscreen slots (%d)", errno);
        return false;
    }

    for (int index = 0; index < snapshot.contacts.size(); ++index) {
        auto& contact = snapshot.contacts[index];
        contact.x = xPositions.values[index];
        contact.y = yPositions.values[index];
        contact.xKnown = true;
        contact.yKnown = true;
        contact.pressure = pressures.values[index];
        contact.trackingId = trackingIds.values[index];
        if (contact.active()) {
            contact.state = Qt::TouchPointStationary;
            snapshot.discardUntilRelease = true;
        }
    }
    return true;
}
