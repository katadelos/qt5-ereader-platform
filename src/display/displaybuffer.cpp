#include "displaybuffer.h"

#include "platformarguments.h"

#include <QPainter>
#include <cstring>

bool DisplayBuffer::reset(bool inverted) {
    QImage output = m_framebuffer.snapshot(inverted);
    QImage shadow = output.copy();
    if (output.isNull() || shadow.isNull()) {
        return false;
    }
    m_output = output;
    m_shadow = shadow;
    return true;
}

bool DisplayBuffer::resetShadow(bool inverted) {
    QImage shadow = m_framebuffer.snapshot(inverted);
    if (shadow.isNull() || shadow.size() != m_output.size() ||
        shadow.format() != m_output.format()) {
        return false;
    }
    m_shadow = shadow;
    return true;
}

bool DisplayBuffer::configurePalette(int levels) {
    if (!PlatformOptions::validPaletteLevels(levels)) {
        return false;
    }
    m_paletteLevels = levels;
    if (levels == 0) {
        m_paletteLut.clear();
        return true;
    }

    constexpr int MaximumGray = PlatformOptions::GrayscaleLevels - 1;
    const int steps = levels - 1;
    m_paletteLut.resize(PlatformOptions::GrayscaleLevels);
    for (int value = 0; value <= MaximumGray; ++value) {
        const int index = (value * steps + MaximumGray / 2) / MaximumGray;
        m_paletteLut[value] = static_cast<quint8>((index * MaximumGray + steps / 2) / steps);
    }
    return true;
}

void DisplayBuffer::composeOutput(const QRegion& region) {
    const QRegion clippedRegion = region.intersected(geometry());
    if (m_output.format() == QImage::Format_Grayscale8) {
        // Qt still composes glyphs and SVG alpha masks in opaque RGB32.
        // Use QPainter's same qGray conversion without its generic raster
        // pipeline, folding the optional output palette into this pass.
        const quint8* palette = m_paletteLut.isEmpty() ? nullptr : m_paletteLut.constData();
        for (const QRect& rect : clippedRegion) {
            for (int row = rect.top(); row <= rect.bottom(); ++row) {
                const QRgb* source = reinterpret_cast<const QRgb*>(m_composite.constScanLine(row));
                uchar* destination = m_output.scanLine(row);
                for (int column = rect.left(); column <= rect.right(); ++column) {
                    const int gray = qGray(source[column]);
                    destination[column] = (palette != nullptr) ? palette[gray] : gray;
                }
            }
        }
        return;
    }

    QPainter blitter(&m_output);
    blitter.setCompositionMode(QPainter::CompositionMode_Source);
    for (const QRect& rect : clippedRegion) {
        blitter.drawImage(rect, m_composite, rect);
    }
}

QRect DisplayBuffer::refreshableRegion(const QRect& region) const {
    const QRect clipped = region.intersected(geometry());
    if (clipped.isEmpty()) {
        return {};
    }

    // MTK Kobo drivers can shift or clip unaligned updates. Expand outwards
    // to the eight-pixel grid before copying, submitting and tracking pixels.
    constexpr int Alignment = 8;
    const int left = (clipped.left() / Alignment) * Alignment;
    const int top = (clipped.top() / Alignment) * Alignment;
    const int right = ((clipped.right() / Alignment) + 1) * Alignment;
    const int bottom = ((clipped.bottom() / Alignment) + 1) * Alignment;
    return QRect(left, top, right - left, bottom - top).intersected(geometry());
}

QRect DisplayBuffer::changedBoundingRect(const QRect& region) const {
    const QRect clipped = region.intersected(geometry());
    if (clipped.isEmpty() || m_output.isNull() || m_shadow.isNull()) {
        return {};
    }

    const int bytesPerPixel = m_output.depth() / 8;
    const int rowBytes = clipped.width() * bytesPerPixel;
    const int offset = clipped.left() * bytesPerPixel;
    QRect bounds;
    for (int row = clipped.top(); row <= clipped.bottom(); ++row) {
        const auto* current = m_output.constScanLine(row) + offset;
        const auto* previous = m_shadow.constScanLine(row) + offset;
        if (std::memcmp(current, previous, static_cast<std::size_t>(rowBytes)) == 0) {
            continue;
        }

        // At least one byte differs. Convert the first and last differing
        // bytes back to whole pixels, including packed RGB formats.
        int first = 0;
        int last = rowBytes - 1;
        while (current[first] == previous[first]) {
            ++first;
        }
        while (current[last] == previous[last]) {
            --last;
        }
        const int left = clipped.left() + first / bytesPerPixel;
        const int right = clipped.left() + last / bytesPerPixel;
        bounds |= QRect(left, row, right - left + 1, 1);
    }
    return bounds;
}

QRegion DisplayBuffer::changedRegion(const QRegion& region) const {
    QRegion changed;
    for (const QRect& rect : region) {
        const QRect bounds = changedBoundingRect(rect);
        if (!bounds.isEmpty()) {
            changed += bounds;
        }
    }
    return changed;
}

void DisplayBuffer::updateShadow(const QRect& region) {
    const int bytesPerPixel = m_output.depth() / 8;
    const int offset = region.left() * bytesPerPixel;
    const auto rowBytes = static_cast<std::size_t>(region.width() * bytesPerPixel);
    for (int row = region.top(); row <= region.bottom(); ++row) {
        std::memcpy(
            m_shadow.scanLine(row) + offset, m_output.constScanLine(row) + offset, rowBytes);
    }
}

int DisplayBuffer::copyOutputToFramebuffer(const QRegion& region, bool inverted) {
    return m_framebuffer.write(m_output, region, inverted);
}
