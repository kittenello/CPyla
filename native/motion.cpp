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
                return direction * 100;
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
            previous.kind == "enemy" && s.nearTile(previous.p + shift, Tile::bush) ? .35 : .18;
        if (!used[j] && t - previous.seen < memoryTime && memory.size() < 64) {
            auto ghost = last[j];
            ghost.confidence *= .7;
            ghost.p += shift;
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
Decision Brain::decide(Scene &s, double t, const Script &script, const string &name, const J &info,
                       const J &opts, V camera) {
    Decision d;
    auto p = s.get("player");
    if (!p) {
        d.reason = "player missing";
        tracks = {};
        target = 0;
        hold = -1;
        return d;
    }
    tracks.update(s, t, opts.value("tracking", true), camera);
    auto me = p->p;
    auto &style = script.name;
    bool rush = style.starts_with("universal_smart"), survive = style.starts_with("showdown_survivor"),
         team = style.starts_with("team_showdown"), follower = style.starts_with("follower");
    double safe = info.at("safe_range"), range = info.at("attack_range"), sr = info.at("super_range"),
           charge = info.at("hold_attack");
    bool lob = info.value("ignore_walls_for_attacks", false);
    auto emit = [&](string a) { d.actions.push_back(a); };
    const bool releaseExpiredHold = hold >= 0 && t - hold >= charge + opts.value("hold_extra", 1.5);
    if (releaseExpiredHold) {
        emit("up");
        hold = -1;
    }
    const auto shotAt = [&](const Object &unit) -> std::optional<V> {
        const auto offset = unit.p - me;
        const auto distance = len(offset);
        if (distance < 1 || distance > range || (!lob && s.blocked(me, unit.p, true)))
            return {};
        if (!opts.value("predictive_aim", false) || lob || range <= 256 || distance <= 40 || charge > 0)
            return offset;
        const double speed =
            opts.value("speeds", J::object()).value(name, opts.value("pixels_per_second", 1500.));
        auto aim = intercept(offset, unit.velocity - p->velocity, speed,
                             opts.value("latency_ms", 65.) / 1000., range);
        if (!aim || s.blocked(me, me + *aim, true))
            return {};
        return aim;
    };
    const Object *enemy = nullptr, *ally = nullptr, *cube = nullptr;
    std::optional<V> shot;
    double score = INFINITY;
    for (auto &u : s.units) {
        if (u.kind == "teammate" && (!ally || len(u.p - me) < len(ally->p - me)))
            ally = &u;
        if (u.kind == "power_cube" && (!cube || len(u.p - me) < len(cube->p - me)))
            cube = &u;
        if (u.kind != "enemy" && u.kind != "enemy_spawnable")
            continue;
        const auto aim = shotAt(u);
        double cost = len(u.p - me) + (u.kind == "enemy_spawnable" ? 80 : 0);
        if (!aim)
            cost += !lob && s.blocked(me, u.p, true) ? 4000 : 850;
        if (opts.value("target_lock", true))
            cost += 35 * (1 - u.confidence) - (u.id == target ? 36 : 0);
        if (cost < score) {
            score = cost;
            enemy = &u;
            shot = aim;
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
    target = enemy ? enemy->id : occluded ? occluded->id : 0;
    d.target = enemy ? enemy->id : 0;
    V delta = enemy ? enemy->p - me : V{};
    double distance = len(delta);
    bool real = enemy && enemy->kind == "enemy";
    auto attack = [&] {
        if (!shot || releaseExpiredHold)
            return;
        d.aim = norm(*shot, 95);
        if (charge > 0) {
            if (hold < 0) {
                hold = t;
                emit("down");
            } else if (t - hold >= charge) {
                hold = -1;
                emit("up");
            }
            return;
        }
        emit("attack");
    };
    if (!script.commands.empty()) {
        for (auto &line : script.commands) {
            if (line.starts_with("movement")) {
                auto pos = line.find('('), comma = line.find(',');
                d.move = V(std::stoi(line.substr(pos + 1)), std::stoi(line.substr(comma + 1)));
            } else if (line == "attack()")
                attack();
            else if (real && s.super && line == "use_super()")
                emit("super");
            else if (real && s.hyper && line == "use_hypercharge()")
                emit("hypercharge");
            else if (real && s.gadget && line == "use_gadget()")
                emit("gadget");
        }
    } else {
        if (enemy) {
            string type = info.value("super_type", "damage");
            if (s.super && hold < 0 && real &&
                (info.value("ignore_walls_for_supers", false) || !s.blocked(me, enemy->p, true)) &&
                (distance <= sr || type == "spawnable" || type == "other" ||
                 ((name == "stu" || name == "surge") && type == "charge" && distance <= sr + range))) {
                if (s.hyper)
                    emit("hypercharge");
                emit("super");
            }
            if (shot) {
                if (real && s.gadget && hold < 0 && (!rush || t - gadgetAt > 3)) {
                    emit("gadget");
                    gadgetAt = t;
                }
                attack();
            }
            d.move = distance > safe ? delta : -delta;
            if (rush) {
                double inner = lob                         ? .45 * range
                               : range <= 256              ? 0
                               : safe == 0 && range <= 350 ? 0
                               : range >= 600              ? .35 * range
                                                           : std::max(.5 * safe, .30 * range);
                double outer = lob                         ? .55 * range
                               : range <= 256              ? .40 * range
                               : safe == 0 && range <= 350 ? .25 * range
                               : range >= 600              ? .75 * range
                                                           : .60 * range;
                auto strafe = V(-delta.y, delta.x) * (int(t / 2) % 2 ? -1. : 1.);
                d.move = norm(distance < inner ? -delta : distance > outer ? delta : strafe);
            }
            if (opts.value("pathfinding", false) && !lob && !s.terrain.empty() && distance <= range &&
                s.blocked(me, enemy->p, true)) {
                if (const auto flank = findFiringPosition(s, me, enemy->p, range); len(flank) > 1) {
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
            }
        }
        if (opts.value("objectives", false) && cube && (survive || team) &&
            (!enemy || distance > len(cube->p - me) + 180) && !s.blocked(me, cube->p))
            d.move = cube->p - me;
        if (len(s.gas) > 0 && (team || survive || rush))
            d.move = norm(s.gas);
    }
    if (opts.value("unstuck", false) && opts.value("camera_compensation", false) && len(d.move) > 1) {
        travel -= camera;
        if (watchSince < 0 || len(me - watchOrigin + travel) > 38) {
            watchSince = t;
            watchOrigin = me;
            travel = {};
        }
        if (t >= escapeUntil && t - watchSince >= opts.value("stuck_delay", 2.4) &&
            s.blocked(me, me + norm(d.move, 95))) {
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
            d.reason = "no progress near barrier";
        }
    } else
        watchSince = -1;
    if (s.nearTile(me, Tile::gas, 24) && s.blocked(me, me)) {
        if (const auto outward = escapeGas(s, me); len(outward) > 1) {
            d.move = outward;
            d.reason = "escaping poison gas";
            exploreUntil = detourUntil = 0;
            return d;
        }
    }
    if (opts.value("pathfinding", false)) {
        if (script.commands.empty() && !enemy && !occluded && !ally && !survive && len(d.move) > 1 &&
            len(s.gas) < 1) {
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
    return d;
}
