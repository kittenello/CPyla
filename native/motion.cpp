#include <algorithm>
#include <array>
#include <cmath>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include <queue>
namespace py = pybind11;
using Vec = std::array<double, 2>;
using Box = std::array<double, 4>;

static Vec intercept(Vec offset, Vec velocity, double speed, double latency) {
    if (speed <= 0 || !std::isfinite(speed))
        return offset;
    latency = std::clamp(latency, 0., .4);
    for (int i = 0; i < 2; ++i)
        offset[i] += velocity[i] * latency;
    double a = velocity[0] * velocity[0] + velocity[1] * velocity[1] - speed * speed;
    double b = 2 * (offset[0] * velocity[0] + offset[1] * velocity[1]);
    double c = offset[0] * offset[0] + offset[1] * offset[1], disc = b * b - 4 * a * c;
    if (disc < 0)
        return offset;
    double t = 1e9;
    if (std::abs(a) < 1e-6) {
        if (b < 0)
            t = -c / b;
    } else
        for (double sign : {-1., 1.}) {
            double root = (-b + sign * std::sqrt(disc)) / (2 * a);
            if (root > 0)
                t = std::min(t, root);
        }
    if (t < 1e9)
        for (int i = 0; i < 2; ++i)
            offset[i] += velocity[i] * std::min(t, .75);
    return offset;
}

static Vec route(Vec p, Vec desired, double radius, const std::vector<Box> &walls, int width, int height) {
    double n = std::hypot(desired[0], desired[1]);
    if (n < 1 || radius <= 0 || walls.empty())
        return desired;
    constexpr int side = 25, mid = side / 2, start = mid * side + mid;
    double step = std::max(3., radius * .65);
    auto clear = [&](double x, double y) {
        if (x < 0 || y < 0 || x >= width || y >= height)
            return false;
        for (auto [l, t, r, b] : walls) {
            double dx = std::max({l - x, x - r, 0.}), dy = std::max({t - y, y - b, 0.});
            if (dx * dx + dy * dy < radius * radius)
                return false;
        }
        return true;
    };
    double ux = desired[0] / n, uy = desired[1] / n;
    bool blocked = false;
    for (int k = 1; k <= 6; k++)
        if (!clear(p[0] + ux * k * step / 2, p[1] + uy * k * step / 2))
            blocked = true;
    if (!blocked)
        return desired;
    auto h = [&](int i) { return std::hypot(i % side - mid - ux * 8, i / side - mid - uy * 8); };
    std::array<double, side * side> dist;
    dist.fill(1e8);
    dist[start] = 0;
    std::array<int, side * side> first{}, pass{};
    pass.fill(-1);
    auto open = [&](int i) {
        if (pass[i] < 0)
            pass[i] = clear(p[0] + (i % side - mid) * step, p[1] + (i / side - mid) * step);
        return pass[i];
    };
    using Entry = std::pair<double, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
    queue.emplace(h(start), start);
    int best = start;
    while (!queue.empty()) {
        auto [cost, i] = queue.top();
        queue.pop();
        if (cost > dist[i] + h(i) + 1e-6)
            continue;
        if (h(i) + .15 * dist[i] < h(best) + .15 * dist[best])
            best = i;
        if (h(i) < .72) {
            best = i;
            break;
        }
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                int x = i % side + dx, y = i / side + dy;
                if (x < 0 || x >= side || y < 0 || y >= side || (!dx && !dy))
                    continue;
                int k = y * side + x;
                double d = dist[i] + std::hypot(dx, dy);
                if (d >= dist[k] || !open(k))
                    continue;
                if (dx && dy && (!open(i + dx) || !open(i + dy * side)))
                    continue;
                dist[k] = d;
                first[k] = i == start ? k : first[i];
                queue.emplace(d + h(k), k);
            }
    }
    if (best == start)
        return desired;
    int j = first[best];
    double x = j % side - mid, y = j / side - mid, s = n / std::hypot(x, y);
    return {x * s, y * s};
}
void motion(py::module_ &m) {
    m.def("route", &route, py::call_guard<py::gil_scoped_release>());
    m.def("intercept", &intercept);
}
