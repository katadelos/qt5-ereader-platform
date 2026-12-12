#include "evdevbuttons.h"

#include "evdev.h"

#include <QDir>
#include <QGuiApplication>
#include <QSocketNotifier>
#include <QVariant>
#include <QWindow>
#include <fcntl.h>
#include <qpa/qwindowsysteminterface.h>

namespace {
// KOReader's Kobo mapping: top and bottom with the Forma buttons on the right.
constexpr unsigned PageBack = 193;
constexpr unsigned PageForward = 194;
}

EvdevButtons::EvdevButtons(const FBInkState& state, QObject* parent) : QObject(parent) {
    setScreenState(state);
    const QDir inputDirectory(QStringLiteral("/dev/input"));
    for (const QString& name :
         inputDirectory.entryList({QStringLiteral("event*")}, QDir::System, QDir::Name)) {
        const QString path = inputDirectory.filePath(name);
        if (openDevice(path)) {
            qDebug("ereader.buttons: using %s", qPrintable(path));
            m_notifier = new QSocketNotifier(m_fd.get(), QSocketNotifier::Read, this);
            connect(m_notifier, &QSocketNotifier::activated, this, [this](int) { readEvents(); });
            return;
        }
    }
}

EvdevButtons::~EvdevButtons() {
    delete m_notifier;
}

bool EvdevButtons::openDevice(const QString& path) {
    FileDescriptor descriptor(
        open(path.toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    const int deviceFd = descriptor.get();
    if (deviceFd < 0) {
        return false;
    }

    Evdev::KeyBits keys;
    if (!keys.readCapabilities(deviceFd, EV_KEY) || !keys.contains(PageBack) ||
        !keys.contains(PageForward) || keys.contains(KEY_A)) {
        return false;
    }

    // gpio-keys also carries power, cover and rotation events. Nickel's bridge
    // suppresses its key handling while we own the display; do not grab this
    // entire device and deprive its power/orientation services of those events.
    m_fd.reset(descriptor.release());
    return true;
}

void EvdevButtons::setScreenState(const FBInkState& state) {
    m_rotation = state.rotation_map[state.current_rota & 3];
}

void EvdevButtons::readEvents() {
    emit aboutToReadButtons();
    Evdev::EventBatch events;
    const int count = Evdev::readEvents(m_fd.get(), events);
    if (count < 0) {
        m_notifier->setEnabled(false);
        m_fd.reset();
        qWarning("ereader.buttons: input device disconnected or unreadable");
        return;
    }
    for (int index = 0; index < count; ++index) {
        handleEvent(events[index]);
    }
}

void EvdevButtons::setSuspended(bool suspended) {
    if (m_fd.get() < 0) {
        return;
    }
    m_notifier->setEnabled(!suspended);
    Evdev::discardEvents(m_fd.get());
    m_discardUntilReport = false;
}

void EvdevButtons::handleEvent(const input_event& event) {
    if (event.type == EV_SYN && event.code == Evdev::Dropped) {
        m_discardUntilReport = true;
        return;
    }
    if (m_discardUntilReport) {
        if (event.type == EV_SYN && event.code == SYN_REPORT) {
            m_discardUntilReport = false;
        }
        return;
    }
    // One page per physical press. The firmware's 80 ms repeat would queue
    // several e-ink page turns before the user could see or stop them.
    if (event.type != EV_KEY || event.value != 1 ||
        (event.code != PageBack && event.code != PageForward)) {
        return;
    }

    QWindow* window = QGuiApplication::focusWindow();
    if ((window == nullptr) || !window->isVisible()) {
        return;
    }

    // A QML app may rotate its content independently of the framebuffer.
    // Clockwise content rotation means counter-clockwise physical rotation.
    const int contentRotation = window->property("ereaderContentRotation").toInt() / 90;
    const int rotation = (m_rotation - contentRotation + 4) & 3;
    bool forward = event.code == PageForward;
    // Match KOReader: lower/right button advances in every orientation.
    if (rotation == 1 || rotation == 2) {
        forward = !forward;
    }
    const int key = forward ? Qt::Key_PageDown : Qt::Key_PageUp;
    QWindowSystemInterface::handleExtendedKeyEvent(
        window, QEvent::KeyPress, key, Qt::NoModifier, event.code, 0, 0);
    QWindowSystemInterface::handleExtendedKeyEvent(
        window, QEvent::KeyRelease, key, Qt::NoModifier, event.code, 0, 0);
}
