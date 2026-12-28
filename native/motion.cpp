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
bool Scene::blocked(V from, V to, bool shot, double radius) const {
    if (terrain.empty())
        return false;
    double sx = terrain.cols / 1920., sy = terrain.rows / 1080.;
    int steps = std::max(1, int(std::ceil(len(to - from) * std::max(sx, sy))));
    for (int k = 0; k <= steps; k++) {
        V p = from + (to - from) * (double(k) / steps);
        int r = shot ? 1 : int(std::ceil(radius * std::max(sx, sy))), cx = int(p.x * sx), cy = int(p.y * sy);
        if (cx < r || cy < r || cx + r >= terrain.cols || cy + r >= terrain.rows)
            return true;
        for (int y = -r; y <= r; y++) {
            auto row = terrain.ptr<uchar>(cy + y) + cx;
            int half = int(std::sqrt(r * r - y * y));
            for (int x = -half; x <= half; x++) {
                int c = row[x];
                if (c == 1 || c == 6 || c == 5 || (!shot && (c == 3 || c == 4 || c == 12 || c == 14)))
                    return true;
            }
        }
    }
    return false;
}
V route(const Scene &s, V from, V desired) {
    if (len(desired) < 1 || s.terrain.empty())
        return desired;
    auto forward = norm(desired, 110);
    if (!s.blocked(from, from + forward))
        return desired;
    // Local grid, swept edges and a conservative stop when no reachable cell improves the cost.
    constexpr int side = 15, mid = side / 2, start = mid * side + mid;
    auto point = [&](int i) { return from + V(i % side - mid, i / side - mid) * 24.; };
    auto h = [&](int i) { return len(point(i) - from - norm(desired, 145)) / 24; };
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
                if (d >= dist[j] || s.blocked(point(i), point(j)))
                    continue;
                if (dx && dy &&
                    (s.blocked(point(i), point(i + dx)) || s.blocked(point(i), point(i + dy * side))))
                    continue;
                parent[j] = i;
                dist[j] = d;
                open.emplace(d + h(j), j);
            }
    }
    for (int j = best; j != start; j = parent[j])
        if (!s.blocked(from, point(j)))
            return point(j) - from;
    return {};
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
    for (size_t j = 0; j < last.size(); j++)
        if (!used[j] && t - last[j].seen < .18 && memory.size() < 64) {
            auto ghost = last[j];
            ghost.confidence *= .7;
            ghost.p += shift;
            memory.push_back(ghost);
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
    if (hold >= 0 && t - hold >= charge + opts.value("hold_extra", 1.5)) {
        emit("up");
        hold = -1;
    }
    const Object *enemy = nullptr, *ally = nullptr, *cube = nullptr;
    double score = INFINITY;
    for (auto &u : s.units) {
        if (u.kind == "teammate" && (!ally || len(u.p - me) < len(ally->p - me)))
            ally = &u;
        if (u.kind == "power_cube" && (!cube || len(u.p - me) < len(cube->p - me)))
            cube = &u;
        if (u.kind != "enemy" && u.kind != "enemy_spawnable")
            continue;
        double cost = len(u.p - me) + (!lob && s.blocked(me, u.p, true) ? 4000 : 0) +
                      (u.kind == "enemy_spawnable" ? 80 : 0);
        if (opts.value("target_lock", true))
            cost += 35 * (1 - u.confidence) - (u.id == target ? 36 : 0);
        if (cost < score) {
            score = cost;
            enemy = &u;
        }
    }
    target = d.target = enemy ? enemy->id : 0;
    V delta = enemy ? enemy->p - me : V{};
    double distance = len(delta);
    bool hittable = enemy && (lob || !s.blocked(me, enemy->p, true)), real = enemy && enemy->kind == "enemy";
    auto attack = [&] {
        if (!hittable || distance > range)
            return;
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
        if (opts.value("predictive_aim", false) && !lob && range > 256 && distance > 40) {
            auto speed =
                opts.value("speeds", J::object()).value(name, opts.value("pixels_per_second", 1500.));
            auto aim = intercept(delta, enemy->velocity - p->velocity, speed,
                                 opts.value("latency_ms", 65.) / 1000., range);
            if (!aim || s.blocked(me, me + *aim, true)) {
                d.reason = aim ? "predicted path blocked" : "unreachable";
                return;
            }
            d.aim = norm(*aim, 95);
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
            if (hittable && distance <= range) {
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
                if (!s.blocked(me, me + attempt)) {
                    escape = attempt;
                    break;
                }
            escapeUntil = t + std::clamp(opts.value("escape_time", 1.4), .15, 2.);
            watchSince = escapeUntil;
            watchOrigin = me;
            travel = {};
        }
        if (t < escapeUntil) {
            d.move = escape;
            d.reason = "no progress near barrier";
        }
    } else
        watchSince = -1;
    if (opts.value("pathfinding", false)) {
        auto planned = route(s, me, d.move);
        if (len(planned) < 1 && len(d.move) > 1)
            d.reason = "no safe route";
        d.move = planned;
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
