#include "evdev.h"

#include <cerrno>
#include <unistd.h>

int Evdev::readEvents(int descriptor, EventBatch& events) {
    ssize_t bytes;
    do {
        bytes = ::read(descriptor, events.data(), events.size() * sizeof(input_event));
    } while (bytes < 0 && errno == EINTR);
    if (bytes < 0) {
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -errno;
    }
    if (bytes == 0) {
        return -ENODEV;
    }
    if (bytes % sizeof(input_event) != 0) {
        return -EIO;
    }
    return static_cast<int>(bytes / sizeof(input_event));
}

bool Evdev::discardEvents(int descriptor) {
    EventBatch events;
    int count;
    do {
        count = readEvents(descriptor, events);
    } while (count > 0);
    return count == 0;
}
