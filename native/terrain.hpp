#pragma once
#include "core.hpp"

inline cv::Mat1b terrainMask(const uint8_t *ids, const float *confidence, int width, int height, int stride,
                             float cutoff) {
    cv::Mat1b result(height, width);
    const float lower = std::max(.35f, cutoff - .15f);
    const auto supported = [&](int x, int y, uint8_t tile) {
        int count = 0;
        for (int row = std::max(0, y - 1); row <= std::min(height - 1, y + 1); ++row)
            for (int col = std::max(0, x - 1); col <= std::min(width - 1, x + 1); ++col) {
                const int k = row * stride + col;
                if (ids[k] == tile && confidence[k] >= cutoff && ++count == 3)
                    return true;
            }
        return false;
    };
    for (int y = 0; y < height; ++y) {
        auto dst = result.ptr<uint8_t>(y);
        for (int x = 0; x < width; ++x) {
            const int k = y * stride + x;
            const auto tile = ids[k];
            const bool boundary =
                tile == int(Tile::water) || tile == int(Tile::bush) || tile == int(Tile::gas);
            const bool accept = tile == int(Tile::outOfBounds) || confidence[k] >= cutoff ||
                                (boundary && confidence[k] >= lower && supported(x, y, tile));
            dst[x] = accept ? tile : 0;
        }
    }
    return result;
}
