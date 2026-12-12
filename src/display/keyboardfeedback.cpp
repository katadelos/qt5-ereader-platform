#include "keyboardfeedback.h"

#include "displaybuffer.h"
#include "refreshfence.h"

namespace {
constexpr int TextIntervalMs = 300;

bool queueIfReady(
    TypingBatch& batch,
    const QRect& region,
    const DisplayBuffer& buffer,
    const RefreshFence& fence) {
    const QRect update = buffer.refreshableRegion(region);
    bool busy = false;
    for (const auto& source : fence.sources()) {
        // Aligned keys can share unchanged gutters. Wait only if a write
        // would replace pixels the driver may still be reading.
        const QRect overlap = update.intersected(source.region);
        if (!overlap.isEmpty() && !buffer.changedBoundingRect(overlap).isEmpty()) {
            busy = true;
            if (!batch.busyMarkers.contains(source.marker)) {
                batch.busyMarkers.append(source.marker);
            }
        }
    }
    if (busy) {
        batch.deferred += update;
        return false;
    }
    batch.updates.append(update);
    return true;
}
}

void KeyboardFeedback::setActive(bool active) {
    if (this->active() != active) {
        m_phase = active ? Phase::AwaitingComposition : Phase::Disabled;
        m_lastTextSubmit.invalidate();
    }
}

void KeyboardFeedback::reset() {
    if (active()) {
        m_phase = Phase::AwaitingComposition;
    }
    m_lastTextSubmit.invalidate();
}

void KeyboardFeedback::composed() {
    if (needsComposition()) {
        m_phase = Phase::AwaitingSubmission;
    }
}

void KeyboardFeedback::submittedFullFrame() {
    if (m_phase == Phase::AwaitingSubmission) {
        m_phase = Phase::Ready;
    }
}

int KeyboardFeedback::textDelayMs() const {
    if (!m_lastTextSubmit.isValid()) {
        return 0;
    }
    return static_cast<int>(qMax<qint64>(0, TextIntervalMs - m_lastTextSubmit.elapsed()));
}

TypingBatch KeyboardFeedback::plan(
    const QRegion& damage, const DisplayBuffer& buffer, const RefreshFence& fence) const {
    // Partition before diffing. Qt damage can span a key and a distant field.
    TypingBatch batch;
    QRegion text = damage;
    for (const QRect& key : m_keys) {
        if (text.intersects(key) && !buffer.changedBoundingRect(key).isEmpty()) {
            queueIfReady(batch, key, buffer, fence);
        }
        text -= key;
    }

    const bool textReady = textDelayMs() == 0;
    for (const QRect& rect : text) {
        const QRect changed = buffer.changedBoundingRect(rect);
        if (changed.isEmpty()) {
            continue;
        }
        if (!textReady) {
            batch.deferred += changed;
        } else if (queueIfReady(batch, changed, buffer, fence)) {
            batch.includesText = true;
        }
    }
    return batch;
}

void KeyboardFeedback::submitted(const TypingBatch& batch) {
    if (batch.includesText) {
        m_lastTextSubmit.restart();
    }
}
