#include "platformarguments.h"

namespace {
// Flags accumulate across repeated options. For a setting, the first
// explicit assignment wins, including an empty value.
bool enabled(const QStringList& arguments, const QString& name) {
    return arguments.contains(name) || arguments.contains(name + QStringLiteral("=1"));
}

QString firstValue(const QStringList& arguments, const QString& name) {
    const QString prefix = name + QLatin1Char('=');
    for (const auto& argument : arguments) {
        if (argument.startsWith(prefix)) {
            return argument.mid(prefix.size());
        }
    }
    return {};
}

bool parsePalette(const QString& value, int& result, QString& error) {
    if (value.isEmpty()) {
        return true;
    }
    bool valid = false;
    result = value.toInt(&valid);
    if (!valid || !PlatformOptions::validPaletteLevels(result)) {
        error = QStringLiteral("palette must be disabled (0) or contain 2 to 256 levels");
        return false;
    }
    return true;
}

bool parseRotation(const QString& value, StartupRotation& result, QString& error) {
    const QString rotation = value.toLower();
    if (rotation.isEmpty()) {
        return true;
    }
    if (rotation == QStringLiteral("portrait")) {
        result = StartupRotation::Portrait;
    } else if (rotation == QStringLiteral("cw") || rotation == QStringLiteral("landscape")) {
        result = StartupRotation::Clockwise;
    } else if (rotation == QStringLiteral("ud")) {
        result = StartupRotation::UpsideDown;
    } else if (rotation == QStringLiteral("ccw")) {
        result = StartupRotation::CounterClockwise;
    } else {
        error = QStringLiteral("unsupported rotation: ") + value;
        return false;
    }
    return true;
}

}

bool PlatformOptions::parse(
    const QStringList& arguments, PlatformOptions& options, QString& error) {
    error.clear();
    PlatformOptions parsed;
    if (!parsePalette(
            firstValue(arguments, QStringLiteral("palette")), parsed.paletteLevels, error) ||
        !parseRotation(firstValue(arguments, QStringLiteral("rotation")), parsed.rotation, error)) {
        return false;
    }

    parsed.debug = enabled(arguments, QStringLiteral("debug"));
    parsed.touch.debug = parsed.debug || enabled(arguments, QStringLiteral("touch_debug"));
    parsed.touch.device = firstValue(arguments, QStringLiteral("touchscreen_device"));
    parsed.touch.transformExplicit =
        enabled(arguments, QStringLiteral("touchscreen_transform_explicit"));
    parsed.touch.swapXY = enabled(arguments, QStringLiteral("touchscreen_swap_xy"));
    parsed.touch.invertX = enabled(arguments, QStringLiteral("touchscreen_invert_x"));
    parsed.touch.invertY = enabled(arguments, QStringLiteral("touchscreen_invert_y"));
    options = parsed;
    return true;
}
