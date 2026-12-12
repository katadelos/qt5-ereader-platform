#ifndef EREADERINTEGRATION_H
#define EREADERINTEGRATION_H

#include "platformarguments.h"

#include <QScopedPointer>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformnativeinterface.h>

class EreaderScreen;
class RefreshScheduler;

class EreaderIntegration : public QPlatformIntegration, public QPlatformNativeInterface {
public:
    explicit EreaderIntegration(const PlatformOptions& options);
    ~EreaderIntegration() override;

    void initialize() override;
    bool hasCapability(QPlatformIntegration::Capability cap) const override;

    QPlatformWindow* createPlatformWindow(QWindow* window) const override;
    QPlatformBackingStore* createPlatformBackingStore(QWindow* window) const override;
    QAbstractEventDispatcher* createEventDispatcher() const override;

    QPlatformFontDatabase* fontDatabase() const override;
    QPlatformServices* services() const override;

    QPlatformInputContext* inputContext() const override {
        return m_inputContext.data();
    }

    QPlatformNativeInterface* nativeInterface() const override;
    QFunctionPointer platformFunction(const QByteArray& function) const override;

    RefreshScheduler* display() const;

private:
    void initializeInput();
    TouchOptions m_touchOptions;
    QScopedPointer<EreaderScreen> m_primaryScreen;
    bool m_screenRegistered = false;
    QScopedPointer<QPlatformInputContext> m_inputContext;
    QScopedPointer<QPlatformFontDatabase> m_fontDb;
    QScopedPointer<QPlatformServices> m_services;
};

#endif // EREADERINTEGRATION_H
