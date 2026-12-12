#pragma once

#include <array>
#include <linux/input.h>
#include <sys/ioctl.h>

namespace Evdev {
// Stable Linux ABI values also usable with the device SDK's older headers.
constexpr unsigned Slot = 0x2f;
constexpr unsigned Pressure = 0x3a;
constexpr unsigned Dropped = 3;

template <unsigned Count> class Bitmap {
public:
    bool readCapabilities(int descriptor, unsigned type) {
        return ioctl(descriptor, EVIOCGBIT(type, sizeof(m_words)), m_words) >= 0;
    }

    bool readPressedKeys(int descriptor) {
        return ioctl(descriptor, EVIOCGKEY(sizeof(m_words)), m_words) >= 0;
    }

    bool contains(unsigned code) const {
        return code < Count && ((m_words[code / WordBits] >> (code % WordBits)) & 1UL) != 0;
    }

private:
    static constexpr unsigned WordBits = sizeof(unsigned long) * 8;
    unsigned long m_words[(Count + WordBits - 1) / WordBits] = {};
};

using KeyBits = Bitmap<KEY_CNT>;
using AxisBits = Bitmap<ABS_CNT>;
constexpr int BatchSize = 32;
using EventBatch = std::array<input_event, BatchSize>;

// Return an event count, zero when drained, or a negative errno on failure.
int readEvents(int descriptor, EventBatch& events);
bool discardEvents(int descriptor);
}
