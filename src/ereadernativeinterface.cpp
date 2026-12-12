#include "ereaderintegration.h"
#include "ereaderplatform.h"
#include "ereaderplatformfunctions.h"
#include "refreshscheduler.h"

namespace {
RefreshScheduler* activeDisplay() {
    auto* integration =
        dynamic_cast<EreaderIntegration*>(QGuiApplication::platformNativeInterface());
    return integration != nullptr ? integration->display() : nullptr;
}
}

QFunctionPointer EreaderIntegration::platformFunction(const QByteArray& function) const {
    // Qt clients and libraries loading the C symbols use the same entry points.
    using Api = EreaderPlatformFunctions;

    struct Entry {
        QByteArray name;
        QFunctionPointer address;
    };

    static const Entry functions[] = {
        {Api::setPaletteLevelsIdentifier(), QFunctionPointer(ereader_set_palette_levels)},
        {Api::setInteractiveModeIdentifier(), QFunctionPointer(ereader_set_interactive_mode)},
        {Api::setTypingModeIdentifier(), QFunctionPointer(ereader_set_typing_mode)},
        {Api::setInvertedIdentifier(), QFunctionPointer(ereader_set_inverted)},
        {Api::canHardwareInvertIdentifier(), QFunctionPointer(ereader_can_hw_invert)},
        {Api::setRotationIdentifier(), QFunctionPointer(ereader_set_rotation)},
        {Api::requestQualityRefreshIdentifier(), QFunctionPointer(ereader_request_quality_refresh)},
        {Api::requestTransitionRefreshIdentifier(),
         QFunctionPointer(ereader_request_transition_refresh)},
        {Api::requestFullRefreshIdentifier(), QFunctionPointer(ereader_request_full_refresh)},
        {Api::waitForRefreshIdentifier(), QFunctionPointer(ereader_wait_for_refresh)},
        {Api::setKeyboardRegionsIdentifier(), QFunctionPointer(ereader_set_keyboard_regions)},
        {Api::keyboardFrameIdentifier(), QFunctionPointer(ereader_keyboard_frame)},
        {Api::keyboardRegionReadyIdentifier(), QFunctionPointer(ereader_keyboard_region_ready)},
        {Api::keyboardFeedbackDelayIdentifier(), QFunctionPointer(ereader_keyboard_feedback_delay)},
    };
    for (const auto& entry : functions) {
        if (entry.name == function) {
            return entry.address;
        }
    }
    return nullptr;
}

void ereader_set_palette_levels(int levels) {
    if (auto* display = activeDisplay()) {
        display->setPaletteLevels(levels);
    }
}

void ereader_set_interactive_mode(bool active) {
    if (auto* display = activeDisplay()) {
        display->setInteractiveMode(active);
    }
}

void ereader_set_typing_mode(bool active) {
    if (auto* display = activeDisplay()) {
        display->setTypingMode(active);
    }
}

void ereader_set_inverted(bool enabled) {
    if (auto* display = activeDisplay()) {
        display->setInverted(enabled);
    }
}

bool ereader_can_hw_invert() {
    const auto* display = activeDisplay();
    return display != nullptr && display->canHardwareInvert();
}

bool ereader_set_rotation(int degrees) {
    auto* display = activeDisplay();
    return display != nullptr && display->setRotation(degrees);
}

void ereader_request_quality_refresh(int left, int top, int width, int height) {
    if (auto* display = activeDisplay()) {
        display->requestQualityRefresh(QRect(left, top, width, height));
    }
}

void ereader_request_full_refresh() {
    if (auto* display = activeDisplay()) {
        display->requestFullRefresh();
    }
}

void ereader_request_transition_refresh(bool inverted) {
    if (auto* display = activeDisplay()) {
        display->requestTransitionRefresh(inverted);
    }
}

bool ereader_wait_for_refresh() {
    auto* display = activeDisplay();
    return display != nullptr && display->waitForRefresh();
}

void ereader_set_keyboard_regions(const int* rectangles, int count) {
    auto* display = activeDisplay();
    if (display == nullptr) {
        return;
    }
    if (count < 0 || (count > 0 && rectangles == nullptr)) {
        qWarning("ereader: invalid keyboard region array");
        return;
    }
    QVector<QRect> regions;
    regions.reserve(count);
    for (int index = 0; index < count; ++index) {
        const int* rect = rectangles + qsizetype(index) * 4;
        regions.append(QRect(rect[0], rect[1], rect[2], rect[3]));
    }
    display->setKeyboardRegions(regions);
}

quint64 ereader_keyboard_frame() {
    const auto* display = activeDisplay();
    return display != nullptr ? display->keyboardFrame() : 0;
}

bool ereader_keyboard_region_ready(int left, int top, int width, int height, quint64 frame) {
    const auto* display = activeDisplay();
    return display != nullptr &&
           display->keyboardRegionReady(QRect(left, top, width, height), frame);
}

int ereader_keyboard_feedback_delay() {
    const auto* display = activeDisplay();
    return display != nullptr ? display->keyboardFeedbackDelay() : 0;
}
