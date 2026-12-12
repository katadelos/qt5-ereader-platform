#include "refreshfence.h"

#include <utility>

RefreshFence::RefreshFence(Framebuffer& framebuffer) : m_framebuffer(framebuffer) {}

RefreshFence::~RefreshFence() {
    // The descriptor outlives this object, including after a failed wait.
    if (m_waiter) {
        collect();
    }
}

void RefreshFence::submitted(uint32_t marker, const QRect& region) {
    if (m_framebuffer.state().is_kindle_legacy) {
        m_legacyPending = true;
    }
    if (marker != 0) {
        m_markers.append(marker);
        m_sources.append({marker, region});
    }
}

void RefreshFence::start(UpdateFence fence, const QVector<uint32_t>& markers) {
    if (m_error != 0 || m_waiter || fence == UpdateFence::None) {
        return;
    }
    if (m_legacyPending) {
        beginWait(RefreshWaiter::Kind::LegacyCompletion, {});
        return;
    }
    if (m_markers.isEmpty()) {
        return;
    }

    const auto& state = m_framebuffer.state();
    if (!state.unreliable_wait_for &&
        (fence == UpdateFence::Completion || !state.can_wait_for_submission)) {
        beginWait(RefreshWaiter::Kind::Completion, m_markers);
        return;
    }
    if (!state.can_wait_for_submission) {
        // The driver offers no usable fence.
        m_markers.clear();
        m_sources.clear();
        return;
    }
    if (m_sources.isEmpty()) {
        return;
    }

    // A typing batch can wait on a subset of the sources. A general wait
    // protects every region that the driver may still read.
    QVector<uint32_t> pending = markers;
    if (pending.isEmpty()) {
        for (const auto& source : qAsConst(m_sources)) {
            pending.append(source.marker);
        }
    }
    beginWait(RefreshWaiter::Kind::Submission, pending);
}

void RefreshFence::beginWait(RefreshWaiter::Kind kind, const QVector<uint32_t>& markers) {
    m_waiter.reset(new RefreshWaiter(m_framebuffer.fd(), markers, kind));
    connect(
        m_waiter.get(),
        &QThread::finished,
        this,
        [this] {
            if (m_waiter && m_waiter->isFinished()) {
                collect();
            }
            // A synchronous prepare/drain may have collected this worker first.
            // Its completion must still wake every deferred queue.
            emit settled();
        },
        Qt::QueuedConnection);
    m_waiter->start();
}

bool RefreshFence::collect() {
    auto completed = std::move(m_waiter);
    completed->wait();
    if (completed->result < 0) {
        m_error = completed->result;
        return false;
    }

    if (completed->kind() != RefreshWaiter::Kind::Submission) {
        m_legacyPending = false;
        m_markers.clear();
        m_sources.clear();
        return true;
    }

    // Source consumption permits overwriting the pixels. Keep completion
    // markers for the later panel drain on drivers that support it.
    for (int index = m_sources.size() - 1; index >= 0; --index) {
        if (completed->markers().contains(m_sources[index].marker)) {
            m_sources.removeAt(index);
        }
    }
    if (m_framebuffer.state().unreliable_wait_for && m_sources.isEmpty()) {
        m_markers.clear();
    }
    return true;
}

FenceStatus RefreshFence::prepare(UpdateFence fence) {
    if (m_waiter && m_waiter->isRunning()) {
        return FenceStatus::Waiting;
    }
    if (m_error != 0 || (m_waiter && !collect())) {
        return FenceStatus::Failed;
    }
    start(fence);
    return m_waiter ? FenceStatus::Waiting : FenceStatus::Ready;
}

bool RefreshFence::drain() {
    // An outstanding submission wait can leave completion markers behind.
    start(UpdateFence::Completion);
    while (m_waiter) {
        if (!collect()) {
            return false;
        }
        start(UpdateFence::Completion);
    }
    if (m_error != 0) {
        return false;
    }
    // Include updates submitted by stock firmware before this session.
    if (m_framebuffer.fd() >= 0 && m_framebuffer.state().is_kindle_legacy) {
        m_error = RefreshWaiter::waitForLegacyUpdate(m_framebuffer.fd());
    }
    return m_error == 0;
}
