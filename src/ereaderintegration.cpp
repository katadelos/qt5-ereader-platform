#include "ereaderintegration.h"

#include "ereaderscreen.h"
#include "evdevbuttons.h"
#include "evdevtouch.h"
#include "nickelsleepsession.h"

#include <QtEventDispatcherSupport/private/qgenericunixeventdispatcher_p.h>
#include <QtFbSupport/private/qfbbackingstore_p.h>
#include <QtFbSupport/private/qfbwindow_p.h>
#include <QtFontDatabaseSupport/private/qgenericunixfontdatabase_p.h>
#include <QtServiceSupport/private/qgenericunixservices_p.h>
#include <qpa/qplatforminputcontext.h>
#include <qpa/qplatforminputcontextfactory_p.h>
#include <qpa/qwindowsysteminterface.h>

EreaderIntegration::EreaderIntegration(const PlatformOptions& options)
    : m_touchOptions(options.touch), m_primaryScreen(new EreaderScreen(options)),
      m_fontDb(new QGenericUnixFontDatabase), m_services(new QGenericUnixServices) {}

EreaderIntegration::~EreaderIntegration() {
    if (m_screenRegistered) {
        // Qt deletes both QScreen and QPlatformScreen in handleScreenRemoved.
        // Relinquish ownership so QScopedPointer does not free the screen twice.
        QWindowSystemInterface::handleScreenRemoved(m_primaryScreen.take());
    }
}

RefreshScheduler* EreaderIntegration::display() const {
    return m_primaryScreen.isNull() ? nullptr : m_primaryScreen->display();
}

void EreaderIntegration::initialize() {
    if (m_primaryScreen->initialize()) {
        QWindowSystemInterface::handleScreenAdded(m_primaryScreen.data());
        m_screenRegistered = true;
        initializeInput();
    } else {
        qWarning("ereader: failed to initialize framebuffer screen");
    }
    m_inputContext.reset(QPlatformInputContextFactory::create());
}

void EreaderIntegration::initializeInput() {
    auto* scheduler = display();
    const auto& state = scheduler->framebufferState();
    auto* touch = new EvdevTouch(m_touchOptions, state, this);
    auto* buttons = new EvdevButtons(state, this);

    QObject::connect(
        scheduler, &RefreshScheduler::framebufferChanged, touch, &EvdevTouch::setScreenState);
    QObject::connect(
        scheduler, &RefreshScheduler::framebufferChanged, buttons, &EvdevButtons::setScreenState);
    QObject::connect(
        touch, &EvdevTouch::aboutToReadTouch, scheduler, &RefreshScheduler::synchronizeFramebuffer);
    QObject::connect(
        buttons,
        &EvdevButtons::aboutToReadButtons,
        scheduler,
        &RefreshScheduler::synchronizeFramebuffer);
    QObject::connect(
        touch, &EvdevTouch::touchActiveChanged, scheduler, &RefreshScheduler::setInteractiveMode);

    if (qgetenv("K2_STOCK_DISPLAY") == "nickel" && qgetenv("K2_ALLOW_SLEEP") == "1") {
        new NickelSleepSession(scheduler, touch, buttons, this);
    }
}

bool EreaderIntegration::hasCapability(QPlatformIntegration::Capability cap) const {
    switch (cap) {
    case ThreadedPixmaps:
    case WindowManagement:
        return false;
    default:
        return QPlatformIntegration::hasCapability(cap);
    }
}

QPlatformWindow* EreaderIntegration::createPlatformWindow(QWindow* window) const {
    return new QFbWindow(window);
}

QPlatformBackingStore* EreaderIntegration::createPlatformBackingStore(QWindow* window) const {
    return new QFbBackingStore(window);
}

QAbstractEventDispatcher* EreaderIntegration::createEventDispatcher() const {
    return createUnixEventDispatcher();
}

QPlatformFontDatabase* EreaderIntegration::fontDatabase() const {
    return m_fontDb.data();
}

QPlatformServices* EreaderIntegration::services() const {
    return m_services.data();
}

QPlatformNativeInterface* EreaderIntegration::nativeInterface() const {
    return const_cast<EreaderIntegration*>(this);
}
