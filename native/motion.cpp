#include "core.hpp"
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
    return !crop.empty() && cv::countNonZero(terrain(crop) == int(tile)) > 0;
}
static bool solidTile(Tile c, bool shot, bool avoidGas) {
    return c == Tile::wall || c == Tile::indestructibleWall || c == Tile::outOfBounds ||
           (!shot && (c == Tile::ropeFence || c == Tile::water || c == Tile::damage || (avoidGas && c == Tile::gas)));
}
bool Scene::blocked(V from, V to, bool shot, double radius, bool avoidGas) const {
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

static V escapeGas(const Scene &scene, V from) {
    const V outward = len(scene.gas) > 1 ? norm(scene.gas, 1) : V(0, 1);
    for (double distance : {72., 120., 192., 288., 384.}) {
        for (int i = 0; i < 16; ++i) {
            double angle = ((i + 1) / 2) * (i % 2 ? 1 : -1) * (CV_PI / 8);
            V direction(outward.x * std::cos(angle) - outward.y * std::sin(angle),
                        outward.x * std::sin(angle) + outward.y * std::cos(angle));
            const auto goal = from + direction * distance;
            if (!scene.blocked(goal, goal) && clearEscape(scene, from, direction * distance, false))
                return direction * std::min(distance, 100.);
        }
    }
    return {};
}

static V exploreRoute(const Scene &scene, V from, V preferred) {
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
            const auto cost = distance + .35 * std::abs(remaining - .75 * range) -
                              (scene.nearTile(goal, Tile::bush) ? 18 : 0);
            if (cost < bestCost) {
                bestCost = cost;
                best = goal - from;
            }
        }
    }
    return best;
}

static std::optional<V> indirectCover(const Scene &s, V from, V enemy, double range, double safe) {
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
            const auto cost = distance + .35 * std::abs(remaining - .8 * range);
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

static bool headsToGoal(const Scene &scene, V from, V step) {
    if (scene.ownGoal) {
        const auto toGoal = *scene.ownGoal - from;
        if (toGoal.dot(step) > 0 && len(step - toGoal) + 1 < len(toGoal))
            return true;
    }
    return scene.ballGame && from.y >= 660 && step.y > 1;
}

static V healingRetreat(const Scene &scene, const Tracker &tracks, V from, V previous, double t,
                        bool carrying) {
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
        if (distance > 720 || age < 0 || age > .8 || (age > 0 && !scene.nearTile(u.p, Tile::bush, 45)))
            continue;
        threats.push_back({u.p, distance, std::max(.25, 1. - age)});
    }
    if (threats.empty())
        return {};
    struct Exposure {
        double score = 0;
        int visible = 0;
    };
    const auto danger = [&](V point) {
        Exposure result;
        for (auto &enemy : threats) {
            double distance = len(enemy.point - point);
            result.score += enemy.weight * 1.5 * std::max(0., 215 - distance);
            if (distance < 565 && !scene.blocked(enemy.point, point, true)) {
                ++result.visible;
                result.score += enemy.weight * (565 - distance);
            }
        }
        return result;
    };
    const auto initial = danger(from);
    if (initial.score < 15)
        return {};
    const auto safeStep = [&](V step) {
        if (carrying && headsToGoal(scene, from, step))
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
    const auto cost = [&](V step, Exposure after) {
        const bool unknownBush = !inBush && (scene.nearTile(from + step, Tile::bush, 38) ||
                                             scene.nearTile(from + step * .5, Tile::bush, 24));
        return after.score + .12 * len(step) + 95 * after.visible - 13 * norm(step, 1).dot(previous) +
               (unknownBush ? 90. : 0.);
    };
    V result;
    double best = INFINITY;
    for (int i = 0; i < 16; ++i) {
        const double angle = i * (CV_PI / 8);
        const V dir(std::cos(angle), std::sin(angle));
        for (double dist : {75., 115., 175., 245.}) {
            const auto step = dir * dist;
            if (!safeStep(step))
                break;
            if (!clearEscape(scene, from, step))
                continue;
            const auto after = danger(from + step);
            if (after.score >= initial.score - 8 || (dist > 115 && after.visible >= initial.visible))
                continue;
            const double score = cost(step, after);
            if (score < best) {
                best = score;
                result = step;
            }
            if (after.score < 1)
                break;
        }
    }
    return result;
}

V route(const Scene &s, V from, V desired) {
    const double distance = len(desired);
    if (distance < 1 || s.terrain.empty())
        return desired;
    const auto forward = norm(desired, std::min(distance + 32, 110.));
    if (!s.blocked(from, from + forward))
        return desired;
    if (s.blocked(from, from))
        return fallbackRoute(s, from, desired);
    constexpr int side = 23, mid = side / 2, start = mid * side + mid, stride = 24;
    const V goal = from + norm(desired, std::clamp(distance, 155., 245.));
    const double sx = s.terrain.cols / 1920., sy = s.terrain.rows / 1080.;
    const int radius = cvCeil(22 * std::max(sx, sy));
    constexpr int reach = mid * stride;
    const cv::Rect area(
        cv::Point(cvFloor((from.x - reach) * sx) - radius - 2, cvFloor((from.y - reach) * sy) - radius - 2),
        cv::Point(cvCeil((from.x + reach) * sx) + radius + 3, cvCeil((from.y + reach) * sy) + radius + 3));
    const auto crop = area & cv::Rect(0, 0, s.terrain.cols, s.terrain.rows);
    cv::Mat1b obstacles(crop.size());
    for (int y = 0; y < crop.height; ++y) {
        const auto *tile = s.terrain.ptr<uchar>(crop.y + y) + crop.x;
        auto *row = obstacles.ptr<uchar>(y);
        for (int x = 0; x < crop.width; ++x)
            row[x] = solidTile(Tile(tile[x]), false, true) ? 255 : 0;
    }
    const auto footprint = cv::getStructuringElement(cv::MORPH_ELLIPSE, {2 * radius + 1, 2 * radius + 1});
    cv::dilate(obstacles, obstacles, footprint, {-1, -1}, 1, cv::BORDER_CONSTANT, cv::Scalar(255));
    const auto clear = [&](V a, V b) {
        const V step = b - a;
        const int steps = std::max(1, cvCeil(std::max(std::abs(step.x * sx), std::abs(step.y * sy))));
        for (int i = 0; i <= steps; ++i) {
            const auto p = a + step * (double(i) / steps);
            const int x = cvFloor(p.x * sx) - crop.x, y = cvFloor(p.y * sy) - crop.y;
            if (x < 0 || y < 0 || x >= crop.width || y >= crop.height || obstacles(y, x))
                return false;
        }
        return true;
    };
    auto point = [&](int i) { return from + V(i % side - mid, i / side - mid) * stride; };
    auto h = [&](int i) { return len(point(i) - goal) / stride; };
    using Entry = std::pair<double, int>;
    std::priority_queue<Entry, vector<Entry>, std::greater<Entry>> open;
    std::array<double, side * side> dist;
    dist.fill(1e6);
    dist[start] = 0;
    std::array<int, side * side> parent{};
    open.emplace(h(start), start);
    int best = start;
    while (!open.empty()) {
        auto [cost, i] = open.top();
        open.pop();
        if (cost > dist[i] + h(i) + 1e-5)
            continue;
        if (h(i) + dist[i] * .15 < h(best) + dist[best] * .15)
            best = i;
        if (h(i) < .72)
            break;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int u = i % side + dx, v = i / side + dy;
                if (u < 0 || u >= side || v < 0 || v >= side)
                    continue;
                int j = v * side + u;
                double d = dist[i] + std::hypot(dx, dy);
                if (d >= dist[j] || !clear(point(i), point(j)))
                    continue;
                if (dx && dy &&
                    (!clear(point(i), point(i + dx)) || !clear(point(i), point(i + dy * side))))
                    continue;
                parent[j] = i;
                dist[j] = d;
                open.emplace(d + h(j), j);
            }
    }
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
void Tracker::update(Scene &s, double t, bool smooth, V shift) {
    struct Pair {
        double cost;
        size_t i, j;
    };
    vector<Pair> pairs;
    for (auto &u : s.units) {
        u.id = 0;
        u.velocity = {};
    }
    for (size_t i = 0; i < s.units.size(); i++)
        for (size_t j = 0; j < last.size(); j++) {
            auto &u = s.units[i];
            auto &l = last[j];
            double dt = t - l.seen;
            if (u.kind != l.kind || dt <= 0 || dt > .28 || len(u.p - l.p - shift) > 1100 * dt + 42)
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
        auto v = (u.p - l.p - shift) / (t - l.seen);
        if (len(v) > 1100)
            v = norm(v, 1100);
        u.velocity = smooth && v.dot(l.velocity) > 0 ? v * .65 + l.velocity * .35 : v;
    }
    for (auto &u : s.units) {
        if (!u.id)
            u.id = next++;
        u.seen = t;
    }
    auto memory = s.units;
    for (size_t j = 0; j < last.size(); j++) {
        const auto &previous = last[j];
        const double memoryTime =
            previous.kind == "enemy" && s.nearTile(previous.p + shift, Tile::bush, 32) ? .8 : .18;
        if (!used[j] && t - previous.seen < memoryTime && memory.size() < 64) {
            auto ghost = last[j];
            ghost.confidence *= .7;
            ghost.p += shift;
            ghost.box.x += shift.x;
            ghost.box.y += shift.y;
            memory.push_back(ghost);
        }
    }
    last = std::move(memory);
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
    recoveryAt = -1;
    hold = -1;
    watchSince = -1;
    headingAt = -1;
    projectileTracks.clear();
    projectileAt = -1;
    evadeUntil = 0;
}

V Brain::evadeProjectiles(const Scene &scene, const Object &player, V preferred, double t, V camera, double frameAge) {
    const double dt = t - projectileAt;
    const bool continuous = projectileAt >= 0 && dt >= .015 && dt <= .24;
    vector<bool> used(projectileTracks.size());
    vector<ProjectileTrack> next;
    for (const auto &sample : scene.projectiles) {
        ProjectileTrack track{sample};
        size_t best = projectileTracks.size();
        double cost = INFINITY;
        if (continuous) {
            for (size_t i = 0; i < projectileTracks.size(); ++i) {
                const auto &prior = projectileTracks[i];
                const V offset = sample.point - prior.sample.point - camera;
                const double speed = len(offset) / dt;
                if (used[i] || speed < 265 || speed > 1900)
                    continue;
                const V direction = norm(offset, 1);
                if (std::abs(sample.axis.dot(direction)) < .66 ||
                    std::abs(prior.sample.axis.dot(direction)) < .66 ||
                    (prior.observations > 1 && norm(prior.velocity, 1).dot(direction) < .88))
                    continue;
                const double error = prior.observations > 1 ? len(prior.velocity * dt - offset) : len(offset) * .2;
                if (error < cost && error <= 45) {
                    cost = error;
                    best = i;
                }
            }
        }
        if (best < projectileTracks.size()) {
            used[best] = true;
            const auto &prior = projectileTracks[best];
            const V velocity = (sample.point - prior.sample.point - camera) / dt;
            track.velocity = prior.observations > 1 ? .7 * velocity + .3 * prior.velocity : velocity;
            track.observations = std::min(prior.observations + 1, 8);
            const V direction = norm(track.velocity, 1);
            double enemyOrigin = INFINITY, allyOrigin = INFINITY;
            for (const auto &u : scene.units) {
                if (u.kind != "enemy" && u.kind != "teammate")
                    continue;
                const V offset = u.p - sample.point;
                const double along = offset.dot(direction);
                const double across = std::abs(offset.cross(direction));
                if (along > 10 || along < -760 || across >= 85)
                    continue;
                double &origin = u.kind == "enemy" ? enemyOrigin : allyOrigin;
                origin = std::min(origin, across + .06 * std::abs(along));
            }
            track.fromEnemy = prior.fromEnemy || enemyOrigin + 15 < allyOrigin;
            track.fromAlly = prior.fromAlly || allyOrigin + 15 < enemyOrigin;
        }
        next.push_back(track);
    }
    projectileAt = t;
    projectileTracks = std::move(next);

    const double lag = std::clamp(frameAge + .018, .018, .22);
    vector<std::pair<V, V>> threats;
    for (const auto &track : projectileTracks) {
        if (track.observations < 3 || (!track.fromEnemy && (track.fromAlly || track.observations < 5)))
            continue;
        const V atDelivery = track.sample.point + track.velocity * lag;
        const V relative = atDelivery - player.p - player.velocity * lag;
        if (len(relative) > 400 || relative.dot(track.velocity) >= 0 ||
            scene.blocked(track.sample.point, player.p, true))
            continue;
        threats.emplace_back(relative, track.velocity);
    }
    const auto danger = [&](V movement) {
        double risk = 0;
        const V running = norm(movement, 305);
        for (const auto &[distance, velocity] : threats) {
            const V relative = velocity - running;
            const double speedSquared = relative.dot(relative);
            if (speedSquared < 1)
                continue;
            const double closest = -distance.dot(relative) / speedSquared;
            if (closest >= 0 && closest <= .48)
                risk = std::max(risk, (56 - len(distance + relative * closest)) * (1 - closest));
        }
        return risk;
    };
    const double initial = danger(preferred);
    if (initial < 9) {
        if (t < evadeUntil && len(evadeDirection) > 1 && !scene.blocked(player.p, player.p + evadeDirection) &&
            danger(evadeDirection) < 9)
            return evadeDirection;
        return {};
    }
    V dodge;
    double best = initial - 6;
    for (int i = 0; i < 12; ++i) {
        const double angle = i * (CV_PI / 6);
        const V step = V(std::cos(angle), std::sin(angle)) * 96;
        if (scene.blocked(player.p, player.p + step))
            continue;
        const double risk = danger(step) - 3 * norm(step, 1).dot(norm(preferred, 1)) -
                            (t < evadeUntil ? 2 * norm(step, 1).dot(norm(evadeDirection, 1)) : 0);
        if (risk < best) {
            best = risk;
            dodge = step;
        }
    }
    if (len(dodge) > 1) {
        evadeUntil = t + .17;
        evadeDirection = dodge;
    }
    return dodge;
}

Decision Brain::playBall(const Scene &scene, const Object &player, double t) {
    Decision d;
    d.protectAttack = true;
    if (hold >= 0) {
        d.actions = {"cancel_attack"};
        hold = -1;
    }
    const V from = player.p;
    const V up(0, -1);
    const V forward = norm(V(std::clamp((960 - from.x) / 1300., -.42, .42), -1), 1);
    d.reason = "carrying the ball forward";
    if (scene.terrain.empty())
        return d;
    const bool nearOwnGoal = scene.ownGoal && len(*scene.ownGoal - from) < 510;
    const bool pressured = std::ranges::any_of(scene.units, [&](const Object &u) {
        return u.kind == "enemy" && len(u.p - from) <= 235 && !scene.blocked(u.p, from, true);
    });
    if ((nearOwnGoal || pressured) && (kickAt < 0 || t - kickAt >= .42)) {
        V best;
        double quality = 0;
        vector<V> lanes{forward, up, norm(V(.56, -.83), 1), norm(V(-.56, -.83), 1),
                        norm(V(.87, -.49), 1), norm(V(-.87, -.49), 1)};
        for (const auto &u : scene.units) {
            const V ahead = u.p - from;
            if (u.kind == "teammate" && ahead.y < -115 && len(ahead) < 450)
                lanes.push_back(norm(ahead, 1));
        }
        for (const auto dir : lanes) {
            if (dir.y > -.24)
                continue;
            const V normal(-dir.y * 14, dir.x * 14);
            double clearance = 0;
            for (double distance : {175., 260., 350., 425.}) {
                const V to = from + dir * distance;
                if (scene.blocked(from, to, true) || scene.blocked(from + normal, to + normal, true) ||
                    scene.blocked(from - normal, to - normal, true))
                    break;
                clearance = distance;
            }
            if (clearance < 260)
                continue;
            if (scene.ownGoal) {
                const double crossing = (scene.ownGoal->y - from.y) / dir.y;
                if (crossing >= 0 && crossing <= clearance + 30 &&
                    std::abs(from.x + crossing * dir.x - scene.ownGoal->x) < 355)
                    continue;
            }
            const bool intercepted = std::ranges::any_of(scene.units, [&](const Object &u) {
                const V offset = u.p - from;
                const double along = offset.dot(dir);
                return u.kind == "enemy" && along > 0 && along < clearance + 30 &&
                       std::abs(offset.cross(dir)) < 60;
            });
            const double score = clearance + 120 * dir.dot(up) - (intercepted ? 195 : 0);
            if (score > quality) {
                best = dir;
                quality = score;
            }
        }
        if (len(best) > 0) {
            d.aim = norm(best, 95);
            d.actions = {"kick_ball"};
            d.reason = nearOwnGoal ? "clearing the ball away from goal" : "kicking the ball ahead";
            kickAt = t;
            hold = -1;
            return d;
        }
    }
    V destination = forward * 200;
    if (nearOwnGoal && from.y >= scene.ownGoal->y - 30 && std::abs(from.x - scene.ownGoal->x) < 365) {
        const double side = from.x < scene.ownGoal->x ? -1 : 1;
        destination = V(scene.ownGoal->x + side * 395 - from.x, -38);
    }
    d.move = route(scene, from, destination);
    return d;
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
    lastActive = t;
    tracks.update(s, t, opts.value("tracking", true), camera);
    auto me = p->p;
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
    const Object *ball = nullptr;
    for (const auto &unit : s.units)
        if (unit.kind == "ball" && unit.confidence >= .65 && (!ball || unit.confidence > ball->confidence))
            ball = &unit;
    const double ballDistance = ball ? len(ball->p - me) : INFINITY;
    if (s.carryingBall)
        ballHeldUntil = t + .22;
    const bool carrying = s.carryingBall ||
                          (t < ballHeldUntil && (s.ballGame || ball) && (!ball || ballDistance <= 150));
    if (t - healthSeen > 3.5)
        healing = false;
    const bool known = s.playerHealth && *s.playerHealth >= 0 && *s.playerHealth <= 1;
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
    if (!healing)
        retreatDirection = {};
    if (carrying) {
        d = playBall(s, *p, t);
        const bool protectingGoal = s.ownGoal && len(*s.ownGoal - me) < 510;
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
            headingAt = -1;
            return d;
        }
    }
    if (healing && script.commands.empty()) {
        d.healing = true;
        d.protectAttack = true;
        if (hold >= 0) {
            d.actions = {"cancel_attack"};
            hold = -1;
        }
        target = 0;
        watchSince = headingAt = -1;
        detourUntil = escapeUntil = exploreUntil = 0;
        if (s.nearTile(me, Tile::gas, 24) && s.blocked(me, me)) {
            d.move = escapeGas(s, me);
            d.reason = len(d.move) > 1 ? "escaping poison gas" : "no safe route";
            return d;
        }
        d.move = healingRetreat(s, tracks, me, retreatDirection, t, carrying);
        d.reason = len(d.move) > 1 ? "retreating to heal" : "waiting for healing";
        retreatDirection = norm(d.move, 1);
        if (terrainAware) {
            if (const auto dodge = evadeProjectiles(s, *p, d.move, t, camera, frameAge); len(dodge) > 1) {
                d.move = dodge;
                d.reason = "dodging incoming fire";
            }
        }
        return d;
    }
    const bool pickingUpBall = ball && ballDistance <= 98 &&
                               std::ranges::none_of(s.units, [&](const Object &u) {
                                   return (u.kind == "enemy" || u.kind == "teammate") &&
                                          len(u.p - ball->p) + 24 < ballDistance;
                               });
    auto emit = [&](string a) { d.actions.push_back(a); };
    d.protectAttack = pickingUpBall || t < ballHeldUntil || (kickAt >= 0 && t - kickAt < .42);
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
    const auto shotAt = [&](const Object &unit, bool currentLineClear) -> std::optional<V> {
        const auto offset = unit.p - me;
        const auto distance = len(offset);
        if (distance < 1 || distance > range || !currentLineClear)
            return {};
        if (!opts.value("predictive_aim", false) || lob || range <= 256 || distance <= 40 || charge > 0)
            return offset;
        const double speed =
            opts.value("speeds", J::object()).value(name, opts.value("pixels_per_second", 1500.));
        const double latency = std::max(opts.value("latency_ms", 65.) / 1000., frameAge);
        const bool cameraCompensated = opts.value("camera_compensation", false);
        const V atFiring = cameraCompensated ? offset - p->velocity * latency : offset;
        const V velocity = cameraCompensated ? unit.velocity : unit.velocity - p->velocity;
        auto aim = intercept(atFiring, velocity, speed, latency, range);
        if (!aim || s.blocked(me, me + *aim, true))
            return {};
        return aim;
    };
    const Object *enemy = nullptr, *ally = nullptr, *cube = nullptr;
    const bool objectives = opts.value("objectives", false) && script.commands.empty() && !s.terrain.empty();
    const Object *ballAlly = nullptr, *ballEnemy = nullptr;
    double allyToBall = INFINITY, enemyToBall = INFINITY;
    std::optional<V> shot;
    double score = INFINITY;
    bool targetLineClear = false;
    for (auto &u : s.units) {
        if (u.kind == "teammate" && (!ally || len(u.p - me) < len(ally->p - me)))
            ally = &u;
        if (u.kind == "power_cube" && (!cube || len(u.p - me) < len(cube->p - me)))
            cube = &u;
        if (ball && u.kind == "teammate" && len(u.p - ball->p) < allyToBall) {
            ballAlly = &u;
            allyToBall = len(u.p - ball->p);
        }
        if (u.kind != "enemy" && u.kind != "enemy_spawnable")
            continue;
        const double toBall = ball && u.kind == "enemy" ? len(u.p - ball->p) : INFINITY;
        if (toBall < enemyToBall) {
            ballEnemy = &u;
            enemyToBall = toBall;
        }
        const bool currentLineClear = lob || !s.blocked(me, u.p, true);
        const auto aim = shotAt(u, currentLineClear);
        double cost = len(u.p - me) + (u.kind == "enemy_spawnable" ? 80 : 0);
        if (objectives && toBall <= 62)
            cost -= 100 * (1 - toBall / 85);
        if (!aim)
            cost += currentLineClear ? 850 : 4000;
        if (opts.value("target_lock", true))
            cost += 35 * (1 - u.confidence) - (u.id == target ? 36 : 0);
        if (cost < score) {
            score = cost;
            enemy = &u;
            shot = aim;
            targetLineClear = currentLineClear;
        }
    }
    const Object *occluded = nullptr;
    if (!enemy && target && opts.value("tracking", true)) {
        const auto remembered = std::ranges::find_if(tracks.last, [&](const Object &u) {
            return u.id == target && u.kind == "enemy" && t > u.seen && s.nearTile(u.p, Tile::bush);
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
        if (attackAt >= 0 && t - attackAt < opts.value("shot_interval", 0.))
            return;
        if (s.ammoEmpty) {
            d.waitedForAmmo = true;
            return;
        }
        d.aim = norm(*shot, 95);
        attackAt = t;
        emit("attack");
    };
    const auto type = info.contains("super_type") && info["super_type"].is_string()
                          ? info["super_type"].get<string>()
                          : "";
    const bool mobile = type == "charge" || type == "dash";
    const bool ignoresWalls = info.contains("ignore_walls_for_supers") && info["ignore_walls_for_supers"] == true;
    const auto canSuper = [&] {
        if (d.protectAttack || !s.super || hold >= 0 || !real || sr < 0 ||
            (superAt >= 0 && t - superAt < opts.value("super_interval", 0.)))
            return false;
        if (mobile)
            return melee && terrainAware && clearApproach(s, me, *enemy, range, sr);
        if (!ignoresWalls && s.blocked(me, enemy->p, true))
            return false;
        return type == "spawnable" || type == "other" ||
               ((type == "damage" || type == "other_target") && distance <= sr);
    };
    const auto useSuper = [&] {
        if (mobile || (type == "damage" && !ignoresWalls && sr >= 300))
            d.superAim = norm(delta, 95);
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
            else if (!d.protectAttack && real && s.hyper && line == "use_hypercharge()")
                emit("hypercharge");
            else if (!d.protectAttack && real && s.gadget && line == "use_gadget()")
                emit("gadget");
        }
    } else {
        if (enemy) {
            if (canSuper()) {
                if (s.hyper)
                    emit("hypercharge");
                useSuper();
            }
            if (shot) {
                if (!d.protectAttack && real && s.gadget && hold < 0 && (!rush || t - gadgetAt > 3)) {
                    emit("gadget");
                    gadgetAt = t;
                }
                attack();
            }
            d.move = distance > safe ? delta : -delta;
            if (rush) {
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
            if (d.protectAttack)
                d.reason = releaseExpiredHold ? "charge timed out" : "protecting ball pickup";
            else if (d.waitedForAmmo)
                d.reason = "waiting for ammo";
            else if (hold >= 0)
                d.reason = "charging attack";
            else if (mobile && len(d.superAim) > 1)
                d.reason = "closing with a directed super";
            else if (shot)
                d.reason = "target in range";
            else
                d.reason = targetLineClear ? "closing on target" : "blocked firing line";
            if (terrainAware && indirect && shot) {
                if (auto cover = indirectCover(s, me, enemy->p, range, safe)) {
                    d.move = *cover;
                    d.reason = len(*cover) > 1 ? "seeking cover for indirect fire" : "firing from cover";
                }
            } else if (terrainAware && !targetLineClear && distance <= range) {
                const double keepDistance = longRange ? std::min(distance, .52 * range) : 0;
                if (const auto flank = findFiringPosition(s, me, enemy->p, range, keepDistance); len(flank) > 1) {
                    d.move = flank;
                    d.reason = "moving to clear the shot";
                }
            }
        } else if (occluded && !ally) {
            d.reason = "last seen near bushes";
            const auto offset = occluded->p - me;
            if (len(offset) > std::max(safe, 60.))
                d.move = offset;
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
        if (objectives && cube && cube->confidence >= .65 &&
            len(cube->p - me) <= 390 && (!enemy || distance > len(cube->p - me) + 180) &&
            !s.blocked(me, cube->p)) {
            d.move = cube->p - me;
            d.reason = "collecting a nearby power cube";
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
            } else if (enemyHasBall && !shot && len(ballEnemy->p - me) <= 460) {
                const V defense = ballEnemy->p + V(0, 130) - me;
                if (ballEnemy->p.y > me.y - 20 || distance > range || !targetLineClear) {
                    d.move = len(defense) > 45 ? defense : V{};
                    d.reason = "intercepting the ball carrier";
                }
            } else if (!allyHasBall && !enemyHasBall && ballDistance >= 28 && ballDistance <= 450 &&
                       allyToBall > ballDistance - 40 && enemyToBall > ballDistance + 35 &&
                       (!enemy || distance > std::max(155., ballDistance - 30.)) && !s.blocked(ball->p, ball->p)) {
                d.move = ball->p - me;
                d.reason = "moving to the loose ball";
            }
        }
        if (terrainAware && (rush || survive || team)) {
            if (const auto cover = findCover(s, me, d.move, range); len(cover) > 1) {
                d.move = cover;
                d.reason = "taking cover from multiple enemies";
            }
        }
        if (len(s.gas) > 0 && (team || survive || rush))
            d.move = norm(s.gas);
    }
    if (opts.value("unstuck", false) && opts.value("camera_compensation", false) && !s.terrain.empty() &&
        len(d.move) > 1) {
        travel -= camera;
        if (watchSince < 0 || len(me - watchOrigin + travel) > 38) {
            watchSince = t;
            watchOrigin = me;
            travel = {};
        }
        if (t >= escapeUntil && t - watchSince >= opts.value("stuck_delay", 2.4)) {
            auto side = norm(V(-d.move.y, d.move.x), 88);
            escape = {};
            for (V attempt : {side, -side, -norm(d.move, 80)})
                if (clearEscape(s, me, attempt)) {
                    escape = attempt;
                    break;
                }
            escapeUntil = t + std::clamp(opts.value("escape_time", 1.4), .15, 2.);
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
        if (const auto outward = escapeGas(s, me); len(outward) > 1) {
            d.move = outward;
            d.reason = "escaping poison gas";
            exploreUntil = detourUntil = 0;
            headingAt = -1;
            return d;
        }
    }
    if (script.commands.empty() && terrainAware) {
        if (const auto dodge = evadeProjectiles(s, *p, d.move, t, camera, frameAge); len(dodge) > 1) {
            d.move = dodge;
            d.reason = "dodging incoming fire";
            exploreUntil = detourUntil = 0;
            heading = norm(dodge, 1);
            headingAt = t;
            return d;
        }
    }
    if (opts.value("pathfinding", false)) {
        if (script.commands.empty() && d.reason == "no visible target" && !occluded && !ally && !survive &&
            len(d.move) > 1 && len(s.gas) < 1) {
            if (t < exploreUntil && len(exploration) > 1 && !s.blocked(me, me + norm(exploration, 96))) {
                d.move = exploration;
                d.reason = "exploring clear ground";
            } else if (s.blocked(me, me + norm(d.move, 110))) {
                exploration = exploreRoute(s, me, d.move);
                if (len(exploration) > 1) {
                    exploreUntil = t + 2.8;
                    d.move = exploration;
                    d.reason = "exploring clear ground";
                }
            }
        } else
            exploreUntil = 0;
        if (len(d.move) < 1 || !s.blocked(me, me + norm(d.move, 110))) {
            detour = {};
            detourUntil = 0;
        } else if (t < detourUntil && len(detour) > 1 && detourIntent.dot(d.move) > 0 &&
                   clearEscape(s, me, detour)) {
            d.move = detour;
            d.reason = "going around obstacle";
        } else {
            const V requested = d.move;
            const V planned = route(s, me, requested);
            if (len(planned) < 1) {
                detour = {};
                detourUntil = 0;
                d.reason = "no safe route";
            } else {
                detour = planned;
                detourIntent = requested;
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
    if (script.commands.empty() && terrainAware && len(d.move) > 1) {
        const auto desired = norm(d.move, 1);
        const double elapsed = t - headingAt;
        if (headingAt >= 0 && elapsed > 0 && elapsed < .32 && d.reason != "taking cover from multiple enemies" &&
            d.reason != "seeking cover for indirect fire" &&
            d.reason != "recovering from no movement") {
            const double angle = std::atan2(heading.cross(desired), heading.dot(desired));
            const double turn = (15. + 500. * elapsed) * (CV_PI / 180.);
            if (std::abs(angle) > turn) {
                const double step = std::copysign(turn, angle);
                const V smoothed(heading.x * std::cos(step) - heading.y * std::sin(step),
                                 heading.x * std::sin(step) + heading.y * std::cos(step));
                if (!s.blocked(me, me + smoothed * std::min(len(d.move), 95.)))
                    d.move = smoothed * len(d.move);
            }
        }
        heading = norm(d.move, 1);
        headingAt = t;
    } else
        headingAt = -1;
    return d;
}
