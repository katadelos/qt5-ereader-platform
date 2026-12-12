#include "refreshscheduler.h"

#include <QDebug>
#include <cerrno>
#include <cstring>

namespace {
constexpr int OrientationPollIntervalMs = 250;
constexpr int CompletionDrainIntervalMs = 750;
constexpr int PaletteRefreshIdleMs = 2000;
constexpr int InteractiveFrameIntervalMs = 25;
constexpr int RedrawCoalesceMs = 35;
constexpr int TouchReleaseSettleMs = 220;
constexpr int CleanIdleMs = 750;
constexpr int CleanCooldownMs = 30000;
constexpr int CleanRetryMs = 2000;
}

RefreshScheduler::PendingRefresh::PendingRefresh() {
    timer.setSingleShot(true);
}

void RefreshScheduler::PendingRefresh::queue(const QRegion& region, int delayMs) {
    damage += region;
    timer.start(delayMs);
}

void RefreshScheduler::PendingRefresh::resume(int delayMs) {
    if (pending() && !timer.isActive()) {
        timer.start(delayMs);
    }
}

void RefreshScheduler::PendingRefresh::clear() {
    timer.stop();
    damage = {};
}

RefreshScheduler::RefreshScheduler(const PlatformOptions& options, const QImage& composite)
    : m_buffer(m_framebuffer, composite), m_fence(m_framebuffer), m_options(options) {
    m_orientationTimer.setInterval(OrientationPollIntervalMs);
    connect(&m_orientationTimer, &QTimer::timeout, this, &RefreshScheduler::synchronizeFramebuffer);
    connect(&m_redraw.timer, &QTimer::timeout, this, &RefreshScheduler::flushRedraw);
    connect(&m_feedback.timer, &QTimer::timeout, this, &RefreshScheduler::flushFeedback);
    connect(&m_forced.timer, &QTimer::timeout, this, &RefreshScheduler::flushForcedRefresh);
    connect(&m_palette.timer, &QTimer::timeout, this, &RefreshScheduler::flushPalette);
    connect(&m_cleaning.timer, &QTimer::timeout, this, &RefreshScheduler::flushCleaning);
    m_settleTimer.setSingleShot(true);
    m_settleTimer.setInterval(TouchReleaseSettleMs);
    connect(&m_settleTimer, &QTimer::timeout, this, &RefreshScheduler::settleInteraction);
    m_completionDrainTimer.setSingleShot(true);
    connect(&m_completionDrainTimer, &QTimer::timeout, this, [this] {
        fenceReady(UpdateFence::Completion);
    });
    connect(&m_fence, &RefreshFence::settled, this, &RefreshScheduler::resumePending);
}

RefreshScheduler::~RefreshScheduler() {
    m_lifecycle = Lifecycle::Suspended;
    m_orientationTimer.stop();
    cancelPending();
    if (m_framebuffer.fd() >= 0) {
        drainRefreshes();
    }
}

bool RefreshScheduler::initialize() {
    if (!m_buffer.configurePalette(m_options.paletteLevels) ||
        !m_framebuffer.initialize(m_options) || !m_buffer.reset(m_inverted)) {
        m_lifecycle = Lifecycle::Failed;
        return false;
    }
    configureRefreshPolicy();
    emit geometryChanged(geometry(), m_framebuffer.physicalSize());
    const auto& state = m_framebuffer.state();
    if (state.can_rotate) {
        m_orientationTimer.start();
    }
    if (m_options.debug) {
        qDebug() << "ereader: FBInk framebuffer" << geometry() << "stride" << state.scanline_stride
                 << "device" << state.device_name << "id" << state.device_id << "physical bpp"
                 << state.bpp;
    }
    return true;
}

void RefreshScheduler::configureRefreshPolicy() {
    m_policy = RefreshPolicy::forDevice(m_framebuffer.state());
    if (m_policy.clearScene) {
        m_scene = ScenePhase::AwaitingSubmission;
    }
    m_framebuffer.configurePowerdownDelay();
    m_debt.configure(m_policy.adaptiveCleaning ? geometry().size() : QSize(0, 0));
    m_cleanCooldown.invalidate();
}

void RefreshScheduler::cancelPending() {
    m_redraw.clear();
    m_feedback.clear();
    m_forced.clear();
    m_forcedMode = ForcedRefresh::Region;
    m_palette.clear();
    m_cleaning.clear();
    m_settleTimer.stop();
    m_completionDrainTimer.stop();
    m_interactive = false;
    m_lastFeedback.invalidate();
    m_scene = ScenePhase::Ready;
    m_keyboard.reset();
}

bool RefreshScheduler::fail(const char* operation, int error) {
    if (m_lifecycle != Lifecycle::Failed) {
        qWarning() << "ereader:" << operation << "failed:" << error << std::strerror(-error);
    }
    m_lifecycle = Lifecycle::Failed;
    m_orientationTimer.stop();
    cancelPending();
    return false;
}

bool RefreshScheduler::setRotation(int degrees) {
    if (!Framebuffer::validRotation(degrees)) {
        qWarning() << "ereader: unsupported logical rotation" << degrees;
        return false;
    }
    if (suspended() || !drainRefreshes() || !synchronizeFramebuffer()) {
        return false;
    }
    const int result = m_framebuffer.setRotation(degrees);
    if (result < 0) {
        return fail("rotate framebuffer", result);
    }
    return synchronizeFramebuffer();
}

bool RefreshScheduler::synchronizeFramebuffer() {
    if (suspended() || !m_framebuffer.isValid()) {
        return false;
    }
    // A driver wait holds the framebuffer lock. We can still compose in RAM.
    // Every submission checks geometry again before writing.
    if (m_fence.waiting()) {
        return true;
    }
    bool changed = false;
    FBInkState state = {};
    const int result = m_framebuffer.inspect(state, changed);
    if (result < 0) {
        return fail("synchronize framebuffer", result);
    }
    return !changed || adoptFramebuffer(state);
}

bool RefreshScheduler::adoptFramebuffer(const FBInkState& state) {
    if (!drainRefreshes()) {
        return false;
    }
    cancelPending();
    const int result = m_framebuffer.adopt(state);
    if (result < 0) {
        return fail("adopt framebuffer", result);
    }
    if (!m_buffer.reset(m_inverted)) {
        return fail("allocate display buffers", -ENOMEM);
    }
    configureRefreshPolicy();
    m_scene = ScenePhase::AwaitingComposition;
    emit geometryChanged(geometry(), m_framebuffer.physicalSize());
    emit framebufferChanged(m_framebuffer.state());
    // A 180-degree rotation can leave identical bytes in the framebuffer.
    // The panel still needs a complete scene in the new orientation.
    emit repaintRequested(geometry());
    if (m_options.debug) {
        qDebug() << "ereader: framebuffer rotation" << state.current_rota << geometry();
    }
    return true;
}

bool RefreshScheduler::setSuspended(bool suspended) {
    if (m_lifecycle == Lifecycle::Failed) {
        return false;
    }
    if (this->suspended() == suspended) {
        return true;
    }
    if (suspended) {
        m_lifecycle = Lifecycle::Suspended;
        m_orientationTimer.stop();
        cancelPending();
        if (!drainRefreshes()) {
            return false;
        }
        m_framebuffer.restorePowerdownDelay();
        return true;
    }

    // Nickel may have painted the sleep screen or rotated the panel.
    m_lifecycle = Lifecycle::Active;
    if (!synchronizeFramebuffer()) {
        return false;
    }
    // A geometry change already rebuilt the buffers and requested a repaint.
    if (m_scene != ScenePhase::AwaitingComposition) {
        configureRefreshPolicy();
        if (!m_buffer.resetShadow(m_inverted)) {
            return fail("allocate framebuffer shadow", -ENOMEM);
        }
        m_scene = ScenePhase::AwaitingComposition;
        emit repaintRequested(geometry());
    }
    if (m_framebuffer.state().can_rotate) {
        m_orientationTimer.start();
    }
    return true;
}

void RefreshScheduler::setPaletteLevels(int levels) {
    if (suspended() || levels == m_buffer.paletteLevels() || !m_framebuffer.isValid() ||
        m_buffer.composite().isNull()) {
        return;
    }
    if (!m_buffer.configurePalette(levels)) {
        qWarning() << "ereader: palette must be disabled or contain between 2 and 256 levels";
        return;
    }

    // Qt retains the full-color scene. Recompose immediately, but leave old
    // Kobo EPDC queues time to finish painting Quick Settings before flashing.
    m_buffer.composeOutput(geometry());
    m_palette.queue(geometry(), PaletteRefreshIdleMs);
    if (m_options.debug) {
        qDebug() << "ereader: output palette" << levels;
    }
}

bool RefreshScheduler::keyboardRegionReady(const QRect& region, quint64 frame) const {
    // A Qt swap only counts after these pixels reach the submitted shadow.
    return !suspended() && !needsFullFrame() && m_frame > frame && region.intersects(geometry()) &&
           m_buffer.changedBoundingRect(region).isEmpty();
}

void RefreshScheduler::setInteractiveMode(bool active) {
    if (suspended()) {
        return;
    }
    if (active) {
        // Carry queued damage into the first interactive frame. Otherwise a
        // menu opening over a pending page repaint causes two transitions.
        m_settleTimer.stop();
        m_feedback.damage += m_redraw.damage;
        m_redraw.clear();
        m_interactive = true;
    } else if (m_interactive) {
        m_settleTimer.start();
    }
}

void RefreshScheduler::settleInteraction() {
    if (m_feedback.pending()) {
        flushFeedback();
        if (m_feedback.pending()) {
            m_settleTimer.start();
            return;
        }
    }
    m_interactive = false;
    if (m_forced.pending()) {
        m_forced.timer.start(0);
    }
}

void RefreshScheduler::redraw(const QRegion& touched) {
    if (suspended() || touched.isEmpty()) {
        return;
    }
    m_buffer.composeOutput(touched);
    if (m_scene == ScenePhase::AwaitingComposition) {
        m_scene = ScenePhase::AwaitingSubmission;
    }
    m_keyboard.composed();
    ++m_frame;
    resumePending();

    // Qt can invalidate broad bounds around a small control. Only actual
    // pixel differences and explicit scene changes should drive the panel.
    const QRegion screen(geometry());
    const QRegion changed = needsFullFrame() ? screen : m_buffer.changedRegion(touched);
    if (changed.isEmpty()) {
        return;
    }
    if (!m_keyboard.ready() && m_policy.needsSceneClear(changed, geometry())) {
        m_scene = ScenePhase::AwaitingSubmission;
    }
    if (needsFullFrame() || changed == screen) {
        m_feedback.clear();
        m_redraw.timer.stop();
        m_redraw.damage = screen;
        if (prepareFrame() && submitFrame(geometry(), false)) {
            m_redraw.clear();
            m_palette.clear();
        } else {
            retry(m_redraw, RedrawCoalesceMs);
        }
    } else if (m_keyboard.active() || m_interactive) {
        queueFeedback(changed);
    } else {
        m_redraw.queue(changed, RedrawCoalesceMs);
    }
    if (m_palette.timer.isActive()) {
        m_palette.timer.start(PaletteRefreshIdleMs);
    }
}

void RefreshScheduler::queueFeedback(const QRegion& changed) {
    m_feedback.damage += changed;
    if (m_keyboard.active()) {
        flushFeedback();
        return;
    }
    const qint64 elapsed =
        m_lastFeedback.isValid() ? m_lastFeedback.elapsed() : InteractiveFrameIntervalMs;
    if (elapsed >= InteractiveFrameIntervalMs) {
        flushFeedback();
    } else {
        m_feedback.resume(InteractiveFrameIntervalMs - static_cast<int>(elapsed));
    }
    if (m_settleTimer.isActive()) {
        m_settleTimer.start();
    }
}

void RefreshScheduler::flushRedraw() {
    if (m_interactive || m_keyboard.active()) {
        m_feedback.damage += m_redraw.damage;
        m_redraw.clear();
        m_feedback.resume();
        return;
    }
    flushDamage(m_redraw, RedrawCoalesceMs);
}

void RefreshScheduler::flushFeedback() {
    m_feedback.timer.stop();
    if (m_keyboard.ready() && m_scene == ScenePhase::Ready) {
        flushTyping();
    } else if (flushDamage(m_feedback, InteractiveFrameIntervalMs)) {
        m_lastFeedback.restart();
    }
}

bool RefreshScheduler::flushDamage(PendingRefresh& work, int retryMs) {
    if (!work.pending()) {
        return false;
    }
    if (!prepareFrame()) {
        retry(work, retryMs);
        return false;
    }

    // Pending damage may have been painted or reverted during the wait.
    const QRect region =
        needsFullFrame() ? geometry() : m_buffer.changedRegion(work.damage).boundingRect();
    if (region.isEmpty()) {
        work.clear();
        return false;
    }
    if (!submitFrame(region, false)) {
        retry(work, retryMs);
        return false;
    }
    work.clear();
    return true;
}

void RefreshScheduler::flushTyping() {
    if (!prepareFrame(FrameKind::Typing)) {
        retry(m_feedback, InteractiveFrameIntervalMs);
        return;
    }

    const auto batch = m_keyboard.plan(m_feedback.damage, m_buffer, m_fence);
    if (!batch.updates.isEmpty()) {
        if (!sendTypingBatch(batch.updates)) {
            retry(m_feedback, InteractiveFrameIntervalMs);
            return;
        }
        m_keyboard.submitted(batch);
        m_lastFeedback.restart();
    }

    // Send disjoint keys before starting the potentially blocking source wait.
    if (!batch.busyMarkers.isEmpty()) {
        m_fence.start(UpdateFence::Submission, batch.busyMarkers);
    }
    m_feedback.damage = batch.deferred;
    retry(m_feedback, m_keyboard.textDelayMs());
}

bool RefreshScheduler::sendTypingBatch(const QVector<QRect>& updates) {
    QRegion source;
    for (const QRect& update : updates) {
        source += update;
    }
    // eink_fb has one global completion fence. A key and its field must be
    // copied and submitted together as one rectangle.
    if (m_framebuffer.state().is_kindle_legacy) {
        return submitFrame(source.boundingRect(), false);
    }

    // PxP/MDP may read asynchronously. Copy all sources before sending the
    // first update, then protect each submitted rectangle with its marker.
    const int result = m_buffer.copyOutputToFramebuffer(source, m_inverted);
    if (result < 0) {
        return fail("copy typing frame", result);
    }
    for (const QRect& update : updates) {
        if (!sendUpdate(update, m_policy.waveform(false), false)) {
            m_fence.start(UpdateFence::Completion);
            return false;
        }
        recordSubmission(update);
    }
    m_completionDrainTimer.start(CompletionDrainIntervalMs);
    return true;
}

void RefreshScheduler::setInverted(bool enabled) {
    if (enabled == m_inverted) {
        return;
    }
    m_inverted = enabled;
    if (suspended() || !m_framebuffer.isValid()) {
        return;
    }

    // Inversion replaces the entire scene, including queued interaction pixels.
    m_settleTimer.stop();
    m_interactive = false;
    m_feedback.clear();
    m_redraw.clear();
    queueFullRefresh(ForcedRefresh::Transition);
    if (!restoring()) {
        flushForcedRefresh();
    }

    if (m_options.debug) {
        qDebug() << "ereader: framebuffer inversion" << enabled << "hardware"
                 << canHardwareInvert();
    }
}

void RefreshScheduler::requestQualityRefresh(const QRect& region) {
    const QRect clipped = region.intersected(geometry());
    if (!suspended() && !clipped.isEmpty()) {
        // This describes panel history. It still matters when the output
        // matches the shadow, for instance after a transient overlay.
        m_forced.queue(clipped, 0);
    }
}

void RefreshScheduler::requestFullRefresh() {
    queueFullRefresh(ForcedRefresh::Clear);
}

void RefreshScheduler::requestTransitionRefresh(bool inverted) {
    // Apply inversion and the special screen in one transition.
    m_inverted = inverted;
    queueFullRefresh(ForcedRefresh::Transition);
}

void RefreshScheduler::queueFullRefresh(ForcedRefresh mode) {
    if (suspended() || !m_framebuffer.isValid()) {
        return;
    }
    // A transition can replace a queued clear until INIT reaches the panel.
    if (!restoring()) {
        m_forcedMode = mode;
    }
    m_forced.queue(geometry(), 0);
}

void RefreshScheduler::flushForcedRefresh() {
    m_forced.timer.stop();
    if (!m_forced.pending() || suspended()) {
        return;
    }
    if (!restoring() && (m_interactive || m_feedback.pending() || m_redraw.pending())) {
        m_forced.timer.start(TouchReleaseSettleMs);
        return;
    }

    if (!prepareFrame(FrameKind::Forced)) {
        retry(m_forced, TouchReleaseSettleMs);
        return;
    }
    if (m_forcedMode == ForcedRefresh::Clear) {
        if (submitWhite()) {
            m_forcedMode = ForcedRefresh::Restore;
        }
        retry(m_forced, TouchReleaseSettleMs);
        return;
    }
    if (!submitFrame(m_forced.damage.boundingRect(), true)) {
        retry(m_forced, TouchReleaseSettleMs);
        return;
    }
    if (m_forcedMode != ForcedRefresh::Region) {
        m_palette.clear();
    }
    m_forced.clear();
    m_forcedMode = ForcedRefresh::Region;
}

void RefreshScheduler::flushPalette() {
    if (!prepareFrame()) {
        retry(m_palette, CleanRetryMs);
        return;
    }
    m_buffer.composeOutput(geometry());
    if (submitFrame(geometry(), true)) {
        m_palette.clear();
    } else {
        retry(m_palette, CleanRetryMs);
    }
}

int RefreshScheduler::cleaningDelayMs() const {
    if (!m_cleanCooldown.isValid()) {
        return CleanIdleMs;
    }
    return static_cast<int>(qMax<qint64>(CleanIdleMs, CleanCooldownMs - m_cleanCooldown.elapsed()));
}

void RefreshScheduler::flushCleaning() {
    if (m_cleanCooldown.isValid() && m_cleanCooldown.elapsed() < CleanCooldownMs) {
        m_cleaning.resume(cleaningDelayMs());
        return;
    }
    if (!prepareFrame() || !submitFrame(geometry(), true)) {
        retry(m_cleaning, CleanRetryMs);
    }
}

bool RefreshScheduler::fenceReady(UpdateFence fence) {
    const FenceStatus result = m_fence.prepare(fence);
    if (result == FenceStatus::Failed) {
        return fail("wait for refresh", m_fence.error());
    }
    return result == FenceStatus::Ready;
}

bool RefreshScheduler::prepareFrame(FrameKind kind) {
    if (suspended() || needsComposition() || (restoring() && kind != FrameKind::Forced)) {
        return false;
    }
    // Typing can check individual source markers. Even disjoint keys must
    // wait for any worker already holding the framebuffer ioctl lock.
    const bool checkSources =
        kind == FrameKind::Typing && m_framebuffer.state().can_wait_for_submission;
    if (!fenceReady(checkSources ? UpdateFence::None : UpdateFence::Completion)) {
        return false;
    }
    // Adoption can invalidate the queued region and request a fresh Qt paint.
    return synchronizeFramebuffer() && !needsComposition();
}

bool RefreshScheduler::submitWhite() {
    // Preserve the logical frame and shadow in RAM for the subsequent GC16.
    m_framebuffer.fillWhite();
    if (!sendUpdate(geometry(), WFM_INIT, true)) {
        return false;
    }
    m_fence.start(UpdateFence::Completion);
    return true;
}

bool RefreshScheduler::submitFrame(const QRect& region, bool flashing) {
    const bool fullScene = needsFullFrame();
    const QRect update = fullScene ? geometry() : m_buffer.refreshableRegion(region);
    const bool flash = flashing || (fullScene && m_policy.clearScene);
    const int result = m_buffer.copyOutputToFramebuffer(update, m_inverted);
    if (result < 0) {
        return fail("copy framebuffer pixels", result);
    }
    if (!sendUpdate(update, m_policy.waveform(flash), flash)) {
        return false;
    }
    m_fence.start(UpdateFence::Completion);
    recordSubmission(update);
    return true;
}

bool RefreshScheduler::sendUpdate(const QRect& region, WFM_MODE_INDEX_T waveform, bool flashing) {
    const int result = m_framebuffer.submitUpdate(region, waveform, flashing, m_inverted);
    if (result == -EAGAIN || result == -EBUSY) {
        return false;
    }
    if (result < 0) {
        return fail("submit refresh", result);
    }
    m_fence.submitted(m_framebuffer.lastMarker(), region);
    return true;
}

void RefreshScheduler::recordSubmission(const QRect& region) {
    // Only successful submissions advance the shadow. Count changed pixels
    // before overwriting the previous values.
    if (region == geometry()) {
        m_scene = ScenePhase::Ready;
        m_keyboard.submittedFullFrame();
        if (m_policy.adaptiveCleaning) {
            m_cleaning.clear();
            m_debt.clear();
            m_cleanCooldown.restart();
        }
    } else if (m_policy.adaptiveCleaning) {
        if (m_debt.record(region, m_buffer.output(), m_buffer.shadow()) || m_cleaning.pending()) {
            m_cleaning.queue(geometry(), cleaningDelayMs());
        }
    }
    m_buffer.updateShadow(region);
}

bool RefreshScheduler::drainRefreshes() {
    if (!m_fence.drain()) {
        return fail("drain refreshes", m_fence.error());
    }
    return m_lifecycle != Lifecycle::Failed;
}

bool RefreshScheduler::waitForRefresh() {
    if (!drainRefreshes()) {
        return false;
    }
    // The explicit wait includes the repaint of a clear already in flight.
    // It must leave ordinary queued Qt paints alone.
    if (restoring()) {
        flushForcedRefresh();
        if (restoring() || !drainRefreshes()) {
            return false;
        }
    }
    resumePending();
    return true;
}

void RefreshScheduler::retry(PendingRefresh& work, int delayMs) {
    // A fence or a new Qt frame will wake us. Only a busy driver with no
    // outstanding wakeup needs a retry timer.
    if (!suspended() && !m_fence.waiting() && !needsComposition()) {
        work.resume(delayMs);
    }
}

void RefreshScheduler::resumePending() {
    if (m_fence.error() != 0) {
        fail("wait for refresh", m_fence.error());
        return;
    }
    if (suspended()) {
        return;
    }
    if (restoring()) {
        m_forced.timer.start(0);
        return;
    }
    m_feedback.resume();
    m_redraw.resume();
    m_forced.resume();
    m_palette.resume();
    m_cleaning.resume(cleaningDelayMs());
}
