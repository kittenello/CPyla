#pragma once
#include "core.hpp"
#include <cstring>

struct RecentBattleFrame {
    cv::Mat pixels;
    double received = -1;

    bool repeated(const cv::Mat &rgb, double timestamp) const {
        const double age = timestamp - received;
        if (pixels.empty() || age <= 0 || age >= .075 || pixels.size() != rgb.size() ||
            pixels.type() != rgb.type())
            return false;
        const auto bytes = rgb.cols * rgb.elemSize();
        for (int y = 0; y < rgb.rows; ++y)
            if (std::memcmp(rgb.ptr(y), pixels.ptr(y), bytes))
                return false;
        return true;
    }
};
