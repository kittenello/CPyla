#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace spawn_health {
enum class Side { unknown, teammate, enemy };

inline Side read(const std::uint8_t *rgb, std::size_t stride, int cols, int rows, double left, double top,
                 double width, double height) {
    const auto pixel = [](double position, int limit) {
        return static_cast<int>(std::lround(std::clamp(position, 0.0, 1.0) * limit));
    };
    const int firstX = pixel(left + width * .06, cols);
    const int lastX = pixel(left + width * .94, cols);
    const int firstY = pixel(top + height * .02, rows);
    const int lastY = pixel(top + height * .23, rows);
    int enemyRun = 0, teammateRun = 0;
    for (int y = firstY; y < lastY; ++y) {
        const auto *line = rgb + y * stride;
        int enemy = 0, teammate = 0;
        for (int x = firstX; x < lastX; ++x) {
            const int r = line[x * 3], g = line[x * 3 + 1], b = line[x * 3 + 2];
            enemy = r >= 145 && r >= g + 55 && r >= b + 42 ? enemy + 1 : 0;
            teammate = b >= 125 && g >= 100 && g >= r + 52 && b >= r + 55 ? teammate + 1 : 0;
            enemyRun = std::max(enemyRun, enemy);
            teammateRun = std::max(teammateRun, teammate);
        }
    }
    const int minimumRun = std::max(3, (lastX - firstX + 24) / 25);
    if (teammateRun >= minimumRun && teammateRun >= 2 * enemyRun)
        return Side::teammate;
    if (enemyRun >= minimumRun && enemyRun >= 2 * teammateRun)
        return Side::enemy;
    return Side::unknown;
}
}
