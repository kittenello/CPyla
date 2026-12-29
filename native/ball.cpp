#include "core.hpp"

namespace {
bool openLane(const Scene &scene, V from, V dir, double distance) {
    const V edge(-dir.y * 14, dir.x * 14);
    for (auto offset : {V{}, edge, -edge})
        if (scene.blocked(from + offset, from + offset + dir * distance, true))
            return false;
    return std::ranges::none_of(scene.units, [&](const Object &u) {
        const V relative = u.p - from;
        const double along = relative.dot(dir);
        return (u.kind == "enemy" || u.kind == "enemy_spawnable") && along > 0 && along < distance + 30 &&
               std::abs(relative.cross(dir)) < 60;
    });
}
} // namespace

bool Brain::crossesOwnGoal(V from, V direction) const {
    if (!ballGoal || std::abs(direction.y) < 1e-6)
        return false;
    const auto dir = norm(direction, 1);
    const double crossing = (ballGoal->y - from.y) / dir.y;
    return crossing >= 0 && crossing <= 510 && std::abs(from.x + crossing * dir.x - ballGoal->x) < 365;
}

bool Brain::unsafeKick(const Scene &s, V from, double t) const {
    if (kickAt < 0 || t - kickAt >= .42)
        return false;
    if (!s.carryingBall || crossesOwnGoal(from, kickAim))
        return true;
    if (goalShot && (!s.enemyGoal || !scoringGoal || len(*s.enemyGoal - *scoringGoal) >= 70))
        return true;
    return kickRange > 0 && !openLane(s, from, norm(kickAim, 1), kickRange);
}

Decision Brain::playBall(const Scene &scene, const Object &player, double t) {
    Decision d;
    d.protectAttack = true;
    if (hold >= 0) {
        d.actions = {"cancel_attack"};
        hold = -1;
    }
    const V from = player.p;
    const V forward = norm(V(std::clamp((960 - from.x) / 1300., -.42, .42), -1), 1);
    d.reason = scene.carryingBall ? "carrying the ball forward" : "confirming ball possession";
    if (scene.terrain.empty())
        return d;
    if (ballGoal && from.y >= ballGoal->y - 30 && std::abs(from.x - ballGoal->x) < 365) {
        const double side = from.x < ballGoal->x ? -1 : 1;
        d.reason = "moving wide of our goal";
        for (auto sign : {side, -side}) {
            const V wide(ballGoal->x + sign * 395 - from.x, 0);
            if (!scene.blocked(from, from + wide)) {
                d.move = wide;
                return d;
            }
        }
        d.reason = "no safe route";
        return d;
    }
    const bool nearGoal = ballGoal && t - goalSeen <= .3 && len(*ballGoal - from) < 510;
    const bool pressured = std::ranges::any_of(scene.units, [&](const Object &u) {
        return u.kind == "enemy" && len(u.p - from) <= 235 && !scene.blocked(u.p, from, true);
    });
    if (scene.carryingBall && (kickAt < 0 || t - kickAt >= .42)) {
        if (!nearGoal && scene.enemyGoal && scoringGoal && t > scoringGoalSeen && t - scoringGoalSeen < .26 &&
            len(*scene.enemyGoal - *scoringGoal) < 70) {
            const auto shot = *scene.enemyGoal - from;
            const auto distance = len(shot);
            const auto dir = norm(shot, 1);
            if (distance >= 80 && distance <= 410 && dir.y < -.35 && !crossesOwnGoal(from, dir) &&
                openLane(scene, from, dir, distance - 25)) {
                kickAim = d.aim = norm(shot, 95);
                goalShot = true;
                kickRange = distance - 25;
                d.actions = {"kick_ball"};
                d.reason = "shooting at the visible enemy goal";
                kickAt = t;
                return d;
            }
        }
        V best;
        bool pass = false;
        double quality = 0, selectedRange = 0;
        for (const auto &u : scene.units) {
            if (u.kind != "teammate" || u.confidence < .7)
                continue;
            const V ahead = u.p - from;
            const auto distance = len(ahead);
            if (ahead.y >= -115 || distance > 425 || distance < 145 || crossesOwnGoal(from, ahead))
                continue;
            const V dir = norm(ahead, 1);
            if (dir.y > -.32 || !openLane(scene, from, dir, distance))
                continue;
            const double score = -ahead.y - .15 * std::abs(ahead.x);
            if (score > quality) {
                best = dir;
                quality = score;
                selectedRange = distance;
                pass = true;
            }
        }
        if (!pass && (nearGoal || pressured)) {
            for (V dir : {forward, V(0, -1), norm(V(.56, -.83), 1), norm(V(-.56, -.83), 1),
                          norm(V(.87, -.49), 1), norm(V(-.87, -.49), 1)}) {
                if (crossesOwnGoal(from, dir))
                    continue;
                double distance = std::min(425., (from.y - 22) / -dir.y);
                if (std::abs(dir.x) > .001)
                    distance = std::min(distance, ((dir.x < 0 ? 22. : 1898.) - from.x) / dir.x);
                if (distance < 260 || !openLane(scene, from, dir, distance))
                    continue;
                const double score = distance - 120 * dir.y;
                if (score > quality) {
                    best = dir;
                    quality = score;
                    selectedRange = distance;
                }
            }
        }
        if (len(best) > 0) {
            kickAim = d.aim = norm(best, 95);
            goalShot = false;
            kickRange = selectedRange;
            d.actions = {"kick_ball"};
            d.reason = nearGoal ? "clearing the ball away from goal"
                       : pass   ? "passing to a teammate"
                                : "kicking the ball ahead";
            kickAt = t;
            return d;
        }
    }
    d.move = route(scene, from, forward * 200);
    if (d.move.y > 1 || crossesOwnGoal(from, d.move))
        d.move = {};
    if (len(d.move) < 1)
        d.reason = "no safe route";
    return d;
}
