#include "core.hpp"

namespace {
bool hostile(const Object &u) {
    return (u.kind == "enemy" || u.kind == "enemy_spawnable") && u.confidence >= .65;
}

ObjectivePlan heist(const Scene &s, V from, double range, bool indirect) {
    const Objective *home = nullptr, *away = nullptr;
    for (auto &safe : s.safes) {
        if (!safe.reliable())
            continue;
        if (safe.owner == Ownership::ally)
            home = &safe;
        if (safe.owner == Ownership::enemy)
            away = &safe;
    }
    const Object *priority = nullptr;
    double closest = 355;
    bool contested = false;
    for (auto &u : s.units) {
        if (!hostile(u))
            continue;
        contested |= len(u.p - from) < 400 && !s.blocked(u.p, from, true);
        if (!home)
            continue;
        const double distance = len(u.p - home->point);
        if (distance < closest && !s.blocked(u.p, home->point, true)) {
            priority = &u;
            closest = distance;
        }
    }
    if (priority) {
        const auto intercept = priority->p + norm(home->point - priority->p, std::min(80., closest * .5));
        return {priority, {}, intercept - from, "defending our safe"};
    }
    if (!away || contested)
        return {};
    const auto offset = away->point - from;
    if (len(offset) < 1)
        return {};
    const bool clear = indirect || !s.blocked(from, away->point, true);
    if (clear && len(offset) <= range)
        return {nullptr, offset, {}, "attacking the confirmed safe"};
    if (!clear) {
        const auto side = norm(V(-offset.y, offset.x), 1);
        for (auto length : {84., 138., 194.})
            for (double sign : {1., -1.}) {
                const auto step = side * length * sign;
                if (len(offset - step) <= range && !s.blocked(from, from + step) &&
                    !s.blocked(from + step, away->point, true))
                    return {nullptr, {}, step, "moving to a firing lane on the safe"};
            }
    }
    return {nullptr, {}, offset, "approaching the enemy safe"};
}

bool exposed(const Scene &s, V from, V to) {
    for (const auto &u : s.units) {
        if (!hostile(u))
            continue;
        const auto travel = to - from;
        const auto projection =
            std::clamp((u.p - from).dot(travel) / std::max(1., travel.dot(travel)), 0., 1.);
        for (double fraction : {projection, .25, .5, .75, 1.}) {
            const V at = from + travel * fraction;
            if (len(u.p - at) < 360 && !s.blocked(u.p, at, true))
                return true;
        }
    }
    return false;
}

ObjectivePlan hotZone(const Scene &s, V from) {
    ObjectivePlan plan;
    double best = INFINITY;
    bool known = false;
    for (auto &z : s.zones) {
        if (!z.reliable())
            continue;
        known = true;
        const auto inside = [&](V p) { return len(z.point - p) <= z.radius - 10; };
        const bool ally = std::ranges::any_of(s.units, [&](const Object &u) {
            return u.kind == "teammate" && u.confidence >= .65 && inside(u.p);
        });
        const double priority = (ally ? 500 : 0) + (z.owner == Ownership::ally ? 100 : 0);
        const auto consider = [&](V goal) {
            const bool stay = len(goal - from) < 1;
            const double cost = len(goal - from) + priority - (stay ? 125 : 0);
            if (cost >= best || !inside(goal) || s.blocked(from, goal) || exposed(s, from, goal))
                return;
            best = cost;
            plan = {nullptr,
                    {},
                    goal - from,
                    stay ? "holding a safe position in the zone" : "entering a safe zone"};
        };
        if (inside(from))
            consider(from);
        consider(z.point);
        for (int i = 0; i < 12; ++i) {
            const double angle = i * (CV_PI / 6);
            consider(z.point + V(std::cos(angle), std::sin(angle)) * (.68 * z.radius));
        }
    }
    if (known && plan.reason.empty())
        plan.reason = "no safe entry to the zone";
    return plan;
}
} // namespace

ObjectivePlan planObjective(const Scene &s, V from, double range, bool indirect) {
    if (s.mode == "heist")
        return heist(s, from, range, indirect);
    if (s.mode == "hot_zone")
        return hotZone(s, from);
    return {};
}
