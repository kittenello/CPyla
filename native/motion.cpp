#include "core.hpp"
#include "tactics.hpp"
#include <cstring>
V Transform::screen(V p) const {
    double a = p.x / 1920, b = p.y / 1080;
    for (int k = 0; k < rotation; k++) {
        double tmp = a;
        a = 1 - b;
        b = tmp;
    }
    return {left + a * (width - 2 * left), top + b * (height - 2 * top)};
}
V Transform::game(V p) const {
    double a = (p.x - left) / (width - 2 * left), b = (p.y - top) / (height - 2 * top);
    for (int k = 0; k < rotation; k++) {
        double tmp = a;
        a = b;
        b = 1 - tmp;
    }
    return {a * 1920, b * 1080};
}
bool Scene::nearTile(V point, Tile tile, double radius) const {
    if (terrain.empty())
        return false;
    const double sx = terrain.cols / 1920., sy = terrain.rows / 1080.;
    const cv::Rect area(cv::Point(cvFloor((point.x - radius) * sx), cvFloor((point.y - radius) * sy)),
                        cv::Point(cvCeil((point.x + radius) * sx) + 1, cvCeil((point.y + radius) * sy) + 1));
    const auto crop = area & cv::Rect(0, 0, terrain.cols, terrain.rows);
    for (int y = crop.y; y < crop.y + crop.height; ++y)
        if (std::memchr(terrain.ptr(y) + crop.x, int(tile), crop.width))
            return true;
    return false;
}
static bool solidTile(Tile c, bool shot, bool avoidGas) {
    return c == Tile::wall || c == Tile::indestructibleWall || c == Tile::outOfBounds || c == Tile::unknown ||
           (!shot && (c == Tile::ropeFence || c == Tile::water || c == Tile::damage || (avoidGas && c == Tile::gas)));
}
bool Scene::blocked(V from, V to, bool shot, double radius, bool avoidGas) const {
    if (!shot && avoidGas && (!activeHazards.empty() || !hazards.empty()) && hazardous(from, to, radius))
        return true;
    if (terrain.empty())
        return false;
    double sx = terrain.cols / 1920., sy = terrain.rows / 1080.;
    const double scale = std::max(sx, sy);
    const V delta = to - from;
    const int steps = std::max(1, int(std::ceil(len(delta) * scale)));
    const int r = shot ? 1 : int(std::ceil(radius * scale));
    if (r >= terrain.cols || r >= terrain.rows)
        return true;
    std::array<int, 33> smallDisk{};
    vector<int> largeDisk;
    int *disk = smallDisk.data();
    if (r >= int(smallDisk.size())) {
        largeDisk.resize(r + 1);
        disk = largeDisk.data();
    }
    for (int y = 0; y <= r; ++y)
        disk[y] = int(std::sqrt(double(r) * r - double(y) * y));
    for (int k = 0; k <= steps; k++) {
        V p = from + delta * (double(k) / steps);
        int cx = cvFloor(p.x * sx), cy = cvFloor(p.y * sy);
        if (cx < r || cy < r || cx + r >= terrain.cols || cy + r >= terrain.rows)
            return true;
        for (int y = -r; y <= r; y++) {
            auto row = terrain.ptr<uchar>(cy + y) + cx;
            const int half = disk[std::abs(y)];
            for (int x = -half; x <= half; x++) {
                if (solidTile(Tile(row[x]), shot, avoidGas))
                    return true;
            }
        }
    }
    return false;
}
static bool clearEscape(const Scene &scene, V from, V step, bool avoidGas = true) {
    if (!scene.blocked(from, from + step, false, 22, avoidGas))
        return true;
    if (!scene.blocked(from, from, false, 22, avoidGas) || scene.blocked(from, from, false, 0, avoidGas) ||
        scene.blocked(from + step, from + step, false, 22, avoidGas))
        return false;
    V previous = from;
    for (int i = 1; i <= 8; ++i) {
        V next = from + step * (i / 8.);
        if (scene.blocked(previous, next, false, 22. * (i - 1) / 8, avoidGas))
            return false;
        previous = next;
    }
    return true;
}

static V fallbackRoute(const Scene &scene, V from, V desired) {
    const V forward = norm(desired, 1);
    const V side(-forward.y, forward.x);
    constexpr double diagonal = .7071067811865475;
    for (const V dir : {diagonal * (forward + side), diagonal * (forward - side), side, -side,
                        diagonal * (side - forward), diagonal * (-side - forward), -forward, forward}) {
        for (double distance : {104., 60.})
            if (const V step = dir * distance; clearEscape(scene, from, step))
                return step;
    }
    return {};
}

V Scene::gasDirection(V player) const {
    V direction;
    if (terrain.empty())
        return direction;
    for (int y = -120; y <= 120; y += 8)
        for (int x = -120; x <= 120; x += 8) {
            const int u = cvFloor((player.x + x) * terrain.cols / 1920.);
            const int w = cvFloor((player.y + y) * terrain.rows / 1080.);
            if (u >= 0 && u < terrain.cols && w >= 0 && w < terrain.rows &&
                terrain(w, u) == int(Tile::gas))
                direction -= V(x, y);
        }
    return direction;
}

static V escapeGas(const Scene &scene, V from) {
    V outward = norm(scene.gas, 1);
    if (auto zone = std::ranges::min_element(scene.activeHazards, {},
                                             [&](const Hazard &z) { return len(from - z.point) - z.radius; });
        zone != scene.activeHazards.end() && len(from - zone->point) <= zone->radius + 22)
        outward += norm(from - zone->point, 1);
    outward = len(outward) > .01 ? norm(outward, 1) : V(0, 1);
    for (double distance : {72., 120., 192., 288., 384.}) {
        for (int i = 0; i < 16; ++i) {
            double angle = ((i + 1) / 2) * (i % 2 ? 1 : -1) * (CV_PI / 8);
            V direction(outward.x * std::cos(angle) - outward.y * std::sin(angle),
                        outward.x * std::sin(angle) + outward.y * std::cos(angle));
            const auto goal = from + direction * distance;
            if (scene.carryingBall && scene.headsToGoal(from, direction * distance))
                continue;
            if (std::ranges::any_of(scene.activeHazards, [&](const Hazard &zone) {
                    V delta = zone.point - from;
                    double along = std::clamp(delta.dot(direction), 0., distance);
                    return along > 0 && len(delta - direction * along) <= zone.radius + 22;
                }))
                continue;
            if (!scene.blocked(goal, goal) && clearEscape(scene, from, direction * distance, false))
                return direction * std::min(distance, 100.);
        }
    }
    return {};
}

static V safeSoloDirection(const Scene &s, V me, V prior, const BattleStrategy &strategy) {
    V inward{};
    for (int i = 0; i < 16; ++i) {
        const V axis(std::cos(i * CV_PI / 8), std::sin(i * CV_PI / 8));
        for (double r : {95., 175., 255., 335.}) {
            if (s.nearTile(me + axis * r, Tile::gas, 42)) {
                inward -= axis * (410 - r);
                break;
            }
        }
    }
    inward = len(s.gas) > 1 ? norm(s.gas, 1) : norm(inward, 1);
    V best{};
    double score = -1e9;
    for (int i = 0; i < 16; ++i) {
        const V axis(std::cos(i * CV_PI / 8), std::sin(i * CV_PI / 8));
        const V next = me + axis * 100;
        if (!clearEscape(s, me, axis * 100) || s.nearTile(next, Tile::gas, 60))
            continue;
        double value = 84 * axis.dot(inward) + 32 * axis.dot(prior) - 48 * strategy.risk(next);
        if (s.nearTile(next, Tile::bush, 24))
            value += 30;
        if (s.nearTile(next, Tile::gas, 120))
            value -= 85;
        for (double r : {180., 270.}) {
            const auto goal = me + axis * r;
            if (s.blocked(next, goal) || s.nearTile(goal, Tile::gas, 75))
                break;
            value += 23;
        }
        if (value > score) {
            score = value;
            best = axis;
        }
    }
    return best;
}

static V exploreRoute(const Scene &scene, V from, V preferred, V prior) {
    const V forward = norm(preferred, 1);
    const V side(-forward.y, forward.x);
    constexpr double diagonal = .7071067811865475;
    V best;
    double score = 0;
    for (const V dir : {forward, diagonal * (forward + side), diagonal * (forward - side), side, -side,
                        diagonal * (side - forward), diagonal * (-side - forward), -forward}) {
        double clearance = 0;
        for (double distance : {72., 120., 192., 264.}) {
            if (scene.blocked(from, from + dir * distance))
                break;
            clearance = distance;
        }
        double quality = clearance + 24 * dir.dot(forward);
        if (len(prior) > .5) {
            const double alignment = dir.dot(prior);
            quality += 65 * alignment - (alignment < -.5 ? 105 : 0);
        }
        if (clearance > 0 && quality > score) {
            best = dir * 100;
            score = quality;
        }
    }
    return best;
}

static V findFiringPosition(const Scene &scene, V from, V enemy, double range, double keepDistance) {
    const V forward = norm(enemy - from, 1);
    const V side(-forward.y, forward.x);
    V best;
    double bestCost = INFINITY;
    for (const V dir : {side, -side, norm(side + forward, 1), norm(forward - side, 1),
                        norm(side - forward, 1), norm(-side - forward, 1)}) {
        for (const auto distance : {72., 120., 168.}) {
            const auto goal = from + dir * distance;
            const auto remaining = len(enemy - goal);
            if (remaining > range || remaining < keepDistance || !clearEscape(scene, from, goal - from) ||
                scene.blocked(goal, enemy, true))
                continue;
            const bool corner = scene.blocked(goal - norm(goal - from, 36), enemy, true);
            const auto cost = distance - (corner ? 40 : 0) + .35 * std::abs(remaining - .75 * range) -
                              (scene.nearTile(goal, Tile::bush) ? 18 : 0);
            if (cost < bestCost) {
                bestCost = cost;
                best = goal - from;
            }
        }
    }
    return best;
}

static std::optional<V> indirectCover(const Scene &s, V from, V enemy, double range, double safe, V prior) {
    if (s.blocked(from, enemy, true) && !s.blocked(from, from))
        return V{};
    const V ahead = norm(enemy - from, 1), side(-ahead.y, ahead.x);
    std::optional<V> best;
    double bestCost = INFINITY;
    for (V direction : {side, -side, norm(side - ahead, 1), norm(-side - ahead, 1),
                        norm(side + ahead, 1), norm(ahead - side, 1), -ahead}) {
        for (double distance : {72., 120., 168.}) {
            const auto step = direction * distance;
            const auto to = from + step;
            const double remaining = len(to - enemy);
            if (remaining > range || remaining < std::min(safe, len(from - enemy)) ||
                !s.blocked(to, enemy, true) || !clearEscape(s, from, step))
                continue;
            const double alignment = direction.dot(prior);
            const auto cost = distance + .35 * std::abs(remaining - .8 * range) -
                              48 * alignment + (alignment < -.45 ? 60 : 0);
            if (cost < bestCost) {
                bestCost = cost;
                best = step;
            }
        }
    }
    return best;
}

static V findCover(const Scene &scene, V from, V preferred, double range) {
    vector<V> threats;
    const double radius = std::clamp(range * .85, 230., 380.);
    for (const auto &unit : scene.units)
        if (unit.kind == "enemy" && len(unit.p - from) < radius && !scene.blocked(unit.p, from, true))
            threats.push_back(unit.p);
    if (threats.size() < 2)
        return {};
    const auto danger = [&](V point) {
        double score = 0;
        for (const auto threat : threats)
            if (!scene.blocked(threat, point, true))
                score += std::max(0., radius - len(threat - point));
        return score;
    };
    const V forward = len(preferred) > 1 ? norm(preferred, 1) : norm(from - threats.front(), 1);
    const double initial = danger(from);
    double bestCost = initial - 32;
    V best;
    for (int direction = 0; direction < 12; ++direction) {
        const double angle = (CV_PI / 6) * direction;
        const V step(std::cos(angle), std::sin(angle));
        const auto goal = from + step * 110;
        if (!clearEscape(scene, from, goal - from))
            continue;
        const double cost = danger(goal) - 12 * step.dot(forward) -
                            (scene.nearTile(goal, Tile::bush) ? 10 : 0);
        if (cost < bestCost) {
            bestCost = cost;
            best = goal - from;
        }
    }
    return best;
}

bool Scene::headsToGoal(V from, V step) const {
    if (ownGoal) {
        const auto toGoal = *ownGoal - from;
        if (std::abs(step.y) > 1e-6) {
            const double crossing = toGoal.y / step.y;
            if (crossing >= 0 && crossing <= 1 && std::abs(step.x * crossing - toGoal.x) < 365)
                return true;
        }
        if (toGoal.dot(step) > 0 && len(step - toGoal) + 1 < len(toGoal))
            return true;
    }
    return ballGame && step.y > 1;
}

static V healingRetreat(const Scene &scene, const Tracker &tracks, V from, V previous, double t,
                        bool carrying, bool &trapped) {
    struct Threat {
        V point;
        double distance;
        double weight;
    };
    vector<Threat> threats;
    for (const auto &u : tracks.last) {
        if (u.kind != "enemy" && u.kind != "enemy_spawnable")
            continue;
        const double age = t - u.seen, distance = len(u.p - from);
        if (distance > 720 || age < 0 || age > .8 || (age > .42 && !scene.nearTile(u.p, Tile::bush, 45)))
            continue;
        threats.push_back({u.p, distance, std::max(.25, 1. - age)});
    }
    if (threats.empty())
        return {};
    struct Exposure {
        double score = 0;
        double covered = 0;
        int visible = 0;
    };
    const auto danger = [&](V point) {
        Exposure result;
        for (auto &enemy : threats) {
            double distance = len(enemy.point - point);
            result.score += enemy.weight * 1.5 * std::max(0., 215 - distance);
            if (scene.blocked(enemy.point, point, true))
                result.covered += enemy.weight;
            else if (distance < 565) {
                ++result.visible;
                result.score += enemy.weight * (565 - distance);
            }
        }
        return result;
    };
    const auto initial = danger(from);
    const auto nearest = std::ranges::min_element(threats, {}, &Threat::distance)->distance;
    if (initial.score < 15 && nearest >= 470)
        return {};
    trapped = true;
    const auto safeStep = [&](V step) {
        if (carrying && scene.headsToGoal(from, step))
            return false;
        auto at = from + step;
        if (at.x < 22 || at.x >= 1898 || at.y < 22 || at.y >= 1058)
            return false;
        for (auto &enemy : threats) {
            const V offset = enemy.point - from;
            const double ratio = std::clamp(offset.dot(step) / std::max(step.dot(step), 1.), 0., 1.);
            if (enemy.distance < 540 && len(offset - step * ratio) + 12 < enemy.distance)
                return false;
        }
        return true;
    };
    const bool inBush = scene.nearTile(from, Tile::bush, 24);
    const bool pinned = scene.mode.ends_with("showdown") && nearest < 340 && len(previous) > .5;
    const auto cost = [&](V step, Exposure after) {
        const bool unknownBush = !inBush && (scene.nearTile(from + step, Tile::bush, 38) ||
                                             scene.nearTile(from + step * .5, Tile::bush, 24));
        const double alignment = norm(step, 1).dot(previous);
        const double turn = pinned ? 85 * (1 - alignment) + (alignment < -.5 ? 90 : 0) : 0;
        return after.score + .12 * len(step) + 95 * after.visible - 65 * after.covered -
               13 * alignment + (unknownBush ? 90. : 0.) + turn;
    };
    V result;
    double best = INFINITY;
    const auto search = [&](std::initializer_list<double> distances, int directions) {
        for (int i = 0; i < directions; ++i) {
            const double angle = i * (2 * CV_PI / directions);
            const V dir(std::cos(angle), std::sin(angle));
            for (double dist : distances) {
                const auto step = dir * dist;
                if (!safeStep(step))
                    break;
                if (!clearEscape(scene, from, step))
                    continue;
                trapped = false;
                double nextNearest = INFINITY;
                for (const auto &threat : threats)
                    nextNearest = std::min(nextNearest, len(threat.point - from - step));
                if (nextNearest <= nearest + 1)
                    continue;
                const auto after = danger(from + step);
                if (initial.score < 15) {
                    if (after.visible > initial.visible || after.score > initial.score + 2)
                        continue;
                    if (nextNearest < nearest + std::min(38., .65 * dist))
                        continue;
                } else if (after.score >= initial.score - 8 ||
                           (dist > 115 && after.visible >= initial.visible)) {
                    continue;
                }
                const double score = cost(step, after) - .18 * (nextNearest - nearest);
                if (score < best) {
                    best = score;
                    result = step;
                }
                if (after.score < 1)
                    break;
            }
        }
    };
    search({75., 115., 175., 245.}, 16);
    if (len(result) < 1 || (pinned && result.dot(previous) < 0))
        search({32., 48., 64.}, 32);
    return result;
}

V route(const Scene &s, V from, V desired) {
    const double distance = len(desired);
    if (distance < 1 || s.terrain.empty())
        return s.hazardous(from, from + desired) ? V{} : desired;
    if (!s.blocked(from, from + desired))
        return desired;
    if (s.blocked(from, from))
        return fallbackRoute(s, from, desired);
    constexpr int stride = 18;
    const int left = cvFloor(from.x / stride), top = cvFloor(from.y / stride);
    const int width = 1 + left + cvFloor((1920 - from.x) / stride);
    const int height = 1 + top + cvFloor((1080 - from.y) / stride);
    if (width <= 0 || height <= 0 || width * height > 7000)
        return {};
    const int start = top * width + left;
    const V goal = from + norm(desired, std::max(distance, 155.));
    const bool goalClear = !s.blocked(goal, goal);
    const double sx = s.terrain.cols / 1920., sy = s.terrain.rows / 1080.;
    const int radius = cvCeil(22 * std::max(sx, sy));
    cv::Mat1b obstacles(s.terrain.size());
    for (int y = 0; y < s.terrain.rows; ++y) {
        const auto *tile = s.terrain.ptr<uchar>(y);
        auto *row = obstacles.ptr<uchar>(y);
        for (int x = 0; x < s.terrain.cols; ++x)
            row[x] = solidTile(Tile(tile[x]), false, true) ? 255 : 0;
    }
    for (const auto &zone : s.activeHazards)
        cv::ellipse(obstacles, {cvRound(zone.point.x * sx), cvRound(zone.point.y * sy)},
                    {cvCeil(zone.radius * sx), cvCeil(zone.radius * sy)}, 0, 0, 360, 255, cv::FILLED);
    cv::Mat1b footprint = cv::Mat1b::zeros(2 * radius + 1, 2 * radius + 1);
    for (int y = -radius; y <= radius; ++y) {
        const int half = int(std::sqrt(double(radius) * radius - double(y) * y));
        footprint.row(y + radius).colRange(radius - half, radius + half + 1).setTo(1);
    }
    cv::dilate(obstacles, obstacles, footprint, {-1, -1}, 1, cv::BORDER_CONSTANT, cv::Scalar(255));
    const auto clear = [&](V a, V b) {
        const V step = b - a;
        const int steps = std::max(1, cvCeil(std::max(std::abs(step.x * sx), std::abs(step.y * sy))));
        for (int i = 0; i <= steps; ++i) {
            const auto p = a + step * (double(i) / steps);
            const int x = cvFloor(p.x * sx), y = cvFloor(p.y * sy);
            if (x < 0 || y < 0 || x >= obstacles.cols || y >= obstacles.rows || obstacles(y, x))
                return false;
        }
        return true;
    };
    auto point = [&](int i) { return from + V(i % width - left, i / width - top) * stride; };
    auto h = [&](int i) { return len(point(i) - goal) / stride; };
    using Entry = std::pair<double, int>;
    std::priority_queue<Entry, vector<Entry>, std::greater<Entry>> open;
    vector<double> dist(width * height, 1e6);
    dist[start] = 0;
    vector<int> parent(width * height);
    open.emplace(h(start), start);
    int best = start;
    bool reached = false, room = false;
    int budget = width * height * 3;
    while (!open.empty() && budget-- > 0) {
        auto [cost, i] = open.top();
        open.pop();
        if (cost > dist[i] + h(i) + 1e-5)
            continue;
        room |= len(point(i) - from) > 155;
        if (h(i) + dist[i] * .05 < h(best) + dist[best] * .05)
            best = i;
        if (h(i) < 1.5 && clear(point(i), goal)) {
            best = i;
            reached = true;
            break;
        }
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int u = i % width + dx, v = i / width + dy;
                if (u < 0 || u >= width || v < 0 || v >= height)
                    continue;
                int j = v * width + u;
                double d = dist[i] + std::hypot(dx, dy);
                if (d >= dist[j] || !clear(point(i), point(j)))
                    continue;
                if (dx && dy &&
                    (!clear(point(i), point(i + dx)) || !clear(point(i), point(i + dy * width))))
                    continue;
                parent[j] = i;
                dist[j] = d;
                open.emplace(d + h(j), j);
            }
    }
    if (!reached && (goalClear || !room))
        return {};
    for (int j = best; j != start; j = parent[j])
        if (!s.blocked(from, point(j)))
            return point(j) - from;
    return fallbackRoute(s, from, desired);
}
std::optional<V> intercept(V pos, V velocity, double speed, double latency, double range) {
    if (!(speed > 0 && std::isfinite(speed) && latency >= 0))
        return {};
    pos += velocity * latency;
    double a = velocity.dot(velocity) - speed * speed, b = 2 * pos.dot(velocity), c = pos.dot(pos),
           disc = b * b - 4 * a * c;
    if (disc < 0 || c < 1e-8)
        return {};
    double t = INFINITY;
    if (std::abs(a) < 1e-8 * speed * speed) {
        if (b < 0)
            t = -c / b;
    } else {
        double q = -.5 * (b + std::copysign(std::sqrt(disc), b));
        for (double root : {q / a, c / q})
            if (root > 0)
                t = std::min(t, root);
    }
    if (!std::isfinite(t) || speed * t > range)
        return {};
    return pos + velocity * t;
}
void Tracker::update(Scene &s, double t, bool smooth, V shift,
                     std::span<const ProjectileObservation *> inferred) {
    struct Pair {
        double cost;
        size_t i, j;
    };
    const auto *observer = s.get("player");
    vector<Pair> pairs;
    pairs.reserve(std::min<size_t>(64, s.units.size() * last.size()));
    for (auto &u : s.units) {
        u.cubeAt = u.cubes >= 0 ? t : -1;
        u.id = 0;
        u.velocity = {};
        u.predictable = true;
        u.invulnerable = false;
        u.rememberedHealth.reset();
        u.healthSeen = u.health ? t : -1;
        u.danger = 0;
        if (u.kind == "enemy" && observer) {
            const auto delta = observer->p - u.p;
            u.danger = std::clamp(1. - len(delta) / 600., 0., 1.);
            if (std::ranges::any_of(s.projectiles, [&](const auto &shot) {
                    const auto ray = shot.point - u.p;
                    return shot.side == ProjectileSide::enemy && len(ray) < 145 && ray.dot(delta) > 0 &&
                           std::abs(shot.axis.dot(norm(delta, 1))) > .88;
                }))
                u.danger = std::min(1., u.danger + .25);
        }
    }
    for (size_t i = 0; i < s.units.size(); i++)
        for (size_t j = 0; j < last.size(); j++) {
            auto &u = s.units[i];
            auto &l = last[j];
            double dt = t - l.seen;
            if (u.kind != l.kind ||
                (!u.identity.empty() && !l.identity.empty() && u.identity != l.identity) || dt <= 0 ||
                dt > .28 || len(u.p - l.p - shift) > 1100 * dt + 42)
                continue;
            double overlap = (u.box & l.box).area() / std::max(1., (u.box | l.box).area());
            pairs.push_back(
                {len(u.p - l.p - shift - l.velocity * dt) + 10 * (1 - overlap) + 6 * (1 - u.confidence), i,
                 j});
        }
    std::sort(pairs.begin(), pairs.end(), [](auto &a, auto &b) { return a.cost < b.cost; });
    vector<bool> used(last.size());
    for (auto &q : pairs) {
        auto &u = s.units[q.i];
        auto &l = last[q.j];
        if (used[q.j] || u.id)
            continue;
        used[q.j] = true;
        u.id = l.id;
        if (u.kind == "enemy") {
            if (!u.appearance.empty() && u.appearance == l.appearance)
                u.matches = std::min(l.matches + 1, 5);
            if (u.bubble && l.bubble && t - l.seen <= .22 && !u.ambiguousHealth && !l.ambiguousHealth)
                u.invulnerable = true;
            if (!u.shielded && !u.health && l.shielded && !l.ambiguousHealth && !u.ambiguousHealth &&
                t - l.seen <= .18 && len(u.p - l.p - shift) <= 65 && l.health)
                u.shielded = true;
            u.ammoEstimate = l.ammoEstimate;
            u.lastVolley = l.lastVolley;
            u.refillAt = l.refillAt;
        }
        if (u.cubes < 0 && l.cubeAt >= 0 && t - l.cubeAt < .6) {
            u.cubes = l.cubes;
            u.cubeAt = l.cubeAt;
        }
        if (!u.health && !u.ambiguousHealth && l.healthSeen >= 0 && t - l.healthSeen <= .35) {
            u.rememberedHealth = l.health ? l.health : l.rememberedHealth;
            u.healthSeen = l.healthSeen;
        }
        auto v = (u.p - l.p - shift) / (t - l.seen);
        if (len(v) > 1100)
            v = norm(v, 1100);
        const bool reversed =
            len(v) > 65 && len(l.velocity) > 65 &&
            norm(v, 1).dot(norm(l.velocity, 1)) < (s.mode.ends_with("showdown") ? .25 : -.5);
        u.predictable = t - l.seen <= .21 && !reversed;
        u.velocity = smooth && v.dot(l.velocity) > 0 && u.predictable ? v * .65 + l.velocity * .35 : v;
    }
    for (auto &u : s.units) {
        if (!u.id)
            u.id = next++;
        u.seen = t;
        u.lastVisibleConfidence = u.confidence;
        if (u.kind == "enemy") {
            if (u.identity.empty() && u.matches >= 1)
                u.identity = u.appearance;
            if (!u.identity.empty()) {
                static const auto catalog = load("cfg/brawlers_info.json");
                if (catalog.contains(u.identity))
                    u.reach = catalog.at(u.identity).value("attack_range", 0.);
            }
            const double reload = u.identity == "stu" ? 1.5 : u.identity == "pam" ? 1.3 : 1.6;
            while (u.refillAt >= 0 && t >= u.refillAt && u.ammoEstimate < 3) {
                u.ammoEstimate++;
                u.refillAt = u.ammoEstimate >= 3 ? -1 : u.refillAt + reload;
            }
            const double burst = u.identity == "pam" ? .92 : .38;
            if (u.lastVolley < 0 || t - u.lastVolley >= burst) {
                for (auto &shot : s.projectiles) {
                    const V ray = shot.point - u.p;
                    if ((shot.side != ProjectileSide::enemy &&
                         std::ranges::find(inferred, &shot) == inferred.end()) ||
                        len(ray) > 175 || len(ray) < 30 || std::abs(norm(ray, 1).dot(shot.axis)) < .8 ||
                        s.blocked(u.p, shot.point, true))
                        continue;
                    if (std::ranges::any_of(s.units, [&](const auto &other) {
                            return &other != &u && other.kind == "enemy" &&
                                   len(other.p - shot.point) < len(ray) + 25;
                        }))
                        continue;
                    u.lastVolley = t;
                    if (u.refillAt < 0)
                        u.refillAt = t + reload;
                    u.ammoEstimate = std::max(0., u.ammoEstimate - 1);
                    break;
                }
            }
            u.reloading = u.ammoEstimate < 1;
        }
    }
    auto memory = s.units;
    for (size_t j = 0; j < last.size(); j++) {
        const auto &previous = last[j];
        if (used[j] || memory.size() >= 64)
            continue;
        const bool enteredCover = previous.kind == "enemy" && s.cameraReliable && previous.predictable &&
                                  len(previous.velocity) > 60 &&
                                  s.nearTile(previous.p + shift + previous.velocity * .12, Tile::bush, 16) &&
                                  !s.blocked(previous.p + shift, previous.p + shift + previous.velocity * .12);
        const double memoryTime = previous.kind != "enemy" ? .18 :
                                  s.nearTile(previous.p + shift, Tile::bush, 32) ? 1.35 :
                                  enteredCover ? .8 : .42;
        if (t - previous.seen < memoryTime) {
            auto ghost = last[j];
            ghost.confidence *= .7;
            if (ghost.kind == "enemy" && t - ghost.seen <= .25 && ghost.predictable) {
                const auto advance = ghost.velocity * std::clamp(t - seenAt, 0., .1);
                const V from = ghost.p + shift;
                const bool behindWall =
                    observer && s.cameraReliable && len(advance) > 1 && s.blocked(observer->p, from, true);
                if ((s.nearTile(from + advance, Tile::bush) || behindWall) &&
                    !s.blocked(from, from + advance, false, behindWall ? 10 : 22)) {
                    ghost.p += advance;
                    ghost.box.x += advance.x;
                    ghost.box.y += advance.y;
                }
            }
            ghost.p += shift;
            ghost.box.x += shift.x;
            ghost.box.y += shift.y;
            memory.push_back(ghost);
        }
    }
    last = std::move(memory);
    seenAt = t;
}
Script parseStyle(string filename, string content) {
    check(leaf(filename) && filename.ends_with(".pyla") && content.size() <= 128 * 1024,
          "Invalid .pyla name or size");
    if (content.starts_with("\xef\xbb\xbf"))
        content.erase(0, 3);
    content = cleanLF(content);
    std::istringstream lines(content);
    string line;
    std::getline(lines, line);
    auto meta = J::parse(line, nullptr, false);
    check(meta.is_object() && meta.contains("name") && meta["name"].is_string(),
          filename + ":1 expected JSON metadata with name");
    auto digest = hash256(content.substr(line.size() + 1));
    auto reg = load("playstyles/registry.json");
    for (auto &[name, item] : reg.items())
        if (item["sha256"] == digest)
            return {name, meta, {}};
    // User programs are a bounded linear list. Never evaluate text or accept unknown syntax.
    Script script{filename, meta, {}};
    int n = 1;
    static const std::regex move(R"(^movement\s*=\s*\(\s*(-?[0-9]{1,3})\s*,\s*(-?[0-9]{1,3})\s*\)$)");
    while (std::getline(lines, line)) {
        n++;
        auto pos = line.find('#');
        if (pos != string::npos)
            line.resize(pos);
        line.erase(line.find_last_not_of(" \t") + 1);
        if (line.empty())
            continue;
        check(line.size() < 256 && script.commands.size() < 64,
              filename + ":" + std::to_string(n) + " instruction limit");
        if (std::regex_match(line, move) || line == "attack()" || line == "use_super()" ||
            line == "use_gadget()" || line == "use_hypercharge()")
            script.commands.push_back(line);
        else
            throw runtime_error(filename + ":" + std::to_string(n) +
                                " unsupported statement. Use movement = (x, y) or a documented action.");
    }
    check(!script.commands.empty(), filename + ":2 empty strategy");
    return script;
}
void Brain::suspend(double t, bool inMatch) {
    if (!inMatch || lastActive < 0 || t - lastActive > .35) {
        const auto preserveHealth = inMatch && healing && healthSeen >= 0 && t >= healthSeen && t - healthSeen <= 3.5;
        const double seen = healthSeen;
        *this = {};
        if (preserveHealth) {
            healing = true;
            healthSeen = seen;
        }
        return;
    }
    centeredSince = -1;
    recoveryAt = -1;
    weakLowAt = -1;
    damageHistory = {};
    forecast = {};
    strategy = {};
    hold = -1;
    watchSince = -1;
    headingAt = -1;
    projectileTracks.clear();
    projectileAt = -1;
    evadeUntil = 0;
}

static bool screened(const Scene &s, V from, V aim, const Object &target) {
    const auto distance = len(aim);
    const V direction = norm(aim, 1);
    return std::ranges::any_of(s.units, [&](const Object &u) {
        if (&u == &target || u.kind != "enemy_spawnable" || u.confidence < .65)
            return false;
        const auto offset = u.p - from;
        const double along = offset.dot(direction);
        const double width = u.box.width > 0 ? std::clamp(.4 * u.box.width, 16., 50.) : 26.;
        return along > 0 && along + 12 < distance && std::abs(offset.cross(direction)) < width;
    });
}

static bool clearApproach(const Scene &s, V from, const Object &target, double range, double reach) {
    const V offset = target.p - from;
    if (!s.playerHealth || *s.playerHealth < .72 || *s.playerHealth > 1 || s.terrain.empty() ||
        len(offset) <= range || len(offset) > reach || reach - len(offset) > range || target.confidence < .65)
        return false;
    const V end = from + norm(offset, reach);
    if (s.blocked(from, end))
        return false;
    for (auto &u : s.units)
        if (&u != &target && (u.kind == "enemy" || u.kind == "enemy_spawnable") &&
            (len(u.p - end) < 280 || len(u.p - target.p) < 280))
            return false;
    return true;
}

Decision Brain::decide(Scene &s, double t, const Script &script, const string &name, const J &info,
                       const J &opts, V camera, double frameAge) {
    Decision d;
    auto p = s.get("player");
    if (!p) {
        d.reason = "player missing";
        suspend(t, true);
        return d;
    }
    if (!s.mapId.empty() && !map.mapId.empty() && s.mapId != map.mapId)
        *this = {};
    if (!s.cameraReliable || len(camera) > 320) {
        camera = {};
        s.cameraReliable = false;
        detourUntil = exploreUntil = escapeUntil = evadeUntil = 0;
        projectileTracks.clear();
        projectileAt = watchSince = headingAt = -1;
        tracks.last.clear();
        target = 0;
        ballGoal.reset();
        scoringGoal.reset();
    }
    map.update(s, camera, t);
    if (lastActive < 0 || t - lastActive > .65) {
        firstActive = t;
        coverSince = patrolUntil = -1;
        patrolDirection = {};
        nextMovementRetry = t + .10;
        motionSince = centeredSince = -1;
        motionAccepted = false;
    }
    lastActive = t;
    vector<const ProjectileObservation *> inferred;
    const double sampleGap = t - projectileAt;
    if (sampleGap >= .015 && sampleGap <= .24) {
        for (auto &shot : s.projectiles) {
            if (shot.side != ProjectileSide::unknown)
                continue;
            for (const auto &prior : projectileTracks) {
                if (!prior.fromEnemy || prior.fromAlly || prior.observations < 2)
                    continue;
                V projected = prior.sample.point + camera + prior.velocity * sampleGap;
                if (len(projected - shot.point) < 22 &&
                    std::abs(shot.axis.dot(norm(prior.velocity, 1))) > .85) {
                    inferred.push_back(&shot);
                    break;
                }
            }
        }
    }
    tracks.update(s, t, opts.value("tracking", true), camera, inferred);
    auto me = p->p;
    const V priorCourse = headingAt >= 0 && t >= headingAt && t - headingAt < .32 ? heading : V{};
    auto &style = script.name;
    bool rush = style.starts_with("universal_smart"), survive = style.starts_with("showdown_survivor"),
         team = style.starts_with("team_showdown"), follower = style.starts_with("follower");
    const auto parameter = [&](const char *key) {
        auto it = info.find(key);
        const double value = it != info.end() && it->is_number() ? it->get<double>() : -1;
        return value >= 0 && value <= 10000 ? value : -1.;
    };
    const double safe = parameter("safe_range"), range = parameter("attack_range"),
                 sr = parameter("super_range"), charge = parameter("hold_attack");
    const bool lob = info.contains("ignore_walls_for_attacks") && info["ignore_walls_for_attacks"] == true;
    const bool terrainAware = opts.value("pathfinding", false) && !s.terrain.empty();
    const bool melee = range <= 256 && safe == 0 && charge == 0;
    const bool indirect = lob && safe > 0 && charge == 0;
    const bool longRange = terrainAware && range >= 520 && safe > 0 && !lob;
    if (s.gemGame || s.mode == "gem_grab") {
        gemAt = t;
        s.gemGame = true;
        if (s.gemSource == "hud" && !s.gems && s.gemLead) {
            s.gemLead = leadAt >= 0 && t > leadAt && t - leadAt < .35;
            leadAt = t;
        } else
            leadAt = -1;
    } else if (s.mode.empty() && gemAt >= 0 && t - gemAt <= .6 && !s.ownGoal && !s.enemyGoal &&
               !s.carryingBall) {
        s.gemGame = true;
        s.gemLead = false;
        s.gemSource = "memory";
        leadAt = -1;
    } else
        gemAt = leadAt = -1;
    const bool otherMode = s.gemGame || (!s.mode.empty() && s.mode != "brawlball");
    if (otherMode) {
        s.ballGame = s.carryingBall = false;
        s.ownGoal.reset();
        s.enemyGoal.reset();
        ballGoal.reset();
        scoringGoal.reset();
        pickupUntil = ballModeUntil = ballHeldUntil = -1;
    }
    const Object *ball = nullptr;
    for (const auto &unit : s.units)
        if (!otherMode && unit.kind == "ball" && unit.confidence >= .65 &&
            (!ball || unit.confidence > ball->confidence))
            ball = &unit;
    const double ballDistance = ball ? len(ball->p - me) : INFINITY;
    if (s.ownGoal) {
        ballGoal = s.ownGoal;
        goalSeen = t;
    } else if (ballGoal && t - goalSeen <= .6) {
        *ballGoal += camera;
    } else
        ballGoal.reset();
    if (s.ballGame || ball || s.carryingBall || s.ownGoal)
        ballModeUntil = t + .5;
    if (ballDistance <= 98)
        pickupUntil = t + .24;
    if (s.carryingBall)
        ballHeldUntil = t + .22;
    const bool carrying = s.carryingBall || (t < ballHeldUntil && (!ball || ballDistance <= 150));
    if (scoringGoal)
        *scoringGoal += camera;
    const bool cancelKick = unsafeKick(s, me, t);
    d.cancelKick = cancelKick;
    if (t - healthSeen > 3.5)
        healing = false;
    const bool measured = s.playerHealth && *s.playerHealth >= 0 && *s.playerHealth <= 1;
    const bool weakLow =
        measured && *s.playerHealth <= .42 && s.healthConfidence >= .5 && s.healthConfidence < .8;
    const bool known = measured && (s.healthConfidence >= .8 ||
                                    (weakLow && weakLowAt >= 0 && t > weakLowAt && t - weakLowAt <= .35));
    weakLowAt = weakLow ? t : -1;
    if (known && *s.playerHealth >= .72 && healing && opts.value("confirm_recovery", false)) {
        if (recoveryAt >= 0 && t > recoveryAt && t - recoveryAt <= .6)
            healing = false;
        recoveryAt = t;
    } else {
        recoveryAt = -1;
        if (known) {
            healthSeen = t;
            if (*s.playerHealth <= .42)
                healing = true;
            else if (*s.playerHealth >= .72)
                healing = false;
        }
    }
    const auto abilityWindow = [&](const string &kind, bool fallback) {
        if (kind == "healing")
            return known && *s.playerHealth <= .60;
        if (kind == "reload")
            return s.ammoEmpty;
        if (kind == "defense")
            return std::ranges::any_of(s.units,
                                       [](const auto &u) { return u.kind == "enemy" && u.danger >= .65; });
        if (kind == "offense")
            return !healing && !s.ammoEmpty;
        return fallback;
    };
    const auto abilityReady = [&](double usedAt, double interval) {
        return usedAt < 0 || t - usedAt >= interval;
    };
    if (!healing || t < retreatAt || t - retreatAt > .35 || s.hazardous(me, me))
        retreatDirection = {};
    if (healing || carrying || !s.cameraReliable || s.hazardous(me, me)) {
        damageHistory = {};
        forecast = {};
    }
    if (s.hazardous(me, me)) {
        d.move = escapeGas(s, me);
        d.reason = len(d.move) > 1 ? "leaving a danger area" : "no safe route";
        d.protectAttack = true;
        d.healing = healing;
        if (hold >= 0)
            d.actions = {"cancel_attack"};
        hold = -1;
        detourUntil = exploreUntil = escapeUntil = 0;
        headingAt = -1;
        return d;
    }
    if (carrying) {
        d = playBall(s, *p, t);
        scoringGoal = s.carryingBall ? s.enemyGoal : std::nullopt;
        scoringGoalSeen = t;
        d.cancelKick = cancelKick;
        const bool protectingGoal = ballGoal && (s.ownGoal || s.ballGame) && len(*ballGoal - me) < 510;
        const bool kicking = std::ranges::find(d.actions, "kick_ball") != d.actions.end();
        if (!healing || !script.commands.empty() || kicking || protectingGoal) {
            if (!kicking && s.nearTile(me, Tile::gas, 24) && s.blocked(me, me)) {
                d.move = escapeGas(s, me);
                d.reason = len(d.move) > 1 ? "escaping poison gas" : "no safe route";
            } else if (terrainAware && !kicking) {
                if (const auto dodge = evadeProjectiles(s, *p, d.move, t, camera, frameAge); len(dodge) > 1) {
                    d.move = dodge;
                    d.reason = "dodging incoming fire";
                }
            }
            target = 0;
            watchSince = headingAt = -1;
            exploreUntil = detourUntil = escapeUntil = 0;
            return d;
        }
    }
    const Object *healTarget = nullptr;
    if (name == "poco" && script.commands.empty() && s.mode.ends_with("showdown") && s.super &&
        abilityReady(superAt, .9) && !carrying) {
        for (const auto &u : s.units)
            if (u.kind == "teammate" && u.confidence >= .75 && u.health && !u.ambiguousHealth &&
                *u.health <= .42 && len(u.p - me) <= sr && (!healTarget || *u.health < *healTarget->health))
                healTarget = &u;
        if (healTarget || (known && *s.playerHealth <= .55)) {
            if (healTarget)
                d.superAim = norm(healTarget->p - me, 95);
            d.actions.push_back(healing ? "heal_super" : "super");
            superAt = t;
        }
    }
    if (healing && script.commands.empty()) {
        d.healing = true;
        d.protectAttack = true;
        if (hold >= 0) {
            d.actions = {"cancel_attack"};
            hold = -1;
        }
        if (superAt != t && !carrying && s.gadget && s.gadgetType == "healing" &&
            abilityWindow(s.gadgetType, false) && abilityReady(gadgetAt, 3.)) {
            d.actions.push_back("gadget");
            gadgetAt = t;
        }
        target = 0;
        watchSince = headingAt = -1;
        detourUntil = escapeUntil = exploreUntil = 0;
        if (s.nearTile(me, Tile::gas, 24) && s.blocked(me, me)) {
            d.move = escapeGas(s, me);
            d.reason = len(d.move) > 1 ? "escaping poison gas" : "no safe route";
            return d;
        }
        bool trapped = false;
        d.move = healingRetreat(s, tracks, me, retreatDirection, t, carrying, trapped);
        d.reason = len(d.move) > 1 ? "retreating to heal" : trapped ? "no safe route" : "waiting for healing";
        if (len(d.move) > 1) {
            retreatDirection = norm(d.move, 1);
            retreatAt = t;
        }
        if (s.mode.ends_with("showdown") && !carrying && !lob && charge == 0 && !s.ammoEmpty &&
            d.actions.empty() && (trapped || len(d.move) > 1)) {
            double closest = std::min(175., range);
            for (const auto &u : s.units) {
                if (u.kind != "enemy" || u.confidence < .75 || u.bubble || u.invulnerable)
                    continue;
                const V offset = u.p - me;
                const double distance = len(offset);
                if (distance < 1 || distance > closest || s.blocked(me, u.p, true) ||
                    screened(s, me, offset, u))
                    continue;
                closest = distance;
                d.target = u.id;
                d.aim = norm(offset, 95);
            }
            if (d.target && abilityReady(attackAt, std::max(.45, opts.value("shot_interval", 0.)))) {
                d.healing = d.protectAttack = false;
                d.actions.push_back("attack");
                attackAt = t;
                d.reason = "firing while retreating";
            } else {
                d.aim = {};
                if (d.target && t >= attackAt && t - attackAt < .04)
                    d.healing = d.protectAttack = false;
                d.target = 0;
            }
        }
        if (terrainAware) {
            if (const auto dodge = evadeProjectiles(s, *p, d.move, t, camera, frameAge); len(dodge) > 1) {
                d.move = dodge;
                d.reason = "dodging incoming fire";
            }
        }
        return d;
    }
    auto emit = [&](string a) { d.actions.push_back(a); };
    d.protectAttack = t < pickupUntil || t < ballHeldUntil || (kickAt >= 0 && t - kickAt < .42);
    if (d.protectAttack && hold >= 0) {
        emit("cancel_attack");
        hold = -1;
    }
    if (range <= 0 || safe < 0 || safe > range || charge < 0) {
        d.protectAttack = true;
        hold = -1;
        d.reason = "incomplete combat data";
        if (s.nearTile(me, Tile::gas, 24) && s.blocked(me, me))
            d.move = escapeGas(s, me);
        return d;
    }
    const bool releaseExpiredHold = hold >= 0 &&
                                    t - hold >= charge + opts.value("hold_extra", 1.5);
    if (releaseExpiredHold) {
        emit("cancel_attack");
        d.protectAttack = true;
        hold = -1;
    }
    const bool forecasting = script.commands.empty() && terrainAware && (rush || survive || team) &&
                             s.mode.ends_with("showdown") && s.cameraReliable && opts.value("tracking", true);
    if (forecasting) {
        forecast.observe(s, *p, t, d);
        strategy.observe(s, *p, camera, t, range, d);
    } else {
        forecast = {};
        strategy = {};
    }
    const bool predictive =
        opts.value("predictive_aim", false) && s.cameraReliable && !lob && range > 256 && charge <= 0;
    const bool compensated = opts.value("camera_compensation", false);
    const double latency = std::max(opts.value("latency_ms", 65.) / 1000., frameAge);
    double projectileSpeed = 0, correction = 0;
    const bool showdown = s.mode.ends_with("showdown");
    const auto shotAt = [&](const Object &unit, bool currentLineClear) -> std::optional<V> {
        correction = 0;
        const auto offset = unit.p - me;
        const auto distance = len(offset);
        if (distance < 1 || !currentLineClear)
            return {};
        const auto direct = distance <= range ? std::optional<V>(offset) : std::nullopt;
        if (!predictive || distance <= 40 ||
            (showdown && script.commands.empty() && !lob && distance <= 105 && direct))
            return direct;
        if (!unit.predictable) {
            if (s.mode.ends_with("showdown") && script.commands.empty() && distance > range * .67 &&
                len(unit.velocity) > 100 && unit.health.value_or(1) > .25)
                return {};
            return direct;
        }
        if (!projectileSpeed) {
            double speed = opts.value("pixels_per_second", 1500.);
            if (info.value("attack_projectile_speed_unit", "") == "px/s" &&
                parameter("attack_projectile_speed") > 0)
                speed = parameter("attack_projectile_speed");
            if (forecasting && s.measuredSpeed >= 300 && s.measuredSpeed <= 1900)
                speed = s.measuredSpeed;
            if (opts.contains("speeds") && opts["speeds"].contains(name) &&
                opts["speeds"][name].is_number() && opts["speeds"][name].get<double>() > 0)
                speed = opts["speeds"][name].get<double>();
            projectileSpeed = speed;
        }
        const V origin = compensated ? p->velocity * latency : V{};
        const V atFiring = offset - origin;
        const V velocity = compensated ? unit.velocity : unit.velocity - p->velocity;
        if (distance > range && (distance > range + 95 || offset.dot(velocity) >= 0))
            return {};
        const double scale = forecasting && unit.kind == "enemy" ? std::clamp(s.aimScale, .88, 1.12) : 1.;
        auto aim = intercept(atFiring, velocity * scale, projectileSpeed, latency, range);
        if (!aim)
            return {};
        if (forecasting && unit.kind == "enemy") {
            const double shift = forecast.correction(unit, latency + len(*aim) / projectileSpeed);
            if (shift != 0) {
                const V side = norm(V(-offset.y, offset.x), shift);
                const V adjusted = *aim + side;
                if (len(adjusted) <= range && !s.blocked(me + origin, me + origin + adjusted, true) &&
                    !s.blocked(unit.p, me + origin + adjusted, true) &&
                    !screened(s, me + origin, adjusted, unit)) {
                    aim = adjusted;
                    correction = shift;
                }
            }
        }
        const auto impact = me + origin + *aim;
        if (s.mode.ends_with("showdown") && len(impact - unit.p) > 12 && s.blocked(unit.p, impact, true))
            return {};
        if (s.blocked(me + origin, impact, true) || screened(s, me + origin, *aim, unit))
            return {};
        return aim;
    };
    const Object *enemy = nullptr, *ally = nullptr, *cube = nullptr, *crate = nullptr;
    bool hostileNearby = false;
    const bool objectives = opts.value("objectives", false) && script.commands.empty() && !s.terrain.empty();
    const auto plan = objectives ? planObjective(s, me, range, lob) : ObjectivePlan{};
    const Object *ballAlly = nullptr, *ballEnemy = nullptr;
    double allyToBall = INFINITY, enemyToBall = INFINITY;
    const bool knockout = objectives && s.mode == "knockout";
    const bool adaptiveCombat = script.commands.empty() && terrainAware && (rush || survive || team);
    const bool finals = showdown && s.remaining == 2;
    using Plan = ::showdown::Plan;
    const auto profileIt =
        adaptiveCombat && showdown ? ::showdown::profiles.find(name) : ::showdown::profiles.end();
    const auto *profile = profileIt == ::showdown::profiles.end() ? nullptr : &profileIt->second;
    int nearbyFoes = 0, nearbyAllies = 0;
    if (adaptiveCombat || knockout || (objectives && s.gemGame)) {
        for (const auto &unit : s.units) {
            if (unit.confidence < .65 || len(unit.p - me) > 475)
                continue;
            if (unit.kind == "enemy" && !s.blocked(me, unit.p, true))
                ++nearbyFoes;
            else if (unit.kind == "teammate" && unit.health.value_or(1) >= .35 &&
                     (!knockout || !s.blocked(unit.p, unit.p)))
                ++nearbyAllies;
        }
    }
    std::optional<V> shot;
    double score = INFINITY;
    bool targetLineClear = false;
    for (auto &u : s.units) {
        if (u.kind == "teammate" && (!ally || len(u.p - me) < len(ally->p - me)))
            ally = &u;
        if (u.kind == "power_cube" && (!cube || len(u.p - me) < len(cube->p - me)))
            cube = &u;
        if (u.kind == "box" && u.confidence >= .70 && (!crate || len(u.p - me) < len(crate->p - me)))
            crate = &u;
        if (ball && u.kind == "teammate" && len(u.p - ball->p) < allyToBall) {
            ballAlly = &u;
            allyToBall = len(u.p - ball->p);
        }
        if (u.kind != "enemy" && u.kind != "enemy_spawnable")
            continue;
        hostileNearby |= len(u.p - me) <= 560;
        if (forecasting && u.kind == "enemy" && len(u.p - me) > std::max({650., range + 110., u.reach + 70.}) &&
            priorCourse.dot(norm(u.p - me, 1)) < -.45 && strategy.focusedAllyTarget != u.id) {
            const auto contact = forecast.opponents.find(u.id);
            if (contact == forecast.opponents.end() || t - contact->second.first < .12)
                continue;
        }
        const double toBall = ball && u.kind == "enemy" ? len(u.p - ball->p) : INFINITY;
        if (toBall < enemyToBall) {
            ballEnemy = &u;
            enemyToBall = toBall;
        }
        const bool currentLineClear = lob || (!s.blocked(me, u.p, true) && !screened(s, me, u.p - me, u));
        const auto aim = u.invulnerable ? std::optional<V>{} : shotAt(u, currentLineClear);
        double cost = len(u.p - me) + (u.kind == "enemy_spawnable" ? 80 : 0);
        if (objectives && toBall <= 62)
            cost -= 100 * (1 - toBall / 85);
        if (!aim)
            cost += currentLineClear ? 850 : 4000;
        if (adaptiveCombat && aim && u.kind == "enemy") {
            if (showdown && !lob && !u.shielded && len(u.p - me) <= 135 && u.confidence >= .7)
                cost -= 320;
            if (forecasting && strategy.focusedAllyTarget == u.id)
                cost -= 145;
            if (!u.shielded && showdown && u.confidence >= .75 && !u.ambiguousHealth && u.health &&
                *u.health <= .28) {
                cost -= finals ? 90 : 58;
                if (u.lastVolley >= 0 && t - u.lastVolley < .55 &&
                    std::ranges::any_of(
                        s.units,
                        [&](const Object &other) {
                            return &other != &u && other.kind == "enemy" && other.confidence >= .7 &&
                                   len(other.p - u.p) < 350 && !s.blocked(u.p, other.p, true);
                        }))
                    cost -= 48;
            }
            if (u.reloading)
                cost -= 44;
            if (u.reach > 0 && len(u.p - me) < u.reach)
                cost -= 26;
            if (s.gemGame && u.gemCarrier)
                cost -= 75;
            if (!u.shielded && u.health && *u.health <= .38)
                cost -= 100 * (1 - *u.health / .45);
            for (const auto &friendUnit : s.units) {
                if (friendUnit.kind == "teammate" && friendUnit.confidence >= .65 &&
                    len(friendUnit.p - u.p) < 225 && len(friendUnit.p - me) < 475 &&
                    !s.blocked(u.p, friendUnit.p, true)) {
                    cost -= friendUnit.health.value_or(.65) < .42 ? 65 : 42;
                    break;
                }
            }
        }
        if (opts.value("target_lock", true))
            cost += 35 * (1 - u.confidence) - (u.id == target ? 36 : 0);
        if (plan.defendAgainst == &u)
            cost -= 6000;
        if (u.invulnerable)
            cost += 12000;
        else if (u.bubble && adaptiveCombat && showdown && aim)
            cost += 1000;
        else if (u.shielded && aim)
            cost += 115;
        if (cost < score) {
            score = cost;
            enemy = &u;
            shot = aim;
            d.aimCorrection = aim ? correction : 0;
            targetLineClear = currentLineClear;
        }
    }
    auto cornerPrediction = [&](const Object &u) -> std::optional<V> {
        if (!terrainAware || !s.cameraReliable || !u.predictable || len(u.velocity) < 75 ||
            t - u.seen > .25 || len(u.p - me) > range + 120)
            return {};
        const V step = norm(u.velocity, std::min(130., len(u.velocity) * .30));
        for (int i = 1; i <= 5; ++i) {
            const auto future = u.p + step * (i / 5.);
            if (s.blocked(u.p, future, false, 10))
                break;
            if (!s.blocked(me, future, true))
                return future;
        }
        return {};
    };
    const Object *occluded = nullptr;
    std::optional<V> exitPoint;
    if (!enemy && target && opts.value("tracking", true)) {
        const auto remembered = std::ranges::find_if(tracks.last, [&](const Object &u) {
            if (u.id != target || u.kind != "enemy" || t <= u.seen)
                return false;
            if (s.nearTile(u.p, Tile::bush))
                return true;
            if (s.blocked(me, u.p, true))
                exitPoint = cornerPrediction(u);
            return exitPoint.has_value();
        });
        if (remembered != tracks.last.end())
            occluded = &*remembered;
    }
    const auto previousTarget = target;
    target = enemy ? enemy->id : occluded ? occluded->id : 0;
    d.target = enemy ? enemy->id : 0;
    V delta = enemy ? enemy->p - me : V{};
    double distance = len(delta);
    bool real = enemy && enemy->kind == "enemy";
    auto &hits = damageHistory;
    const bool tactical = profile && real;
    const bool isolated =
        tactical && !lob && charge == 0 && enemy->health && !enemy->ambiguousHealth &&
        enemy->confidence >= .75 && !enemy->shielded && !enemy->bubble && !enemy->invulnerable &&
        s.cameraReliable && !s.nearTile(enemy->p, Tile::gas, 28) &&
        std::ranges::none_of(s.units, [&](const Object &u) {
            return &u != enemy &&
                   (u.kind == "enemy" || u.kind == "teammate" || u.kind == "enemy_spawnable") &&
                   len(u.p - enemy->p) < 720;
        });
    if (hits.target &&
        (!isolated || hits.target != enemy->id || hits.fighter != name || hits.ownCubes != p->cubes ||
         hits.enemyCubes != enemy->cubes || std::abs(hits.distance - distance) > std::max(40., .14 * range) ||
         (hits.lastHit >= 0 && t - hits.lastHit > 2.5)))
        hits = {};
    if (isolated && hits.fired >= 0) {
        const double age = t - hits.fired;
        const double drop = hits.before - *enemy->health;
        const double earliest =
            projectileSpeed > 0 ? std::clamp(distance / projectileSpeed * .65, .07, .5) : .07;
        if (age < 0 || age > .85 || drop < -.035 || (age < earliest && drop >= .06))
            hits.fired = -1;
        else if (age >= earliest && drop >= .06 && drop <= .70) {
            if (hits.samples && std::abs(drop - hits.damage) <= .25 * hits.damage) {
                hits.damage = std::min(drop, hits.damage);
                hits.interval = t - hits.lastHit;
                hits.samples = std::min(3, hits.samples + 1);
            } else {
                hits.damage = drop;
                hits.samples = 1;
            }
            hits.lastHit = t;
            hits.fired = -1;
        }
    }
    if (isolated && hits.samples >= 2 && *enemy->health > 0) {
        d.damageFraction = hits.damage;
        d.estimatedAttacks = int(std::ceil(*enemy->health / (.9 * hits.damage)));
        if (shot && !s.ammoEmpty && hits.interval >= .07 && hits.interval <= 1.5) {
            const double impact =
                projectileSpeed > 0 ? latency + len(*shot) / projectileSpeed : hits.interval;
            d.killSeconds = impact + (d.estimatedAttacks - 1) * hits.interval;
        }
    }
    if (forecasting && real) {
        strategy.evaluate(s, *p, *enemy, range, t, lob, forecast, d);
        if (d.strategy == "retreat" && d.escapeRoutes <= 1 && distance > range * .8 &&
            s.nearTile(me, Tile::bush, 25) && hold < 0 && !enemy->reloading && d.estimatedAttacks != 1)
            shot.reset();
    }
    const bool economical = d.estimatedAttacks == 1 && shot && !s.ammoEmpty &&
                            (enemy->predictable || (distance <= .65 * range && len(enemy->velocity) < 60));
    const bool uncertainBall = t < ballModeUntil && (!ball || ballDistance < 150);
    const bool immune = real && enemy->invulnerable;
    if (immune ||
        (uncertainBall && (!shot || norm(*shot, 95).y > -20 || crossesOwnGoal(me, *shot) || hold >= 0))) {
        d.protectAttack = true;
        if (hold >= 0) {
            emit("cancel_attack");
            hold = -1;
        }
    }
    auto attack = [&] {
        if (!shot || releaseExpiredHold || d.protectAttack)
            return;
        if (charge > 0) {
            if (hold < 0) {
                if (s.ammoEmpty) {
                    d.waitedForAmmo = true;
                    return;
                }
                d.aim = norm(*shot, 95);
                hold = t;
                d.chargeLimit = charge + opts.value("hold_extra", 1.5);
                emit("down");
            } else if (t - hold >= charge) {
                d.aim = norm(*shot, 95);
                hold = -1;
                emit("up");
            }
            return;
        }
        if (s.ammoEmpty) {
            d.waitedForAmmo = true;
            return;
        }
        double interval = opts.value("shot_interval", 0.);
        if (s.ammoUncertain && script.commands.empty())
            interval = std::max(interval, .28);
        if (attackAt >= 0 && t - attackAt + 1e-8 < interval) {
            d.limitedByReload = s.ammoUncertain;
            return;
        }
        d.groundTargeted = indirect;
        const double drag = indirect ? std::clamp(32. + .31 * len(*shot), 43., 225.) : 95.;
        d.aim = norm(*shot, drag);
        if (enemy && tactical && predictive && projectileSpeed > 0 && d.target == enemy->id && d.actions.empty() &&
            !enemy->bubble && !enemy->invulnerable && enemy->confidence >= .75)
            d.flight = latency + len(*shot) / projectileSpeed;
        if (enemy && isolated && d.target == enemy->id && d.actions.empty()) {
            if (!hits.target) {
                hits.target = enemy->id;
                hits.fighter = name;
                hits.distance = distance;
                hits.ownCubes = p->cubes;
                hits.enemyCubes = enemy->cubes;
            }
            if (hits.fired < 0) {
                hits.fired = t;
                hits.before = *enemy->health;
            } else {
                hits.fired = -1;
            }
        }
        if (forecasting && real && d.target == enemy->id && !lob && !enemy->bubble)
            forecast.fired(*enemy, me, t);
        attackAt = t;
        emit("attack");
    };
    const auto type =
        info.contains("super_type") && info["super_type"].is_string() ? info["super_type"].get<string>() : "";
    const bool mobile = type == "charge" || type == "dash";
    const bool ignoresWalls =
        info.contains("ignore_walls_for_supers") && info["ignore_walls_for_supers"] == true;
    const bool grouped = tactical && s.super && std::ranges::any_of(s.units, [&](const Object &u) {
                             return &u != enemy && u.kind == "enemy" && !u.invulnerable && !u.bubble &&
                                    !(type == "damage" && u.shielded) &&
                                    u.confidence >= .70 && len(u.p - enemy->p) < 170 && len(u.p - me) <= sr &&
                                    (ignoresWalls || !s.blocked(me, u.p, true));
                         });
    V mobilityAim{};
    const auto escapeDirection = [&]() -> V {
        if (sr <= 0 || !s.cameraReliable || s.terrain.empty())
            return {};
        const V away = norm(-delta, sr);
        const V side(-away.y, away.x);
        for (auto step : {away, norm(away + side, sr), norm(away - side, sr)}) {
            const V end = me + step;
            if (s.blocked(me, end) || s.nearTile(end, Tile::gas, 75) || s.nearTile(end, Tile::bush, 35))
                continue;
            if (std::ranges::none_of(s.units, [&](const Object &u) {
                    return u.kind == "enemy" && &u != enemy &&
                           len(u.p - end) < std::min(400., len(u.p - me) + 70);
                }))
                return step;
        }
        return {};
    };
    const auto canSuper = [&] {
        if (d.protectAttack || uncertainBall ||
            (real && (enemy->bubble || (enemy->shielded && type == "damage"))) || !s.super || hold >= 0 ||
            !real || sr < 0 ||
            !abilityReady(superAt,
                          std::max(script.commands.empty() ? .9 : 0., opts.value("super_interval", 0.))))
            return false;
        if (tactical) {
            if (economical && type == "damage")
                return false;
            const bool pressured = nearbyFoes > nearbyAllies + 1 || s.playerHealth.value_or(1) < .57;
            const bool healthy = s.playerHealth.value_or(0) >= .72;
            const bool stronger = enemy->cubes >= (p->cubes < 0 ? 5 : p->cubes + 3);
            const bool steady = enemy->predictable && std::abs(norm(delta, 1).cross(enemy->velocity)) <= 240;
            const bool vulnerable = enemy->reloading || enemy->health.value_or(1) < .40;
            switch (profile->plan) {
            case Plan::heal:
                return false;
            case Plan::reposition:
                if (ally && ally->confidence >= .75 && len(ally->p - me) > sr && pressured &&
                    len(ally->p - enemy->p) > distance + 150) {
                    const V step = norm(ally->p - me, sr);
                    if (s.cameraReliable && !s.blocked(me, me + step) &&
                        !s.nearTile(me + step, Tile::gas, 75) &&
                        std::ranges::none_of(s.units, [&](const Object &u) {
                            return u.kind == "enemy" && len(u.p - me - step) < 300;
                        })) {
                        mobilityAim = step;
                        return true;
                    }
                }
                [[fallthrough]];
            case Plan::escape:
                if (distance > std::max(155., .48 * range) || (!pressured && !s.ammoEmpty))
                    return false;
                mobilityAim = escapeDirection();
                return len(mobilityAim) > 1;
            case Plan::evade:
                if (distance > .58 * range || (enemy->reloading && !pressured) ||
                    (!pressured && !s.ammoEmpty && enemy->danger < .7))
                    return false;
                mobilityAim = escapeDirection();
                return len(mobilityAim) > 1;
            case Plan::engage:
                if (d.strategy == "retreat" || d.escapeRoutes == 0)
                    return false;
                if (!healthy || s.ammoEmpty || enemy->shielded || stronger || nearbyFoes > nearbyAllies + 1)
                    return false;
                if (!melee) {
                    if (!vulnerable || distance < .72 * sr || distance > sr || !s.cameraReliable)
                        return false;
                    const auto end = me + norm(delta, sr);
                    if (s.blocked(me, end) || s.nearTile(end, Tile::gas, 60) ||
                        std::ranges::any_of(s.units, [&](const Object &u) {
                            return &u != enemy && (u.kind == "enemy" || u.kind == "enemy_spawnable") &&
                                   len(u.p - end) < 320;
                        }))
                        return false;
                    mobilityAim = delta;
                    return true;
                }
                break;
            case Plan::burst:
                if (!grouped &&
                    distance > std::min(sr > 0 ? sr : range, range) * (name == "shelly" ? .55 : .70))
                    return false;
                break;
            case Plan::line:
                if (!grouped && distance > .55 * std::min(sr, range) && !steady)
                    return false;
                break;
            case Plan::area:
                if (!grouped && !pressured && !vulnerable && (!steady || distance > .80 * range))
                    return false;
                break;
            case Plan::zone:
                if (distance > range ||
                    (!grouped && !pressured && !nearbyAllies && !s.nearTile(enemy->p, Tile::bush, 75) &&
                     !s.nearTile(enemy->p, Tile::wall, 75)))
                    return false;
                break;
            case Plan::turret:
                if (distance > range || distance < .38 * range || (!shot && !nearbyAllies))
                    return false;
                break;
            case Plan::summon:
                if (distance > range + 100 || (enemy->health.value_or(1) < .20 && !pressured))
                    return false;
                break;
            case Plan::guard:
                if (distance > std::max(215., .85 * range) || (enemy->reloading && !pressured))
                    return false;
                break;
            case Plan::sustain:
                if (!pressured && !(ally && ally->health && *ally->health < .5 && len(ally->p - me) <= sr))
                    return false;
                break;
            case Plan::repel:
                if (distance > std::min(sr > 0 ? sr : range, std::max(185., .60 * range)))
                    return false;
                break;
            case Plan::drain:
                if (!grouped && s.playerHealth.value_or(1) > .70)
                    return false;
                break;
            case Plan::ambush:
                return !shot && distance > range && distance < range + 220 && healthy && !s.ammoEmpty &&
                       nearbyFoes <= 1;
            case Plan::boost:
                if (!pressured && !nearbyAllies && (!shot || !vulnerable))
                    return false;
                if (distance > range + 80)
                    return false;
                break;
            case Plan::snipe:
                if (!healthy || nearbyFoes || distance < range || distance > range * 1.5)
                    return false;
                break;
            case Plan::pull:
                if (!healthy || !steady || stronger || s.ammoEmpty || distance < .65 * range ||
                    (!nearbyAllies && !vulnerable))
                    return false;
                break;
            case Plan::isolate:
                if (!healthy || s.ammoEmpty || stronger || enemy->shielded || !steady ||
                    s.blocked(me, enemy->p) || s.nearTile(enemy->p, Tile::gas, 64))
                    return false;
                break;
            case Plan::disrupt:
                if (!pressured && (vulnerable || !steady))
                    return false;
                break;
            case Plan::mark:
                if (!steady || enemy->health.value_or(1) < .40)
                    return false;
                break;
            }
        }
        if (mobile)
            return melee && terrainAware && nearbyFoes <= nearbyAllies + 1 &&
                   clearApproach(s, me, *enemy, range, sr);
        if (!ignoresWalls && (s.blocked(me, enemy->p, true) || screened(s, me, delta, *enemy)))
            return false;
        return type == "spawnable" || type == "other" ||
               ((type == "damage" || type == "other_target") && distance <= sr);
    };
    const auto useSuper = [&] {
        if (len(mobilityAim) > 1)
            d.superAim = norm(mobilityAim, 95);
        else if (tactical &&
                 (profile->plan == Plan::pull || profile->plan == Plan::mark ||
                  profile->plan == Plan::disrupt) &&
                 !lob)
            d.superAim = norm(delta, 95);
        else if (tactical && profile->plan == Plan::line && shot)
            d.superAim = norm(*shot, 95);
        else if (mobile || (type == "damage" && !ignoresWalls && sr >= 300))
            d.superAim = norm(delta, 95);
        hits = {};
        emit("super");
        superAt = t;
    };
    if (!script.commands.empty()) {
        for (auto &line : script.commands) {
            if (line.starts_with("movement")) {
                auto pos = line.find('('), comma = line.find(',');
                d.move = V(std::stoi(line.substr(pos + 1)), std::stoi(line.substr(comma + 1)));
            } else if (line == "attack()")
                attack();
            else if (line == "use_super()" && canSuper())
                useSuper();
            else if (!d.protectAttack && real && !enemy->bubble && s.hyper && line == "use_hypercharge()")
                emit("hypercharge");
            else if (!d.protectAttack && real && !enemy->bubble && s.gadget && line == "use_gadget()")
                emit("gadget");
        }
    } else {
        if (enemy) {
            if (canSuper()) {
                const bool commit =
                    !tactical || ((profile->plan != Plan::escape && profile->plan != Plan::evade &&
                                   profile->plan != Plan::reposition) &&
                                  (grouped || mobile || distance < .65 * range ||
                                   (enemy->health && *enemy->health >= .55)));
                if (s.hyper && commit && abilityReady(hyperAt, .95) && abilityWindow(s.hyperType, true)) {
                    emit("hypercharge");
                    hyperAt = t;
                }
                useSuper();
            }
            if (shot && len(mobilityAim) < 1) {
                const bool pressure = nearbyFoes > nearbyAllies + 1 ||
                                      (s.playerHealth && *s.playerHealth < .62) ||
                                      (enemy->health && *enemy->health <= .30);
                const double gadgetRange = tactical ? .01 * profile->gadgetPercent * range : .58 * range;
                const bool goodGadgetWindow = !adaptiveCombat || pressure || distance <= gadgetRange;
                const bool utility =
                    s.gadgetType == "healing" || s.gadgetType == "defense" || s.gadgetType == "reload";
                const bool conserve = tactical && !utility &&
                                      (economical || superAt == t ||
                                       ((name == "piper" || name == "brock") && distance > .42 * range));
                if (!conserve && !d.protectAttack && real && !enemy->bubble && s.gadget && hold < 0 &&
                    abilityWindow(s.gadgetType, goodGadgetWindow && !s.ammoEmpty) &&
                    abilityReady(gadgetAt, (adaptiveCombat || rush) ? 3. : .95)) {
                    hits = {};
                    emit("gadget");
                    gadgetAt = t;
                }
                attack();
            }
            d.move = distance > safe ? delta : -delta;
            if (rush || tactical) {
                double inner = longRange                   ? std::max(.87 * safe, .54 * range)
                               : melee                     ? 0
                               : lob                       ? .45 * range
                               : range <= 256              ? 0
                               : safe == 0 && range <= 350 ? 0
                               : range >= 600              ? .35 * range
                                                           : std::max(.5 * safe, .30 * range);
                double outer = longRange                   ? .88 * range
                               : melee                     ? .40 * range
                               : lob                       ? .55 * range
                               : range <= 256              ? .40 * range
                               : safe == 0 && range <= 350 ? .25 * range
                               : range >= 600              ? .75 * range
                                                           : .60 * range;
                if (tactical) {
                    inner = .01 * profile->innerPercent * range;
                    outer = .01 * profile->outerPercent * range;
                }
                if (real && terrainAware && !melee && !lob) {
                    if (enemy->reloading && (!tactical || profile->innerPercent < 70)) {
                        inner *= .78;
                        outer *= .83;
                    } else if (enemy->reach > 0 && range > enemy->reach + 60) {
                        inner = std::max(inner, enemy->reach + 22);
                        outer = std::max(outer, std::min(.98 * range, inner + 34));
                    }
                }
                if (tactical && (name == "bull" || name == "shelly") && !s.ammoEmpty &&
                    s.playerHealth.value_or(0) >= .70 && nearbyFoes <= 1 && enemy->reloading) {
                    inner = .16 * range;
                    outer = .36 * range;
                }
                if (showdown && adaptiveCombat && real && !lob && !melee && s.caution > 0 &&
                    !enemy->reloading && enemy->health.value_or(1) > .28) {
                    const double extra = range * .035 * s.caution;
                    inner = std::max(inner, std::min(inner + extra, range * .78));
                    outer = std::max(outer, std::min(outer + extra, range * .93));
                }
                const V side(-delta.y, delta.x);
                if (terrainAware) {
                    if (target != previousTarget) {
                        combatMotion = CombatMotion::strafe;
                        strafeSide = 1;
                    }
                    const double margin = std::clamp(.15 * (outer - inner), 0., 33.);
                    if (distance < inner || (combatMotion == CombatMotion::retreat && distance < inner + margin))
                        combatMotion = CombatMotion::retreat;
                    else if (distance > outer ||
                             (combatMotion == CombatMotion::approach && distance > outer - margin))
                        combatMotion = CombatMotion::approach;
                    else
                        combatMotion = CombatMotion::strafe;
                    const V strafe = norm(side, 96. * strafeSide);
                    if (combatMotion == CombatMotion::strafe && !clearEscape(s, me, strafe) &&
                        clearEscape(s, me, -strafe))
                        strafeSide = -strafeSide;
                    d.move = norm(combatMotion == CombatMotion::retreat     ? -delta
                                  : combatMotion == CombatMotion::approach ? delta
                                                                           : side * strafeSide);
                } else {
                    const auto strafe = side * (int(t / 2) % 2 ? -1. : 1.);
                    d.move = norm(distance < inner ? -delta : distance > outer ? delta : strafe);
                }
            }
            if (len(mobilityAim) > 1)
                d.move = norm(mobilityAim);
            if (immune) {
                d.reason = "waiting out spawn protection";
                d.move = distance < 220 && clearEscape(s, me, -norm(delta)) ? -norm(delta) : V{};
            } else if (d.protectAttack)
                d.reason = releaseExpiredHold ? "charge timed out" : "protecting ball pickup";
            else if (d.waitedForAmmo)
                d.reason = "waiting for ammo";
            else if (d.limitedByReload)
                d.reason = "uncertain ammo retry delay";
            else if (hold >= 0)
                d.reason = "charging attack";
            else if (len(mobilityAim) > 1 && profile->plan != Plan::engage)
                d.reason = "escaping with a directed super";
            else if (mobile && len(d.superAim) > 1)
                d.reason = "closing with a directed super";
            else if (shot)
                d.reason = "target in range";
            else
                d.reason = targetLineClear ? "closing on target" : "blocked firing line";
            if (terrainAware && indirect && shot && !immune && len(mobilityAim) < 1) {
                const auto prior = target == previousTarget ? priorCourse : V{};
                if (auto cover = indirectCover(s, me, enemy->p, range, safe, prior)) {
                    d.move = *cover;
                    d.reason = len(*cover) > 1 ? "seeking cover for indirect fire" : "firing from cover";
                }
            } else if (terrainAware && !immune && !targetLineClear && distance <= range) {
                const double keepDistance = longRange ? std::min(distance, .52 * range) : 0;
                const auto predicted = cornerPrediction(*enemy);
                if (predicted && len(*predicted - me) <= range && len(*predicted - me) > safe && !melee) {
                    d.move = {};
                    d.reason = "watching predicted corner exit";
                } else if (const auto flank =
                               findFiringPosition(s, me, predicted.value_or(enemy->p), range, keepDistance);
                           len(flank) > 1) {
                    d.move = flank;
                    d.reason = "moving to clear the shot";
                }
            }
        } else if (exitPoint && !ally) {
            d.reason = "watching predicted corner exit";
            const V back = norm(me - *exitPoint);
            if (len(*exitPoint - me) < safe && clearEscape(s, me, back))
                d.move = back;
        } else if (occluded && !ally) {
            d.reason = "last seen near bushes";
            const auto offset = occluded->p - me;
            if (len(offset) > std::max(safe, 60.)) {
                d.move = offset;
                if (terrainAware && !melee && len(offset) < std::max(240., safe + 120)) {
                    V side = norm(V(-offset.y, offset.x));
                    d.move = clearEscape(s, me, side) ? side : clearEscape(s, me, -side) ? -side : V{};
                }
            }
        } else {
            d.reason = "no visible target";
            d.move = style == "default_right.pyla" ? V(100, 0) : V(0, -100);
            if (ally && (team || survive || follower || rush)) {
                auto v = ally->p - me;
                if (rush) {
                    if (len(v) > 162)
                        d.move = norm(v);
                } else if (survive && len(v) < 54)
                    d.move = vector<V>{{0, -100}, {-100, 0}, {0, 100}, {100, 0}}[rng() % 4];
                else
                    d.move = len(v) <= 60 && !survive ? V{} : v;
            } else if (survive) {
                d.move = V(960, 540) - me;
                if (len(d.move) < 108)
                    d.move += V(int(rng() % 109) - 54, int(rng() % 109) - 54);
            } else if (!ally && opts.value("pathfinding", false)) {
                const V inward(std::clamp(me.x, 480., 1440.) - me.x,
                               std::clamp(me.y, 350., 730.) - me.y);
                if (len(inward) > 24) {
                    d.move = norm(inward);
                    if (len(exploration) > 1 && exploration.dot(inward) <= 0)
                        exploreUntil = 0;
                }
            }
        }
        if (showdown && !shot && !lob && !melee && charge == 0 && !d.healing && !d.protectAttack &&
            d.actions.empty() && !s.ammoEmpty && s.cameraReliable && opts.value("tracking", true) &&
            abilityReady(attackAt, .24)) {
            double closest = std::min(range, 195.);
            for (const auto &u : tracks.last) {
                if (u.kind != "enemy" || t <= u.seen || t - u.seen > .32 || attackAt > u.seen ||
                    u.invulnerable || u.bubble || u.lastVisibleConfidence < .7)
                    continue;
                const V offset = u.p - me;
                const double gap = len(offset);
                if (gap < 1 || gap > closest || !s.nearTile(u.p, Tile::bush) ||
                    s.blocked(me, u.p, true) || screened(s, me, offset, u))
                    continue;
                closest = gap;
                shot = offset;
            }
            if (shot) {
                const int visibleTarget = d.target;
                d.target = 0;
                attack();
                d.bushShot = std::ranges::find(d.actions, "attack") != d.actions.end();
                if (!d.bushShot) {
                    d.target = visibleTarget;
                    shot.reset();
                }
            }
        }
        const bool duo = s.mode == "duo_showdown", trio = s.mode == "trio_showdown";
        const bool partnerDown = (duo && s.fallen >= 1) || (trio && s.fallen == 2);
        bannerFrames = partnerDown ? std::min(bannerFrames + 1, 3) : 0;
        if (bannerFrames >= 2)
            protectUntil = t + (duo ? 1.5 : 12.);
        else if (ally && !partnerDown)
            protectUntil = -1;
        const Object *collector = nullptr;
        if ((duo || trio) && cube && !enemy && len(cube->p - me) <= 390) {
            double best = len(cube->p - me) - 45;
            for (const auto &u : s.units) {
                if (u.kind != "teammate" || u.confidence < .65)
                    continue;
                const double gap = len(u.p - cube->p);
                const double approach = u.velocity.dot(norm(cube->p - u.p, 1));
                if (gap < best && (gap <= 65 || (u.predictable && approach > 45)) &&
                    !s.blocked(u.p, cube->p) && !s.nearTile(u.p, Tile::gas, 45)) {
                    collector = &u;
                    best = gap;
                }
            }
        }
        const bool unsafePickup =
            objectives && showdown && cube && len(cube->p - me) <= 390 &&
            (s.nearTile(cube->p, Tile::gas, 65) || ((duo || trio) && ally && len(ally->p - cube->p) > 510 &&
                                                    len(ally->p - cube->p) > len(ally->p - me) + 90));
        const bool contestedCube =
            objectives && showdown && cube && len(cube->p - me) <= 390 &&
            std::ranges::any_of(s.units, [&](const Object &u) {
                return u.kind == "enemy" && u.confidence >= .65 &&
                       len(u.p - cube->p) < std::clamp(u.reach, 280., 450.) &&
                       (len(u.p - cube->p) + 12 < len(u.p - me) || (s.ammoEmpty && !u.reloading)) &&
                       !s.blocked(u.p, cube->p, true);
            });
        if (!plan.reason.empty()) {
            if (plan.defendAgainst) {
                if (!shot)
                    d.move = plan.move;
                d.reason = plan.reason;
            } else if (!shot || s.mode == "hot_zone") {
                d.move = plan.move;
                d.reason = plan.reason;
                if (plan.aim) {
                    shot = plan.aim;
                    d.target = target = 0;
                    attack();
                }
            }
        } else if (contestedCube) {
            bool trapped = false;
            const auto back = healingRetreat(s, tracks, me, {}, t, false, trapped);
            if (len(back) > 1) {
                d.move = back;
                d.reason = "seeking cover instead of contesting a cube";
            } else if (d.move.dot(cube->p - me) > 0) {
                d.move = {};
                d.reason = "avoiding a contested cube";
            }
        } else if (!unsafePickup && objectives && collector && cube->confidence >= .65) {
            const V escort = collector->p + norm(me - collector->p, 110) - me;
            d.move = len(escort) > 45 && clearEscape(s, me, escort) ? escort : V{};
            d.reason = "covering teammate pickup";
        } else if (!unsafePickup && objectives && cube && cube->confidence >= .65 &&
                   len(cube->p - me) <= 390 && (!enemy || distance > len(cube->p - me) + 180) &&
                   !s.blocked(me, cube->p)) {
            d.move = cube->p - me;
            d.reason = "collecting a nearby power cube";
        } else if (objectives && !unsafePickup && cube && cube->confidence >= .7 && !enemy && !occluded &&
                   showdown && d.reason == "no visible target" &&
                   len(cube->p - me) <= 390 && !s.blocked(cube->p, cube->p) && !s.nearTile(me, Tile::gas, 110)) {
            const V forward = norm(cube->p - me, 1);
            const V side(-forward.y, forward.x);
            double best = INFINITY;
            for (double offset : {64., -64., 110., -110.}) {
                const auto step = forward * std::min(95., .45 * len(cube->p - me)) + side * offset;
                const V via = me + step;
                if (!clearEscape(s, me, step) || s.blocked(via, cube->p) ||
                    s.nearTile(via, Tile::gas, 70) || strategy.risk(via) > .7)
                    continue;
                const auto cost = len(step) + len(cube->p - via) - 30 * heading.dot(norm(step, 1));
                if (cost < best) {
                    d.move = step;
                    d.reason = "going around cover for a power cube";
                    best = cost;
                }
            }
            if (!std::isfinite(best) && terrainAware && strategy.risk(cube->p) <= .7 &&
                cube->confidence >= .8 && !s.nearTile(cube->p, Tile::gas, 95)) {
                d.move = cube->p - me;
                d.reason = "routing around walls for a power cube";
            }
        } else if (objectives && crate && !s.ballGame && !hostileNearby && !shot &&
                   len(crate->p - me) < 510 && !s.nearTile(crate->p, Tile::gas, 50)) {
            const auto offset = crate->p - me;
            if (len(offset) <= range && (lob || !s.blocked(me, crate->p, true))) {
                shot = offset;
                d.move = {};
                attack();
                d.reason = "opening an isolated power cube box";
            } else if (!s.blocked(me, crate->p)) {
                d.move = offset;
                d.reason = "approaching an isolated power cube box";
            }
        }
        if (objectives && ball) {
            const bool allyHasBall = ballAlly && allyToBall < 60 && allyToBall + 18 < ballDistance &&
                                     allyToBall + 16 < enemyToBall;
            const bool enemyHasBall = ballEnemy && enemyToBall < 60 && enemyToBall + 18 < ballDistance &&
                                      enemyToBall + 16 < allyToBall;
            if (allyHasBall && !shot && len(ballAlly->p - me) < 510) {
                const double wing = me.x < ballAlly->p.x ? -1 : 1;
                const V support = ballAlly->p + V(wing * 155, -95) - me;
                d.move = len(support) > 65 ? support : V{};
                d.reason = "supporting the teammate with the ball";
            } else if (enemyHasBall && !(shot && enemy == ballEnemy) && len(ballEnemy->p - me) <= 460) {
                auto lead = ballEnemy->velocity * std::clamp(frameAge + .1, .1, .32);
                if (len(lead) > 80)
                    lead = norm(lead, 80);
                const V projected = ballEnemy->p + lead;
                const V lane = ballGoal ? *ballGoal - projected : V(0, 260);
                const V defense = projected + norm(lane, std::min(130., .5 * len(lane))) - me;
                d.move = len(defense) > 45 ? defense : V{};
                d.reason = "intercepting the ball carrier";
            } else if (!allyHasBall && !enemyHasBall && ballDistance >= 28 && ballDistance <= 450 &&
                       allyToBall > ballDistance - 40 && enemyToBall > ballDistance + 35 &&
                       (!enemy || distance > std::max(155., ballDistance - 30.)) &&
                       !s.blocked(ball->p, ball->p)) {
                d.move = ball->p - me;
                d.reason = "moving to the loose ball";
            }
        }
        if ((adaptiveCombat || knockout) && nearbyFoes > nearbyAllies + 1) {
            auto cover = findCover(s, me, d.move, std::max(range, 450.));
            if (len(cover) < 1 && enemy && d.move.dot(enemy->p - me) > 0) {
                const V away = norm(me - enemy->p);
                if (clearEscape(s, me, away))
                    cover = away;
            }
            if (len(cover) > 1) {
                d.move = cover;
                d.reason = "taking cover from multiple enemies";
            }
        }
        if (knockout && ally && enemy && (nearbyAllies == 0 || nearbyFoes > nearbyAllies + 1) &&
            (d.move.dot(enemy->p - me) > 0 || nearbyFoes > nearbyAllies + 1)) {
            V regroup;
            double best = 730;
            for (const auto &friendUnit : s.units) {
                if (friendUnit.kind != "teammate" || friendUnit.confidence < .65 ||
                    friendUnit.health.value_or(1.) < .35 || s.blocked(friendUnit.p, friendUnit.p))
                    continue;
                auto toward = friendUnit.p - me;
                const double dist = len(toward);
                if (dist < 110 || dist >= best || toward.dot(enemy->p - me) > 0)
                    continue;
                const auto step = norm(toward, dist - 80);
                if (s.blocked(me, me + step) || std::ranges::any_of(s.units, [&](const Object &u) {
                        if (u.kind != "enemy" || u.confidence < .65)
                            return false;
                        const auto projection = std::clamp((u.p - me).dot(step) / step.dot(step), 0., 1.);
                        auto nearest = me + step * projection;
                        return len(u.p - nearest) < std::min(235., len(u.p - me) - 12) &&
                               !s.blocked(u.p, nearest, true);
                    }))
                    continue;
                regroup = step;
                best = dist;
            }
            if (len(regroup) > 1) {
                d.move = regroup;
                d.reason = "regrouping in knockout";
            }
        }
        if (objectives && s.gemGame && s.gemLead) {
            const auto carrier = std::ranges::find_if(
                s.units, [](const auto &u) { return u.kind == "teammate" && u.gemCarrier; });
            if (p->gemCarrier) {
                d.move = {};
                d.reason = "protecting the gem lead";
                for (auto step : {V(0, 130), V(92, 92), V(-92, 92), V(115, 38), V(-115, 38)}) {
                    if (s.blocked(me, me + step) || std::ranges::any_of(s.units, [&](const Object &u) {
                            return u.kind == "enemy" && len(u.p - me - step) < 320 &&
                                   len(u.p - me - step) + 12 < len(u.p - me);
                        }))
                        continue;
                    d.move = step;
                    d.reason = "falling back with the gem lead";
                    break;
                }
            } else if (carrier != s.units.end() && len(carrier->p - me) < 510 &&
                       nearbyFoes <= nearbyAllies + 1) {
                const V escort = carrier->p + V(me.x < carrier->p.x ? -138 : 138, -80) - me;
                if (len(escort) > 50 && !s.blocked(me, me + escort)) {
                    d.move = escort;
                    d.reason = "covering the gem carrier";
                }
            }
        }
        if (objectives && showdown && !contestedCube && (adaptiveCombat || follower)) {
            const bool stronger = real && enemy->cubes >= (p->cubes < 0 ? 5 : p->cubes + 3);
            const bool waiting = (duo || trio) && t < protectUntil;
            const bool lastCircle = s.mode == "solo_showdown" && !enemy && !cube && !crate &&
                                    s.nearTile(me, Tile::gas, 340) && !s.nearTile(me, Tile::gas, 90) &&
                                    !occluded;
            const bool exposed = real && distance < 540 && !s.blocked(me, enemy->p, true);
            const double hp = s.playerHealth.value_or(p->health.value_or(.75));
            const bool finish = exposed && !enemy->shielded && shot && !s.ammoEmpty && enemy->health &&
                                !enemy->ambiguousHealth && *enemy->health <= .25 && hp > .4 &&
                                nearbyFoes <= nearbyAllies + 1;
            double advantage = 0;
            if (exposed) {
                advantage = hp - enemy->health.value_or(hp);
                if (enemy->shielded || immune)
                    advantage -= .22;
                if (enemy->cubes >= 0 && p->cubes >= 0)
                    advantage += .10 * std::clamp(p->cubes - enemy->cubes, -5, 5);
                if (enemy->reach > 0 && distance < enemy->reach && distance > range)
                    advantage -= .25;
                advantage += enemy->reloading ? .28 : enemy->ammoEstimate <= 1 ? .10 : 0.;
                if (s.ammoEmpty)
                    advantage -= .52;
                if (d.survivalSeconds > 0 && d.killSeconds > 0 && d.killSeconds + .12 > d.survivalSeconds)
                    advantage -= .35;
                if (auto it = forecast.opponents.find(enemy->id);
                    it != forecast.opponents.end() && t - it->second.first >= .3)
                    advantage -= .12 * it->second.pressure;
                advantage += .16 * std::min(nearbyAllies, 2);
            }
            const bool outnumbered = nearbyFoes > nearbyAllies + 1;
            const bool exposedReload = exposed && s.ammoEmpty && !s.ammoUncertain && !enemy->reloading &&
                                       distance <= (enemy->reach > 0 ? enemy->reach + 40 : 440);
            const bool poorTrade = exposed && !finish &&
                                   (exposedReload || advantage < (finals ? -.42 : -.30) + .05 * s.caution ||
                                    (stronger && nearbyAllies == 0) || outnumbered);
            if (lastCircle) {
                d.reason = "holding safe showdown ground";
                d.move = {};
            } else if (waiting || poorTrade) {
                struct Threat {
                    V position, future;
                    double distance;
                };
                cv::AutoBuffer<Threat, 12> threats(s.units.size());
                size_t count = 0;
                for (const auto &u : s.units) {
                    if (u.kind != "enemy" || u.confidence < .65 || len(u.p - me) >= 730)
                        continue;
                    V future = u.p;
                    if (u.predictable && s.cameraReliable && len(u.velocity) > 30) {
                        auto ahead = u.p + u.velocity * .18;
                        if (!s.blocked(u.p, ahead, false, 8))
                            future = ahead;
                    }
                    threats[count++] = {u.p, future, std::min(550., len(me - future))};
                }
                V best;
                double score = -1e9;
                for (int k = 0; k <= 16; ++k) {
                    const V step = k == 16 ? V{} : V(std::cos(k * CV_PI / 8), std::sin(k * CV_PI / 8)) * 110;
                    const V goal = me + step;
                    if (s.blocked(me, goal) || s.nearTile(goal, Tile::gas, 48))
                        continue;
                    double value = (s.nearTile(goal, Tile::bush) ? 38 : 0) - .08 * len(step);
                    if (s.nearTile(goal, Tile::wall, 65))
                        value += lob ? 36 : 18;
                    V pressure{};
                    int openLines = 0;
                    for (size_t j = 0; j < count; ++j) {
                        const auto &threat = threats[j];
                        const double gap = len(goal - threat.future);
                        value += std::min(550., gap) - threat.distance;
                        if (s.blocked(threat.position, goal, true))
                            value += 145;
                        else if (gap < 550) {
                            pressure += norm(threat.future - goal, 1);
                            ++openLines;
                        }
                    }
                    if (openLines >= 2)
                        value -= 90 * (openLines - len(pressure));
                    if ((duo || trio) && ally)
                        value -= .35 * std::max(0., len(goal - ally->p) - 320);
                    if (len(s.gas) > 0 && s.nearTile(goal, Tile::gas, 110))
                        value -= 75;
                    if (headingAt >= 0 && t - headingAt < .25)
                        value += 12 * heading.dot(norm(step, 1));
                    if (value > score) {
                        best = step;
                        score = value;
                    }
                }
                d.move = best;
                d.reason = waiting ? "waiting in cover for respawn" : "surviving showdown pressure";
                escapeUntil = headingAt = -1;
            } else if ((duo || trio) && nearbyFoes <= nearbyAllies + 1) {
                const Object *help = nullptr, *second = nullptr;
                for (const auto &u : s.units) {
                    if (u.kind != "teammate" || u.confidence < .65 || len(u.p - me) > 680 ||
                        s.blocked(u.p, u.p))
                        continue;
                    if (&u != ally)
                        second = &u;
                    const bool withdrawing =
                        forecasting && real && u.predictable && u.velocity.dot(norm(enemy->p - u.p, 1)) < -80;
                    if (u.health && *u.health <= (withdrawing ? .60 : .40) &&
                        (!help || *u.health < *help->health))
                        help = &u;
                }
                if (help && real && len(help->p - enemy->p) < 380 &&
                    (len(help->p - me) > 145 || (forecasting && d.role == "frontline"))) {
                    if (forecasting)
                        strategy.rescue(s, *p, *help, *enemy, range, d);
                    else {
                        const V support = norm(help->p - me, 100);
                        if (clearEscape(s, me, support) &&
                            len(enemy->p - me - support) > std::min(160., safe)) {
                            d.move = support;
                            d.reason = "supporting wounded teammate";
                        }
                    }
                } else if (ally && ally->confidence >= .65 && len(ally->p - me) > 440 && real && !shot &&
                           !finish && d.move.dot(ally->p - me) < 0 &&
                           clearEscape(s, me, norm(ally->p - me, 90))) {
                    d.move = norm(ally->p - me, 90);
                    d.reason = "regrouping before pursuit";
                } else if (!enemy && d.reason == "no visible target") {
                    const Object *guide = ally ? ally : s.get("teammate_indicator");
                    if (guide && guide->confidence >= .65) {
                        V anchor = trio && second ? (second->p + guide->p) * .5 : guide->p;
                        if (trio && second && s.blocked(anchor, anchor))
                            anchor = guide->p;
                        const V approach = norm(anchor - me);
                        const bool direct = clearEscape(s, me, approach);
                        const bool regroup = terrainAware && guide->kind == "teammate" &&
                                             !s.nearTile(anchor, Tile::gas, 75) &&
                                             !s.blocked(anchor, anchor) && strategy.risk(anchor) < .8;
                        if (len(anchor - me) > (duo ? 185 : 220) && (direct || regroup)) {
                            d.move = regroup && s.blocked(me, anchor) ? anchor - me : approach;
                            d.reason = duo ? "rejoining duo partner" : "regrouping with trio";
                        }
                    }
                }
            }
        }
        if (objectives && showdown && !real && len(s.gas) > 0 && s.nearTile(me, Tile::gas, 115) &&
            !s.nearTile(me, Tile::gas, 24) &&
            (d.reason == "holding safe showdown ground" || d.reason == "waiting in cover for respawn" ||
             len(d.move) <= 1)) {
            const V inward = norm(s.gas);
            for (V step : {inward, norm(inward + V(-inward.y, inward.x)), norm(inward + V(inward.y, -inward.x))}) {
                if (clearEscape(s, me, step) && !s.nearTile(me + step, Tile::gas, 65)) {
                    d.move = step;
                    d.reason = "moving ahead of gas";
                    headingAt = -1;
                    break;
                }
            }
        }
        if (objectives && showdown && len(d.move) > 1 && d.reason != "waiting in cover for respawn" &&
            d.reason != "surviving showdown pressure" && s.nearTile(me + norm(d.move, 125), Tile::gas, 84) &&
            !s.nearTile(me, Tile::gas, 24)) {
            const V inward = norm(len(s.gas) > 0 ? s.gas : s.gasDirection(me + norm(d.move, 80)), 100);
            if (len(inward) > 1 && clearEscape(s, me, inward) && !s.nearTile(me + inward, Tile::gas, 84) &&
                (!real || len(enemy->p - me - inward) >= std::min(distance, 230.))) {
                d.move = inward;
                d.reason = "moving ahead of gas";
                headingAt = -1;
            }
        }
        if (len(s.gas) > 0 && (team || survive || rush) && norm(d.move, 1).dot(norm(s.gas, 1)) < -.1 &&
            clearEscape(s, me, norm(s.gas)))
            d.move = norm(s.gas);
    }
    if (forecasting && real && !immune && ((!lob && !melee) || d.reason == "surviving showdown pressure") &&
        hold < 0 && !d.protectAttack &&
        (d.reason == "target in range" || d.reason == "closing on target" || d.reason == "waiting for ammo" ||
         d.reason == "uncertain ammo retry delay" || d.reason == "surviving showdown pressure") &&
        superAt != t && gadgetAt != t && len(d.move) > 1 && t >= escapeUntil) {
        const auto prior = d.reason;
        forecast.choose(s, *p, *enemy, range, t, d);
        if (d.reason != prior)
            headingAt = detourUntil = -1;
    }
    const double approachUntil = detourUntil;
    if (forecasting && hold < 0 && !d.protectAttack && superAt != t && t >= escapeUntil &&
        (!enemy || (real && !immune && !lob))) {
        const auto prior = d.reason;
        strategy.move(s, *p, enemy, cube, range, t, d, priorCourse);
        if (d.reason != prior)
            headingAt = detourUntil = -1;
    }
    const bool soloPatrol = script.commands.empty() && terrainAware && s.mode == "solo_showdown" &&
                            !enemy && !ally && !occluded && !cube && !crate && !d.healing &&
                            (d.reason == "holding safe showdown ground" || d.reason == "moving ahead of gas" ||
                             (d.reason == "no visible target" && (rush || survive) &&
                              (t < patrolUntil || s.nearTile(me, Tile::gas, 340))));
    if (soloPatrol) {
        const bool hidden = s.nearTile(me, Tile::bush, 12) && !s.nearTile(me, Tile::gas, 150);
        if (!hidden)
            coverSince = -1;
        else if (coverSince < 0)
            coverSince = t;
        if (hidden && t - coverSince < 1.1 && t >= patrolUntil) {
            d.move = {};
            d.reason = "holding safe showdown ground";
        } else {
            const V next = me + patrolDirection * 116;
            if (t >= patrolUntil || len(patrolDirection) < .5 || !clearEscape(s, me, next - me) ||
                s.nearTile(next, Tile::gas, 75) || patrolDirection.dot(norm(s.gas, 1)) < -.2) {
                patrolDirection = safeSoloDirection(s, me, patrolDirection, strategy);
                patrolUntil = t + 1.1;
            }
            if (len(patrolDirection) > .5) {
                d.move = patrolDirection * 100;
                d.reason = s.nearTile(me, Tile::gas, 150) ? "moving ahead of gas"
                                                          : "holding safe showdown ground";
            }
        }
    } else {
        coverSince = patrolUntil = -1;
        patrolDirection = {};
    }
    if (opts.value("unstuck", false) && opts.value("camera_compensation", false) && !s.terrain.empty() &&
        len(d.move) > 1) {
        travel -= camera;
        if (watchSince < 0 || len(me - watchOrigin + travel) > 38) {
            watchSince = t;
            watchOrigin = me;
            travel = {};
        }
        const auto forward = norm(d.move, 92);
        const double configuredDelay = opts.value("stuck_delay", 2.4);
        const bool stalled = showdown && script.commands.empty() && s.cameraReliable && motionSince >= 0 &&
                             t - motionSince > .55 && !d.healing && hold < 0 &&
                             (motionAccepted || t - firstActive > 1.15);
        const double stuckDelay = stalled ? std::min(configuredDelay, .72)
                                          : s.blocked(me, me + forward) ? std::min(configuredDelay, .85)
                                                                         : configuredDelay;
        if (t >= escapeUntil && t - watchSince >= stuckDelay) {
            auto side = norm(V(-d.move.y, d.move.x), 88);
            if (escape.dot(side) > 0)
                side = -side;
            escape = {};
            double bestExit = -1e6;
            for (V attempt : {side, -side, -norm(d.move, 80), norm(side - forward), norm(-side - forward)}) {
                if (!clearEscape(s, me, attempt))
                    continue;
                const V next = me + attempt;
                double score = 0;
                for (V extension : {attempt, forward, norm(attempt + forward)})
                    if (len(extension) > 1 && !s.blocked(next, next + extension))
                        score += 1;
                if (s.nearTile(next, Tile::gas, 70))
                    score -= 5;
                if (showdown) {
                    score -= strategy.risk(next);
                    if (norm(attempt, 1).dot(priorCourse) < -.6)
                        score -= 1.5;
                }
                if (score > bestExit) {
                    bestExit = score;
                    escape = attempt;
                }
            }
            if (showdown && !real && !cube && !crate && !occluded && len(escape) > 1) {
                exploration = norm(escape);
                exploreUntil = t + 1.35;
            }
            if (soloPatrol && len(escape) > 1) {
                patrolDirection = norm(escape, 1);
                patrolUntil = t + 1.15;
            }
            escapeUntil = t + std::clamp(opts.value("escape_time", 1.4), .15, stalled ? .68 : 2.);
            watchSince = escapeUntil;
            watchOrigin = me;
            travel = {};
        }
        if (t < escapeUntil && len(escape) > 1 && clearEscape(s, me, escape)) {
            d.move = escape;
            d.reason = "recovering from no movement";
        }
    } else
        watchSince = -1;
    if (s.nearTile(me, Tile::gas, 24) && s.blocked(me, me)) {
        d.move = escapeGas(s, me);
        d.reason = len(d.move) > 1 ? "escaping poison gas" : "no safe route";
        exploreUntil = detourUntil = 0;
        headingAt = -1;
        return d;
    }
    if (script.commands.empty() && terrainAware) {
        if (const auto dodge = evadeProjectiles(s, *p, d.move, t, camera, frameAge); len(dodge) > 1) {
            d.move = dodge;
            d.reason = "dodging incoming fire";
            forecast.baitTarget = 0;
            exploreUntil = detourUntil = 0;
            heading = norm(dodge, 1);
            headingAt = t;
            return d;
        }
    }
    const auto pathStart = now();
    if (opts.value("pathfinding", false)) {
        if (script.commands.empty() && d.reason == "no visible target" && !occluded && !ally && !survive &&
            len(d.move) > 1 && len(s.gas) < 1) {
            if (t < exploreUntil && len(exploration) > 1 && clearEscape(s, me, norm(exploration, 96))) {
                d.move = exploration;
                d.reason = "exploring clear ground";
            } else if (s.blocked(me, me + norm(d.move, 110)) ||
                       (showdown && priorCourse.dot(norm(d.move, 1)) < -.45)) {
                exploration = exploreRoute(s, me, d.move, showdown ? priorCourse : V{});
                if (len(exploration) > 1) {
                    exploreUntil = t + 2.8;
                    d.move = exploration;
                    d.reason = "exploring clear ground";
                }
            }
        } else if (d.reason != "recovering from no movement")
            exploreUntil = 0;
        const bool pursuing = enemy && distance > len(d.move) && norm(delta, 1).dot(norm(d.move, 1)) > .999 &&
                              script.commands.empty();
        const auto requested = pursuing ? delta : d.move;
        detour += camera;
        const bool keepRegroup = forecasting && ally && t < approachUntil && !previousTarget && real &&
                                 !targetLineClear && !shot && distance > 300 && d.actions.empty() &&
                                 !d.healing && d.localDanger < .25 && strategy.focusedAllyTarget != target &&
                                 (d.reason == "flanking from cover" || d.reason == "blocked firing line" ||
                                  d.reason == "moving to clear the shot") &&
                                 detourIntent.dot(norm(ally->p - me, 1)) > .65 &&
                                 priorCourse.dot(norm(detour - me, 1)) > .7 && len(detour - me) > 40 &&
                                 !s.nearTile(me, Tile::gas, 135) && clearEscape(s, me, detour - me);
        if (keepRegroup) {
            detourUntil = approachUntil;
            d.move = detour - me;
            d.reason = "going around obstacle";
        } else if (len(requested) < 1 || !s.blocked(me, me + requested)) {
            detour = {};
            detourUntil = 0;
        } else if (t < detourUntil && target == previousTarget && len(detour - me) > 22 &&
                   detourIntent.dot(norm(requested, 1)) > .65 && clearEscape(s, me, detour - me)) {
            d.move = detour - me;
            d.reason = "going around obstacle";
        } else {
            const V planned = route(s, me, requested);
            if (len(planned) < 1) {
                detour = {};
                detourUntil = 0;
                d.reason = "no safe route";
            } else {
                detour = me + planned;
                detourIntent = norm(requested, 1);
                detourUntil = t + .75;
                d.reason = "going around obstacle";
            }
            d.move = planned;
        }
    } else if (s.blocked(me, me + norm(d.move, 80))) {
        auto v = d.move;
        d.move = {};
        for (auto a : {V(v.x, 0), V(0, v.y), V(0, -100), V(-100, 0), V(0, 100), V(100, 0)})
            if (len(a) > 0 && !s.blocked(me, me + norm(a, 80))) {
                d.move = a;
                break;
            }
    }
    s.timing["path_ms"] = (now() - pathStart) * 1000;
    if (script.commands.empty() && terrainAware && len(d.move) > 1) {
        const auto desired = norm(d.move, 1);
        const double elapsed = t - headingAt;
        if (headingAt >= 0 && elapsed > 0 && elapsed < .32 && plan.reason.empty() &&
            d.reason != "holding safe showdown ground" && d.reason != "waiting in cover for respawn" &&
            d.reason != "surviving showdown pressure" && d.reason != "taking cover from multiple enemies" &&
            d.reason != "regrouping in knockout" &&
            d.reason != "seeking cover instead of contesting a cube" &&
            d.reason != "falling back with the gem lead" &&
            d.reason != "covering the gem carrier" && d.reason != "going around obstacle" &&
            d.reason != "recovering from no movement") {
            const double angle = std::atan2(heading.cross(desired), heading.dot(desired));
            const bool steady = showdown && !d.healing && len(s.gas) < 1 && !s.nearTile(me, Tile::gas, 135) &&
                                (!real || (distance > std::max(155., .7 * safe) && target == previousTarget)) &&
                                (d.reason == "exploring clear ground" || d.reason == "no visible target" ||
                                 d.reason == "waiting for ammo" || d.reason == "uncertain ammo retry delay" ||
                                 d.reason == "target in range" || d.reason == "seeking cover for indirect fire");
            const double turn = (steady ? 355. : 720.) * elapsed * (CV_PI / 180.);
            if (std::abs(angle) > turn) {
                const double step = std::copysign(turn, angle);
                const V smoothed(heading.x * std::cos(step) - heading.y * std::sin(step),
                                 heading.x * std::sin(step) + heading.y * std::cos(step));
                const auto stepPoint = me + smoothed * std::min(len(d.move), 95.);
                if (!s.blocked(me, stepPoint) &&
                    (!steady || !real || len(stepPoint - enemy->p) >= std::min(safe, distance - 10)) &&
                    (d.reason != "seeking cover for indirect fire" ||
                     s.blocked(me + smoothed * len(d.move), enemy->p, true)))
                    d.move = smoothed * len(d.move);
            }
        }
        heading = norm(d.move, 1);
        headingAt = t;
    } else
        headingAt = -1;
    return d;
}

void Brain::recoverMovement(const Scene &s, Decision &d, double t, V camera) {
    const auto *player = s.get("player");
    if (!player || !s.battleHud || len(d.move) <= 1) {
        motionSince = centeredSince = -1;
        lastDirection = {};
        return;
    }
    lastPosition = player->p;
    lastDirection = norm(d.move, 1);
    if (motionSince < 0) {
        motionOrigin = player->p;
        motionSince = t;
        return;
    }
    if (s.cameraReliable)
        motionOrigin += camera;
    if (len(player->p - motionOrigin) >= 8) {
        motionAccepted = true;
        motionOrigin = player->p;
        motionSince = t;
    }
    d.stationary = t - motionSince >= .1 - 1e-6;
    if (!d.stationary || !s.centeredMovement || firstActive < 0) {
        centeredSince = -1;
        return;
    }
    const bool spawn = !motionAccepted && t - firstActive <= 1.15;
    if (!spawn) {
        if (!s.cameraReliable || !s.mode.ends_with("showdown") || s.terrain.empty() ||
            player->confidence < .8 || !clearEscape(s, player->p, lastDirection * 62)) {
            centeredSince = -1;
            return;
        }
        if (centeredSince < 0)
            centeredSince = t;
        if (t - motionSince < .4 || t - centeredSince < .24)
            return;
    }
    if (t < nextMovementRetry)
        return;
    d.regrabMovement = true;
    centeredSince = -1;
    nextMovementRetry = t + (spawn ? .16 : 1.2);
}
