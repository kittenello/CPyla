#include "terrain.hpp"

namespace {
cv::Mat1b reference(const cv::Mat1b &ids, const cv::Mat1f &score, float cutoff) {
    cv::Mat1b mask = cv::Mat1b::zeros(ids.size());
    ids.copyTo(mask, (ids == int(Tile::outOfBounds)) | (score >= cutoff));
    cv::Mat1b uncertain = cv::Mat1b::zeros(ids.size());
    ids.copyTo(uncertain, (mask == 0) & (score >= std::max(.35f, cutoff - .15f)));
    for (const auto tile : {Tile::water, Tile::bush, Tile::gas}) {
        cv::Mat1b neighbors = mask == int(tile);
        neighbors /= 255;
        cv::boxFilter(neighbors, neighbors, CV_8U, {3, 3}, {-1, -1}, false, cv::BORDER_CONSTANT);
        mask.setTo(int(tile), (neighbors >= 3) & (uncertain == int(tile)));
    }
    return mask;
}
} // namespace

void terrainContracts() {
    cv::RNG rng(156);
    size_t cells = 0;
    for (const auto size :
         {cv::Size(1, 1), cv::Size(1, 31), cv::Size(31, 1), cv::Size(83, 91), cv::Size(832, 468)})
        for (const auto cutoff : {.2f, .35f, .5f, .6f, .85f, 1.f}) {
            cv::Mat1b classes(size.height + 2, size.width + 3);
            cv::Mat1f scores(classes.size());
            rng.fill(classes, cv::RNG::UNIFORM, 0, 15);
            rng.fill(scores, cv::RNG::UNIFORM, 0.f, 1.f);
            for (int i = 0; i < classes.rows; ++i)
                for (int x = 0; x < classes.cols; ++x) {
                    if (x % 10 == 0)
                        scores(i, x) = cutoff;
                    if (i % 7 == 0)
                        scores(i, x) = std::max(.35f, cutoff - .15f);
                    if (i >= classes.rows / 2)
                        classes(i, x) = int(std::array{Tile::gas, Tile::water, Tile::bush}[(x / 8) % 3]);
                }
            const cv::Rect roi(1, 1, size.width, size.height);
            auto actual = terrainMask(classes.ptr(1) + 1, scores.ptr<float>(1) + 1, size.width, size.height,
                                      classes.cols, cutoff);
            check(cv::countNonZero(actual != reference(classes(roi), scores(roi), cutoff)) == 0,
                  "terrain postprocessing mismatch");
            cells += actual.total();
        }
    std::cout << "Terrain reference: " << cells << " cells matched\n";
}
