#pragma once

#include "fbink.h"

#include <QImage>
#include <QRegion>
#include <QVector>

struct RefreshPolicy {
    static RefreshPolicy forDevice(const FBInkState& state);
    bool adaptiveCleaning = false;
    bool clearScene = false;
    int keyboardFeedbackDelay = 0;

    bool needsSceneClear(const QRegion& damage, const QRect& screen) const;
    WFM_MODE_INDEX_T waveform(bool flashing) const;
};

// The Kobo Mini accumulates ghosting from repeated changes to the same
// pixels as well as from many small updates spread across the screen.
class CleaningDebt {
public:
    void configure(const QSize& size);
    bool record(const QRect& region, const QImage& output, const QImage& shadow);
    void clear();

private:
    QVector<quint8> m_changes;
    quint64 m_totalChanges = 0;
};
