#pragma once

#include "displaybuffer.h"
#include "framebuffer.h"
#include "keyboardfeedback.h"
#include "platformarguments.h"
#include "refreshfence.h"
#include "refreshpolicy.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

class RefreshScheduler : public QObject {
    // Qt declares short parameter names in this macro.
    // NOLINTNEXTLINE(readability-identifier-length)
    Q_OBJECT
public:
    RefreshScheduler(const PlatformOptions& options, const QImage& composite);
    ~RefreshScheduler() override;
    bool initialize();
    void redraw(const QRegion& touched);

    bool suspended() const {
        return m_lifecycle != Lifecycle::Active;
    }

    void setPaletteLevels(int levels);
    void setInteractiveMode(bool active);

    void setTypingMode(bool active) {
        m_keyboard.setActive(active);
    }

    void setKeyboardRegions(const QVector<QRect>& regions) {
        m_keyboard.setRegions(regions);
    }

    quint64 keyboardFrame() const {
        return m_frame;
    }

    bool keyboardRegionReady(const QRect& region, quint64 frame) const;

    int keyboardFeedbackDelay() const {
        return m_policy.keyboardFeedbackDelay;
    }

    void setInverted(bool enabled);

    bool canHardwareInvert() const {
        return m_framebuffer.state().can_hw_invert;
    }

    bool setRotation(int degrees);
    void requestQualityRefresh(const QRect& region);
    void requestTransitionRefresh(bool inverted);
    void requestFullRefresh();
    bool waitForRefresh();

    const FBInkState& framebufferState() const {
        return m_framebuffer.state();
    }

    bool synchronizeFramebuffer();
    bool setSuspended(bool suspended);

signals:
    void geometryChanged(const QRect& geometry, const QSizeF& physicalSize);
    void repaintRequested(const QRect& region);
    void framebufferChanged(const FBInkState& state);

private:
    enum class Lifecycle : quint8 {
        Active,
        Suspended,
        Failed
    };

    enum class FrameKind : quint8 {
        Redraw,
        Typing,
        Forced
    };

    enum class ScenePhase : quint8 {
        Ready,
        AwaitingComposition,
        AwaitingSubmission
    };

    // Only an explicit clear drives the panel to white. Once INIT has been
    // submitted, the next write must restore the whole scene.
    enum class ForcedRefresh : quint8 {
        Region,
        Transition,
        Clear,
        Restore
    };

    // Damage survives a busy driver. An idle timer with pending damage
    // means composition or a fence will wake this queue via resumePending().
    struct PendingRefresh {
        PendingRefresh();

        bool pending() const {
            return !damage.isEmpty();
        }

        void queue(const QRegion& region, int delayMs);
        void resume(int delayMs = 0);
        void clear();

        QTimer timer;
        QRegion damage;
    };

    QRect geometry() const {
        return m_framebuffer.geometry();
    }

    bool needsComposition() const {
        return m_scene == ScenePhase::AwaitingComposition || m_keyboard.needsComposition();
    }

    bool needsFullFrame() const {
        return m_scene != ScenePhase::Ready || m_keyboard.needsFullFrame();
    }

    bool restoring() const {
        return m_forcedMode == ForcedRefresh::Restore;
    }

    bool fail(const char* operation, int error);
    bool drainRefreshes();
    void cancelPending();
    void configureRefreshPolicy();
    bool adoptFramebuffer(const FBInkState& state);

    void retry(PendingRefresh& work, int delayMs);
    void resumePending();
    void queueFeedback(const QRegion& changed);
    void settleInteraction();
    void flushFeedback();
    void flushRedraw();
    bool flushDamage(PendingRefresh& work, int retryMs);
    void flushTyping();
    bool sendTypingBatch(const QVector<QRect>& updates);

    void queueFullRefresh(ForcedRefresh mode);
    void flushForcedRefresh();
    void flushPalette();
    void flushCleaning();
    int cleaningDelayMs() const;

    bool fenceReady(UpdateFence fence);
    bool prepareFrame(FrameKind kind = FrameKind::Redraw);
    bool submitFrame(const QRect& region, bool flashing);
    bool submitWhite();
    bool sendUpdate(const QRect& region, WFM_MODE_INDEX_T waveform, bool flashing);
    void recordSubmission(const QRect& region);

    Framebuffer m_framebuffer;
    DisplayBuffer m_buffer;
    RefreshFence m_fence;
    const PlatformOptions m_options;
    RefreshPolicy m_policy;
    Lifecycle m_lifecycle = Lifecycle::Active;
    QTimer m_orientationTimer;
    ScenePhase m_scene = ScenePhase::Ready;
    bool m_inverted = false;
    quint64 m_frame = 0;

    PendingRefresh m_redraw;
    PendingRefresh m_feedback;
    bool m_interactive = false;
    QTimer m_settleTimer;
    QElapsedTimer m_lastFeedback;
    KeyboardFeedback m_keyboard;
    QTimer m_completionDrainTimer;

    PendingRefresh m_forced;
    ForcedRefresh m_forcedMode = ForcedRefresh::Region;
    PendingRefresh m_palette;
    PendingRefresh m_cleaning;
    CleaningDebt m_debt;
    QElapsedTimer m_cleanCooldown;
};
