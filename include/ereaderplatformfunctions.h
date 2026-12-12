#ifndef EREADERPLATFORMFUNCTIONS_H
#define EREADERPLATFORMFUNCTIONS_H

#include <QtCore/QByteArray>
#include <QtGui/QGuiApplication>

// GUI-thread API. Rectangles are framebuffer pixels in the current orientation.
class EreaderPlatformFunctions {
public:
    using PaletteAction = void (*)(int);
    using InteractiveAction = void (*)(bool);
    using TypingAction = void (*)(bool);
    using InvertedAction = void (*)(bool);
    using HardwareInversionCapability = bool (*)();
    using RotationAction = bool (*)(int);
    using QualityRefreshAction = void (*)(int, int, int, int);
    using TransitionRefreshAction = void (*)(bool);
    using FullRefreshAction = void (*)();
    using WaitForRefreshAction = bool (*)();

    static QByteArray keyboardFeedbackDelayIdentifier() {
        return QByteArrayLiteral("keyboardFeedbackDelay");
    }

    static int keyboardFeedbackDelay() {
        using Function = int (*)();
        const auto function = resolve<Function>(keyboardFeedbackDelayIdentifier());
        return (function != nullptr) ? function() : 0;
    }

    static QByteArray keyboardRegionReadyIdentifier() {
        return QByteArrayLiteral("keyboardRegionReady");
    }

    static bool keyboardRegionReady(int left, int top, int width, int height, quint64 frame) {
        using Function = bool (*)(int, int, int, int, quint64);
        const auto function = resolve<Function>(keyboardRegionReadyIdentifier());
        return function != nullptr && function(left, top, width, height, frame);
    }

    static QByteArray keyboardFrameIdentifier() {
        return QByteArrayLiteral("keyboardFrame");
    }

    static quint64 keyboardFrame() {
        using Function = quint64 (*)();
        const auto function = resolve<Function>(keyboardFrameIdentifier());
        return (function != nullptr) ? function() : 0;
    }

    static QByteArray setKeyboardRegionsIdentifier() {
        return QByteArrayLiteral("setKeyboardRegions");
    }

    static void setKeyboardRegions(const int* rectangles, int count) {
        using Function = void (*)(const int*, int);
        if (const auto function = resolve<Function>(setKeyboardRegionsIdentifier())) {
            function(rectangles, count);
        }
    }

    static QByteArray setPaletteLevelsIdentifier() {
        return QByteArrayLiteral("setPaletteLevels");
    }

    static void setPaletteLevels(int levels) {
        if (const auto function = resolve<PaletteAction>(setPaletteLevelsIdentifier())) {
            function(levels);
        }
    }

    static QByteArray setInteractiveModeIdentifier() {
        return QByteArrayLiteral("setInteractiveMode");
    }

    static void setInteractiveMode(bool active) {
        if (const auto function = resolve<InteractiveAction>(setInteractiveModeIdentifier())) {
            function(active);
        }
    }

    static QByteArray setTypingModeIdentifier() {
        return QByteArrayLiteral("setTypingMode");
    }

    static void setTypingMode(bool active) {
        if (const auto function = resolve<TypingAction>(setTypingModeIdentifier())) {
            function(active);
        }
    }

    static QByteArray canHardwareInvertIdentifier() {
        return QByteArrayLiteral("canHardwareInvert");
    }

    static bool canHardwareInvert() {
        const auto function = resolve<HardwareInversionCapability>(canHardwareInvertIdentifier());
        return (function != nullptr) && function();
    }

    static QByteArray setInvertedIdentifier() {
        return QByteArrayLiteral("setInverted");
    }

    static void setInverted(bool enabled) {
        if (const auto function = resolve<InvertedAction>(setInvertedIdentifier())) {
            function(enabled);
        }
    }

    static QByteArray setRotationIdentifier() {
        return QByteArrayLiteral("setRotation");
    }

    // Clockwise degrees from clockwise landscape: 0, 90, 180 or 270.
    // Upright portrait is 270. Invalid values return false.
    static bool setRotation(int degrees) {
        const auto function = resolve<RotationAction>(setRotationIdentifier());
        return function != nullptr && function(degrees);
    }

    static QByteArray requestQualityRefreshIdentifier() {
        return QByteArrayLiteral("requestQualityRefresh");
    }

    static void requestQualityRefresh(int left, int top, int width, int height) {
        if (const auto function =
                resolve<QualityRefreshAction>(requestQualityRefreshIdentifier())) {
            function(left, top, width, height);
        }
    }

    static QByteArray requestTransitionRefreshIdentifier() {
        return QByteArrayLiteral("requestTransitionRefresh");
    }

    static void requestTransitionRefresh(bool inverted) {
        if (const auto function =
                resolve<TransitionRefreshAction>(requestTransitionRefreshIdentifier())) {
            function(inverted);
        }
    }

    static QByteArray requestFullRefreshIdentifier() {
        return QByteArrayLiteral("requestFullRefresh");
    }

    static void requestFullRefresh() {
        if (const auto function = resolve<FullRefreshAction>(requestFullRefreshIdentifier())) {
            function();
        }
    }

    static QByteArray waitForRefreshIdentifier() {
        return QByteArrayLiteral("waitForRefresh");
    }

    // Wait for submitted updates and finish an in-flight clear. Queued Qt paints are not flushed.
    static bool waitForRefresh() {
        const auto function = resolve<WaitForRefreshAction>(waitForRefreshIdentifier());
        return function != nullptr && function();
    }

private:
    template <typename Function> static Function resolve(const QByteArray& identifier) {
        return reinterpret_cast<Function>(QGuiApplication::platformFunction(identifier));
    }
};

#endif // EREADERPLATFORMFUNCTIONS_H
