#include "refreshpolicy.h"

namespace {
constexpr int GrayscaleDepth = 8;
constexpr int LegacyKeyboardFeedbackDelayMs = 120;
}

RefreshPolicy RefreshPolicy::forDevice(const FBInkState& state) {
    RefreshPolicy policy;
    const bool kobo = fbink_target() == FBINK_TARGET_KOBO;
    policy.adaptiveCleaning =
        kobo && state.device_id == DEVICE_KOBO_MINI && state.bpp == GrayscaleDepth;
    policy.clearScene = kobo && state.device_id == DEVICE_KOBO_TOUCH_C;
    policy.keyboardFeedbackDelay = state.is_kindle_legacy ? LegacyKeyboardFeedbackDelayMs : 0;
    return policy;
}

bool RefreshPolicy::needsSceneClear(const QRegion& damage, const QRect& screen) const {
    if (!clearScene) {
        return false;
    }
    // Only Touch C treats a broad repaint as a page change. On other
    // panels a scroll should leave stationary toolbars alone.
    constexpr int ScenePercent = 80;
    constexpr int FullPercent = 100;
    qint64 changed = 0;
    for (const QRect& rect : damage) {
        changed += qint64(rect.width()) * rect.height();
    }
    const qint64 pixels = qint64(screen.width()) * screen.height();
    return changed * FullPercent >= pixels * ScenePercent;
}

WFM_MODE_INDEX_T RefreshPolicy::waveform(bool flashing) const {
    // Touch C uses the driver's histogram selection for partial updates.
    return clearScene && !flashing ? WFM_AUTO : WFM_GC16;
}

void CleaningDebt::configure(const QSize& size) {
    m_changes.fill(0, size.width() * size.height());
    m_totalChanges = 0;
}

bool CleaningDebt::record(const QRect& region, const QImage& output, const QImage& shadow) {
    constexpr int HotPixelThreshold = 10;
    constexpr int ScreenEquivalentThreshold = 3;
    if (m_changes.isEmpty()) {
        return false;
    }

    bool hotPixel = false;
    for (int row = region.top(); row <= region.bottom(); ++row) {
        const auto* current = output.constScanLine(row);
        const auto* previous = shadow.constScanLine(row);
        auto* changes = m_changes.data() + row * output.width();
        for (int column = region.left(); column <= region.right(); ++column) {
            if (current[column] == previous[column]) {
                continue;
            }
            ++m_totalChanges;
            if (changes[column] < HotPixelThreshold) {
                ++changes[column];
            }
            hotPixel |= changes[column] == HotPixelThreshold;
        }
    }
    return hotPixel || m_totalChanges >= quint64(m_changes.size()) * ScreenEquivalentThreshold;
}

void CleaningDebt::clear() {
    m_changes.fill(0);
    m_totalChanges = 0;
}
