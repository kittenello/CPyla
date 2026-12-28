#include <algorithm>
#include <array>
#include <cmath>
#include <pybind11/numpy.h>
#include <pybind11/stl.h>
namespace py = pybind11;
using Row = std::array<float, 6>;
using Image = py::array_t<unsigned char, py::array::c_style | py::array::forcecast>;
using Scores = py::array_t<float, py::array::c_style | py::array::forcecast>;

static std::vector<Row> terrain(Image ids, Scores scores, int width, int height, int sx, int sy,
                                std::vector<int> mapping, std::vector<float> thresholds, int border) {
    if (ids.ndim() != 2 || scores.ndim() != 2 || ids.shape(0) != scores.shape(0) ||
        ids.shape(1) != scores.shape(1) || thresholds.size() != mapping.size() || sx <= 0 || sy <= 0 ||
        ids.size() > 16000000 || !ids.size())
        throw std::invalid_argument("invalid terrain");
    int w = int(ids.shape(1)), h = int(ids.shape(0));
    const auto *labels = ids.data();
    const float *conf = scores.data();
    py::gil_scoped_release release;
    std::vector<unsigned char> seen(w * h);
    std::vector<int> pixels;
    int cols = (w + sx - 1) / sx, rows = (h + sy - 1) / sy;
    struct Cell {
        int x0 = INT_MAX, y0 = INT_MAX, x1 = 0, y1 = 0, count = 0;
        double sum = 0;
    };
    std::vector<Cell> cells(mapping.size() * cols * rows);
    for (int i = 0; i < w * h; ++i) {
        int id = labels[i];
        if (seen[i] || id >= mapping.size() || mapping[id] < 0 || conf[i] < thresholds[id])
            continue;
        seen[i] = 1;
        pixels.clear();
        pixels.push_back(i);
        double total = 0;
        for (size_t j = 0; j < pixels.size(); ++j) {
            int k = pixels[j], x = k % w, y = k / w;
            total += conf[k];
            for (int v = std::max(0, y - 1); v <= std::min(h - 1, y + 1); ++v)
                for (int u = std::max(0, x - 1); u <= std::min(w - 1, x + 1); ++u) {
                    int q = v * w + u;
                    if (!seen[q] && labels[q] == id && conf[q] >= thresholds[id]) {
                        seen[q] = 1;
                        pixels.push_back(q);
                    }
                }
        }
        if (id != border && (pixels.size() < .0006 * w * h || total < .8 * pixels.size()))
            continue;
        for (int k : pixels) {
            int x = k % w, y = k / w;
            auto &cell = cells[(id * rows + y / sy) * cols + x / sx];
            cell.x0 = std::min(cell.x0, x);
            cell.y0 = std::min(cell.y0, y);
            cell.x1 = std::max(cell.x1, x + 1);
            cell.y1 = std::max(cell.y1, y + 1);
            cell.count++;
            cell.sum += conf[k];
        }
    }
    std::vector<Row> out;
    double rx = double(width) / w, ry = double(height) / h;
    for (size_t i = 0; i < cells.size(); ++i) {
        auto &c = cells[i];
        if (c.count)
            out.push_back({float(int(c.x0 * rx)), float(int(c.y0 * ry)),
                           float(std::min(double(width), std::ceil(c.x1 * rx))),
                           float(std::min(double(height), std::ceil(c.y1 * ry))), float(c.sum / c.count),
                           float(mapping[i / (rows * cols)])});
    }
    return out;
}

static float area(const Row &r) { return (r[2] - r[0]) * (r[3] - r[1]); }
static std::vector<Row> pose(Scores raw, int classes, int points, float threshold, bool end) {
    int channels = (end ? 6 : 4 + classes) + points;
    if (raw.ndim() != 3 || raw.shape(0) != 1 || classes < 1 || points < 0 ||
        (raw.shape(1) != channels && raw.shape(2) != channels))
        throw std::invalid_argument("invalid pose output");
    bool transposed = raw.shape(2) != channels;
    int n = int(raw.size() / channels);
    const auto *data = raw.data();
    py::gil_scoped_release release;
    std::vector<Row> candidates, kept;
    for (int i = 0; i < n; ++i) {
        auto at = [&](int c) { return data[transposed ? c * n + i : i * channels + c]; };
        float score = at(4), id = end ? at(5) : 0;
        if (!end)
            for (int j = 1; j < classes; ++j)
                if (at(4 + j) > score) {
                    score = at(4 + j);
                    id = float(j);
                }
        if (!(score >= threshold))
            continue;
        Row r = {at(0), at(1), at(2), at(3), score, id};
        if (!end) {
            r[0] -= at(2) / 2;
            r[1] -= at(3) / 2;
            r[2] = at(0) + at(2) / 2;
            r[3] = at(1) + at(3) / 2;
        }
        if (r[2] > r[0] && r[3] > r[1] && std::ranges::all_of(r, [](float a) { return std::isfinite(a); }))
            candidates.push_back(r);
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](auto &a, auto &b) { return a[5] != b[5] ? a[5] < b[5] : a[4] > b[4]; });
    for (auto &r : candidates) {
        bool skip = false;
        if (!end)
            for (auto &k : kept) {
                if (k[5] != r[5])
                    continue;
                float intersection = std::max(0.f, std::min(k[2], r[2]) - std::max(k[0], r[0])) *
                                     std::max(0.f, std::min(k[3], r[3]) - std::max(k[1], r[1]));
                if (intersection > .6f * (area(k) + area(r) - intersection + 1e-6f)) {
                    skip = true;
                    break;
                }
            }
        if (!skip)
            kept.push_back(r);
    }
    return kept;
}

void vision(py::module_ &m) {
    m.def("terrain", &terrain);
    m.def("pose", &pose);
}
