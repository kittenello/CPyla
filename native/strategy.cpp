#include "core.hpp"

namespace {
constexpr double cell = 60;
bool safeStep(const Scene &s, V p, V q) {
    return q.x >= 30 && q.x < 1890 && q.y >= 30 && q.y < 1050 && !s.blocked(p, q) &&
           !s.nearTile(q, Tile::gas, 55);
}
int exits(const Scene &s, V at) {
    int open = 0;
    for (V delta : {V(105, 0), V(-105, 0), V(0, 105), V(0, -105)})
        open += safeStep(s, at, at + delta);
    return open;
}
V project(const Scene &s, V from, V velocity, double duration) {
    if (len(velocity) < 25)
        return from;
    V delta = norm(velocity, std::min(320., len(velocity)) * duration);
    for (auto step : {delta, V(delta.x, 0), V(0, delta.y)})
        if (len(step) > 1 && !s.blocked(from, from + step, false, 10))
            return from + step;
    return from;
}
}

double BattleStrategy::risk(V p) const {
    p -= shift;
    const int x = cvFloor(p.x / cell), y = cvFloor(p.y / cell);
    return x < 0 || y < 0 || x >= 32 || y >= 18 ? 1. : danger[y * 32 + x];
}

void BattleStrategy::observe(const Scene &s, const Object &player, V camera, double t, double range,
                             Decision &d) {
    if (lastSeen >= 0 && (t < lastSeen || t - lastSeen > .5))
        *this = {};
    lastSeen = t;
    shift += camera;
    std::erase_if(contacts, [&](const auto &row) { return t - row.second.seen > 4; });
    for (auto &[id, c] : contacts)
        c.position += camera;
    const bool squad = s.mode == "duo_showdown" || s.mode == "trio_showdown";
    const V me = player.p;
    int partners = 0;
    double weakest = 1, closest = 1e9;
    focusedAllyTarget = 0;
    for (const auto &u : s.units) {
        if (u.confidence < .7)
            continue;
        if (squad && u.kind == "teammate" && len(u.p - me) < 720) {
            ++partners;
            weakest = std::min(weakest, u.health.value_or(1));
        }
        if (u.kind != "enemy" || !u.id)
            continue;
        auto &c = contacts[u.id];
        if (!u.identity.empty())
            c.identity = u.identity;
        if (u.reach > 0)
            c.reach = u.reach;
        c.position = u.p;
        c.velocity = u.predictable ? u.velocity : V{};
        c.seen = t;
        if (!squad || u.invulnerable)
            continue;
        for (const auto &shot : s.projectiles) {
            if (shot.side != ProjectileSide::ally)
                continue;
            const auto ray = u.p - shot.point;
            if (len(ray) > 540 || len(ray) > closest || std::abs(ray.cross(shot.axis)) > 42 ||
                s.blocked(shot.point, u.p, true))
                continue;
            if (std::ranges::any_of(s.units, [&](const Object &mate) {
                    const V origin = shot.point - mate.p;
                    return mate.kind == "teammate" && mate.confidence >= .7 && len(origin) < 155 &&
                           len(origin) + 24 < len(shot.point - me) && origin.dot(ray) > 0 &&
                           std::abs(origin.cross(shot.axis)) < 38;
                })) {
                focusedAllyTarget = u.id;
                closest = len(ray);
            }
        }
    }
    if (squad && partners) {
        const double hp = s.playerHealth.value_or(0);
        d.role = hp >= .8 && (weakest < .45 || range <= 340) ? "frontline"
                 : range >= 520 || hp < .5                   ? "support"
                                                             : "flank";
    }
    if (heatAt < 0 || t - heatAt >= .16 || len(shift) > 60) {
        danger.fill(0);
        heatAt = t;
        shift = {};
        auto stamp = [&](V at, double radius, double weight) {
            const int cx = cvFloor(at.x / cell), cy = cvFloor(at.y / cell), n = cvCeil(radius / cell);
            for (int y = std::max(0, cy - n); y <= std::min(17, cy + n); ++y)
                for (int x = std::max(0, cx - n); x <= std::min(31, cx + n); ++x) {
                    const V r = V((x + .5) * cell, (y + .5) * cell) - at;
                    danger[y * 32 + x] += float(weight * std::max(0., 1. - r.dot(r) / (radius * radius)));
                }
        };
        for (const auto &[id, c] : contacts) {
            double age = t - c.seen;
            const auto next = project(s, c.position, c.velocity, std::min(.8, age + .5));
            const double radius = c.reach > 0 ? std::clamp(c.reach, 220., 620.) : 390.;
            stamp(c.position, radius, .65 * (1 - age / 4));
            stamp(next, radius * .75, .65 * std::max(0., 1 - age / 2));
        }
    }
    d.localDanger = risk(me);
}

void BattleStrategy::evaluate(const Scene &s, const Object &player, const Object &enemy, double range,
                              double t, bool lob, const CombatForecast &forecast, Decision &d) {
    const auto it = contacts.find(enemy.id);
    if (it == contacts.end())
        return;
    const auto &contact = it->second;
    if (range <= 0 || contact.seen != t)
        return;
    d.matchup = contact.identity;
    if (focus != enemy.id) {
        focus = enemy.id;
        plannedAt = -1;
        maneuver.clear();
    }
    if (plannedAt >= 0 && t - plannedAt < .20) {
        d.strategy = focusedAllyTarget == enemy.id ? "focus" : plan;
        d.escapeRoutes = routes;
        return;
    }
    const V previousFlank = plannedAt >= 0 && t - plannedAt < .45 && plan == "flank" &&
                                    s.mode.ends_with("showdown")
                                ? plannedMove
                                : V{};
    plannedAt = t;
    const V me = player.p, forward = norm(enemy.p - me, 1), side(-forward.y, forward.x);
    const double hp = s.playerHealth.value_or(.6);
    const double reach = contact.reach > 0 ? contact.reach : 425.;
    const auto behavior = forecast.opponents.find(enemy.id);
    const double pressure = behavior == forecast.opponents.end() ? 0 : behavior->second.pressure;
    const double ideal = std::clamp(range > reach + 55 ? reach + 45 : .72 * range, .35 * range, .93 * range);
    std::array<V, 6> future;
    V predicted = enemy.p;
    V speed = contact.velocity;
    for (auto &at : future) {
        predicted = project(s, predicted, speed, .5);
        at = predicted;
        speed *= .65;
    }
    routes = exits(s, me);
    d.escapeRoutes = routes;
    const double distance = len(enemy.p - me);
    const bool losing =
        d.survivalSeconds > 0 && (d.killSeconds < 0 || d.killSeconds + .1 > d.survivalSeconds);
    double best = -1e9;
    plan = "hold";
    plannedMove = {};
    for (int k = 0; k < 5; ++k) {
        const string key = k == 0 ? "hold" : k == 1 ? "attack" : k == 2 ? "retreat" : "flank";
        if (k == 1 && (s.ammoEmpty || enemy.invulnerable || losing || (routes < 2 && hp < .75)))
            continue;
        V pos = me, first{};
        double score = 0;
        if (auto bias = s.planBias.find((d.matchup.empty() ? "unknown" : d.matchup) + "/" + key);
            bias != s.planBias.end())
            score += std::clamp(bias->second, -3, 3) * 4.;
        if (k == 2 && (losing || s.ammoEmpty))
            score += 58;
        if (k == 1 && enemy.reloading && hp > .65)
            score += 23;
        if (k >= 3 && d.role == "flank")
            score += 18;
        if (k == 0 && d.role == "support")
            score += 12;
        for (int i = 0; i < 6; ++i) {
            const V delta = future[i] - pos;
            const double gap = len(delta);
            V step{};
            if (k == 1 && gap > ideal)
                step = norm(delta, std::min(110., gap - ideal));
            if (k == 2 && gap < reach + 130)
                step = norm(-delta, 100);
            if (k >= 3)
                step = i < 2 ? side * (k == 3 ? 90. : -90.) : norm(delta, std::clamp(gap - ideal, -80., 80.));
            if (len(step) > 1 && !safeStep(s, pos, pos + step)) {
                score -= i ? 22 : 150;
                break;
            }
            if (!i)
                first = step;
            pos += step;
            const double separation = len(future[i] - pos);
            const bool clear = !s.blocked(pos, future[i], true);
            const bool canHit =
                (lob || clear) && separation <= range && !enemy.invulnerable && (!s.ammoEmpty || i >= 2);
            const bool exposed =
                clear && separation <= reach && (!enemy.reloading || enemy.refillAt <= t + .5 * (i + 1));
            const double value = (canHit ? 19. : 0.) -
                                 (exposed ? (hp < .55 ? 31. : 15.) + 6 * pressure : 0.) -
                                 13 * std::max(0., risk(pos) - (range <= 256 ? 1.3 : 0.)) -
                                 .018 * std::abs(separation - ideal);
            score += value * (1. - .1 * i);
            if (i == 1 && len(first) > 1) {
                const int ways = exits(s, pos);
                if (ways <= 1)
                    score -= 75;
                else if (ways == 2)
                    score -= 16;
            }
        }
        if (k >= 3 && first.dot(previousFlank) < -4050)
            score -= 32;
        if (score > best) {
            best = score;
            plan = key;
            plannedMove = first;
        }
    }
    if (distance > range && (losing || (routes <= 1 && reach > range && !enemy.reloading))) {
        plan = "retreat";
        plannedMove = norm(-forward);
    }
    d.strategy = plan;
    if (focusedAllyTarget == enemy.id)
        d.strategy = "focus";
}

bool BattleStrategy::rescue(const Scene &s, const Object &player, const Object &ally, const Object &enemy,
                            double range, Decision &d) const {
    const V line = enemy.p - ally.p;
    const bool fleeing = ally.predictable && ally.velocity.dot(norm(line, 1)) < -80;
    const double hp = s.playerHealth.value_or(.6);
    if (!ally.health || *ally.health > (fleeing ? .6 : .4) || ally.ambiguousHealth || hp < .52 ||
        len(line) > 380 || s.blocked(ally.p, enemy.p, true) || len(ally.p - player.p) > 520 ||
        enemy.invulnerable)
        return false;
    const bool shield = hp >= .84 && !s.ammoEmpty && len(line) >= 190 && d.role == "frontline" &&
                        len(ally.p - player.p) < 250 && risk(ally.p) < 1.2 && !enemy.identity.empty() &&
                        (enemy.identity == "colt" || enemy.identity == "piper" || enemy.identity == "bea" ||
                         enemy.identity == "belle" || enemy.identity == "rico");
    const V anchor = fleeing ? project(s, ally.p, ally.velocity, .25) : ally.p;
    const V guard = anchor + norm(enemy.p - anchor, 85);
    const V offset = (shield ? guard : anchor) - player.p;
    const V step = norm(offset, std::min(100., len(offset)));
    const V end = player.p + step;
    if (!safeStep(s, player.p, end) || len(end - enemy.p) < (shield ? 100. : std::min(160., range * .42)) ||
        risk(end) > 1.65 || exits(s, end) < 2)
        return false;
    d.move = step;
    d.reason = shield ? "screening a wounded teammate" : "supporting wounded teammate";
    d.strategy = shield ? "screen" : "assist";
    return true;
}

void BattleStrategy::move(const Scene &s, const Object &player, const Object *enemy, const Object *cube,
                          double range, double t, Decision &d, V priorCourse) {
    const auto me = player.p;
    if (!enemy) {
        maneuver.clear();
        if (d.reason == "no visible target" && !contacts.empty() && len(d.move) > 1 &&
            !s.nearTile(me, Tile::bush, 22) && risk(me + norm(d.move, 145)) > .42) {
            double best = risk(me + norm(d.move, 145));
            V step{};
            for (int i = 0; i < 8; ++i) {
                const V v(145 * std::cos(i * CV_PI / 4), 145 * std::sin(i * CV_PI / 4));
                if (!safeStep(s, me, me + v) || exits(s, me + v) < 2)
                    continue;
                const double score = risk(me + v) + .1 * (1. - norm(v, 1).dot(norm(d.move, 1)));
                if (score + .13 < best) {
                    best = score;
                    step = v;
                }
            }
            if (len(step) > 1) {
                d.move = norm(step);
                d.reason = "avoiding a recent enemy route";
                d.strategy = "detour";
            }
        }
        if ((d.reason != "no visible target" && d.reason != "collecting a nearby power cube") ||
            !s.nearTile(me, Tile::bush, 22) || (s.nearTile(me, Tile::gas, 155)) ||
            s.playerHealth.value_or(0) < .70 || s.ammoEmpty) {
            hiddenAt = -1;
            return;
        }
        const bool passing = std::ranges::any_of(contacts, [&](const auto &row) {
            const auto &c = row.second;
            const auto next = project(s, c.position, c.velocity, .7);
            return t - c.seen < 2 && len(next - me) < range &&
                   (exits(s, next) <= 2 || (cube && len(next - cube->p) < 250) ||
                    len(next - me) + 60 < len(c.position - me));
        });
        if (!passing) {
            hiddenAt = -1;
            return;
        }
        if (hiddenAt < 0)
            hiddenAt = t;
        if (t - hiddenAt < 1.6) {
            d.strategy = "ambush";
            d.move = {};
            d.reason = "ambushing a predicted route";
        }
        return;
    }
    hiddenAt = -1;
    const auto it = contacts.find(enemy->id);
    if (it == contacts.end() || it->second.seen != t || enemy->invulnerable || enemy->bubble)
        return;
    const auto delta = enemy->p - me;
    const double gap = len(delta);
    const auto forward = norm(delta, 1);
    const V side(-forward.y, forward.x);
    const double hp = s.playerHealth.value_or(.6);
    const auto apply = [&](V v, const string &why) {
        if (!safeStep(s, me, me + v) || risk(me + v) > std::max(1.35, d.localDanger + .35))
            return false;
        d.move = v;
        d.reason = why;
        return true;
    };
    if (d.reason == "supporting wounded teammate" || d.reason == "screening a wounded teammate")
        return;
    if (d.reason != "target in range" && d.reason != "closing on target" &&
        d.reason != "moving to clear the shot" && d.reason != "blocked firing line" &&
        d.reason != "uncertain ammo retry delay")
        return;
    const auto repeatedLoss = [&](const string &action) {
        const auto key = (d.matchup.empty() ? "unknown" : d.matchup) + "/" + action;
        const auto found = s.planBias.find(key);
        return found != s.planBias.end() && found->second <= -2;
    };
    if (d.strategy == "focus" || d.estimatedAttacks == 1 || s.ammoEmpty)
        return;
    if (plan == "retreat" && (routes <= 1 || hp < .60 || d.localDanger > 1.35 ||
                              (d.survivalSeconds > 0 && d.survivalSeconds < 1.5))) {
        if (apply(-forward * 100, "keeping an escape route"))
            return;
        if (d.move.dot(delta) > 0) {
            for (V direction : {side * flank, -side * flank})
                if (exits(s, me + direction * 90) >= 2 && apply(direction * 90, "sidestepping a blocked retreat"))
                    return;
            d.move = {};
        }
        return;
    }
    if (t - maneuverAt > 1.25 || maneuverTarget != enemy->id || hp < .7 || d.localDanger > 1.2)
        maneuver.clear();
    const bool clear = !s.blocked(me, enemy->p, true);
    if (maneuver.empty() && hp >= .77 && routes >= 3 && t - maneuverAt > 3 && d.localDanger < 1.1 &&
        d.predictedAttackers < 2 && !enemy->shielded) {
        if (!clear && !repeatedLoss("switch") && plan == "flank" &&
            priorCourse.dot(norm(plannedMove, 1)) < .55 &&
            gap >= std::max(300., range * .55) && gap < range + 85 &&
            safeStep(s, me, me + side * 90) && safeStep(s, me, me - side * 90)) {
            maneuver = "switch";
            flank = plannedMove.dot(side) >= 0 ? 1 : -1;
        } else if (clear && !repeatedLoss("lure") && d.enemyStyle == "aggressive" && gap > .75 * range &&
                   gap < range && range > 300 && !enemy->reloading && safeStep(s, me, me - forward * 100))
            maneuver = "lure";
        if (!maneuver.empty()) {
            maneuverAt = t;
            maneuverTarget = enemy->id;
        }
    }
    if (maneuver == "lure") {
        if (enemy->reloading || enemy->lastVolley >= maneuverAt) {
            maneuver.clear();
            if (gap > .70 * range && apply(forward * 85, "counterattacking after retreat")) {
                d.strategy = "counter";
                return;
            }
        } else if (t - maneuverAt < .38 && apply(-forward * 90, "feigning retreat")) {
            d.strategy = "lure";
            return;
        }
    }
    if (maneuver == "switch" && !clear && t - maneuverAt < .85) {
        const bool fake = t - maneuverAt < .18;
        if (apply(side * (flank * (fake ? -80. : 100.)), fake ? "feinting at cover" : "switching flanks")) {
            d.strategy = "switch";
            return;
        }
    }
    if (clear && !repeatedLoss("strafe") && it->second.reach >= 550 && gap > 330 && !enemy->reloading &&
        routes >= 3 && std::abs(norm(d.move, 1).dot(forward)) < .5) {
        const int phase = int(std::fmod(t + .17 * enemy->id, 100000.) * 3.1);
        const unsigned pattern = unsigned(phase) * 2654435761u ^ (unsigned(enemy->id) * 2246822519u);
        if (apply(side * ((pattern >> 30) < 2 ? 95. : -95.) + forward * ((pattern & 4) ? 24. : -24.),
                  "varying sniper strafe")) {
            d.strategy = "strafe";
            return;
        }
    }
    if (const auto *mate = s.get("teammate"); d.role == "flank" && mate && mate->confidence >= .7 && clear &&
                                              gap <= range && gap > .6 * range && routes >= 3 &&
                                              len(mate->p - me) < 285 && hp > .62 && !repeatedLoss("flank")) {
        const V split = side * (side.dot(mate->p - me) > 0 ? -90. : 90.);
        if (priorCourse.dot(norm(split, 1)) >= -.5 && len(delta - split) < range &&
            !s.blocked(me + split, enemy->p, true) &&
            apply(split, "opening a second firing angle")) {
            d.strategy = "flank";
            return;
        }
    }
    if (plan == "hold" && gap > range && d.move.dot(delta) > 0 &&
        (routes < 3 || risk(me + forward * 120) > .8) && !enemy->reloading) {
        for (V direction : {side * flank, -side * flank, -forward}) {
            if (exits(s, me + direction * 90) >= 2 && apply(direction * 90, "repositioning outside enemy range"))
                return;
        }
        d.move = {};
        d.reason = "declining an exposed approach";
        return;
    }
    if (plan == "flank" && (!clear || (d.role == "flank" && gap > range * .85)) && len(plannedMove) > 1)
        apply(plannedMove, "flanking from cover");
    if (plan == "attack" && (enemy->reloading || d.enemyStyle == "passive") && hp > .70 && routes >= 3 &&
        gap > range * .85 && len(plannedMove) > 1)
        apply(plannedMove, enemy->reloading ? "pressing during reload" : "following a retreating opponent");
}
