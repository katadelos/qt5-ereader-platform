#pragma once

#include <QElapsedTimer>
#include <QRegion>
#include <QVector>
#include <cstdint>

class DisplayBuffer;
class RefreshFence;

struct TypingBatch {
    QVector<QRect> updates;
    QVector<uint32_t> busyMarkers;
    QRegion deferred;
    bool includesText = false;
};

// A keyboard first needs one complete frame. Subsequent frames can send
// individual keys immediately and pace the text field independently.
class KeyboardFeedback {
public:
    void setActive(bool active);

    void setRegions(const QVector<QRect>& regions) {
        m_keys = regions;
    }

    bool active() const {
        return m_phase != Phase::Disabled;
    }

    bool needsComposition() const {
        return m_phase == Phase::AwaitingComposition;
    }

    bool ready() const {
        return m_phase == Phase::Ready;
    }

    bool needsFullFrame() const {
        return active() && !ready();
    }

    void reset();
    void composed();
    void submittedFullFrame();
    TypingBatch
    plan(const QRegion& damage, const DisplayBuffer& buffer, const RefreshFence& fence) const;
    void submitted(const TypingBatch& batch);
    int textDelayMs() const;

private:
    enum class Phase : quint8 {
        Disabled,
        AwaitingComposition,
        AwaitingSubmission,
        Ready
    };

    Phase m_phase = Phase::Disabled;
    QVector<QRect> m_keys;
    QElapsedTimer m_lastTextSubmit;
};
