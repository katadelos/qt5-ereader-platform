#include "nickelsleepsession.h"

#include "evdevbuttons.h"
#include "evdevtouch.h"
#include "refreshscheduler.h"

#include <QDeadlineTimer>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <qpa/qwindowsysteminterface.h>

namespace {
constexpr int SessionTimeoutMs = 3000;
constexpr int ActivityIntervalMs = 1000;

bool isUserInput(const QEvent& event) {
    switch (event.type()) {
    case QEvent::MouseMove:
        return static_cast<const QMouseEvent&>(event).buttons() != Qt::NoButton;
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::KeyPress:
        return true;
    default:
        return false;
    }
}
}

NickelSleepSession::NickelSleepSession(
    RefreshScheduler* display, EvdevTouch* touch, EvdevButtons* buttons, QObject* parent)
    : QObject(parent), m_display(display), m_touch(touch), m_buttons(buttons) {
    subscribe();
    connect(&m_socket, &QLocalSocket::readyRead, this, &NickelSleepSession::readEvents);
    connect(&m_socket, &QLocalSocket::disconnected, this, [] {
        qFatal("ereader: the stock sleep session ended");
    });
    qGuiApp->installEventFilter(this);
    readEvents();
}

NickelSleepSession::~NickelSleepSession() {
    m_socket.disconnect(this);
}

void NickelSleepSession::subscribe() {
    m_socket.connectToServer(QStringLiteral("/var/run/k2-nickel.sock"));
    if (!m_socket.waitForConnected(SessionTimeoutMs)) {
        qFatal("ereader: could not connect to the stock sleep session");
    }
    m_socket.write("{\"command\":\"watch_sleep\"}\n");
    m_socket.flush();
    const QDeadlineTimer deadline(SessionTimeoutMs);
    while (!m_socket.canReadLine()) {
        const auto remaining = deadline.remainingTime();
        if (remaining <= 0 || !m_socket.waitForReadyRead(static_cast<int>(remaining))) {
            qFatal("ereader: no reply from the stock sleep session");
        }
    }
    const auto reply = QJsonDocument::fromJson(m_socket.readLine()).object();
    if (!reply.value(QStringLiteral("active")).toBool()) {
        qFatal("ereader: the stock sleep session was not accepted");
    }
}

void NickelSleepSession::readEvents() {
    while (m_socket.canReadLine()) {
        const auto message = QJsonDocument::fromJson(m_socket.readLine()).object();
        const auto event = message.value(QStringLiteral("event")).toString();
        if (event == QStringLiteral("sleep")) {
            suspend();
        } else if (event == QStringLiteral("wake")) {
            resume();
        }
    }
}

void NickelSleepSession::suspend() {
    m_sleeping = true;
    m_buttons->setSuspended(true);
    if (!m_touch->setSuspended(true) || !m_display->setSuspended(true)) {
        qFatal("ereader: could not release the display for sleep");
    }
    QWindowSystemInterface::handleApplicationStateChanged(Qt::ApplicationSuspended);
    m_socket.write("{\"command\":\"sleeping\"}\n");
    m_socket.flush();
}

void NickelSleepSession::resume() {
    if (!m_touch->setSuspended(false) || !m_display->setSuspended(false)) {
        qFatal("ereader: could not reclaim the display after sleep");
    }
    m_buttons->setSuspended(false);
    m_sleeping = false;
    m_lastActivity.invalidate();
    QWindowSystemInterface::handleApplicationStateChanged(Qt::ApplicationActive);
}

bool NickelSleepSession::eventFilter(QObject* /*watched*/, QEvent* event) {
    if (!isUserInput(*event)) {
        return false;
    }
    if (m_sleeping) {
        return true;
    }
    if (!event->spontaneous()) {
        return false;
    }
    // Only user input resets the native idle timer. Rendering, network work
    // and an open window do not count as activity.
    if (!m_lastActivity.isValid() || m_lastActivity.elapsed() >= ActivityIntervalMs) {
        m_socket.write("{\"command\":\"activity\"}\n");
        m_socket.flush();
        m_lastActivity.start();
    }
    return false;
}
