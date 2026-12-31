#include "core.hpp"

void CombatForecast::observe(const Scene &s, const Object &player, double t, Decision &d) {
    std::erase_if(opponents,
                  [t](const auto &row) { return t < row.second.seen || t - row.second.seen > .45; });
    if (!s.playerHealth || s.healthConfidence < .8 || s.nearTile(player.p, Tile::gas, 28)) {
        health = hurtAt = -1;
        damageRate = 0;
    } else {
        const double hp = *s.playerHealth;
        if (health < 0 || t <= healthAt || t - healthAt > .35 || hp > health + .025) {
            hurtAt = -1;
            damageRate = 0;
        } else if (health - hp >= .035) {
            const double interval = t - hurtAt;
            if (hurtAt >= 0 && interval >= .09 && interval <= 1.5) {
                const double rate = (health - hp) / interval;
                damageRate = damageRate > 0 ? .55 * damageRate + .45 * rate : rate;
            } else if (interval > 1.5)
                damageRate = 0;
            hurtAt = t;
        }
        health = hp;
        healthAt = t;
        if (damageRate > 0 && t - hurtAt <= .85)
            d.survivalSeconds = hp / damageRate;
    }
    for (const auto &u : s.units) {
        if (u.kind != "enemy" || !u.id || u.confidence < .7 || u.invulnerable)
            continue;
        auto &o = opponents[u.id];
        const V axis = norm(u.p - player.p, 1);
        const double dt = t - o.seen;
        if (o.first < 0 || dt > .28 || dt <= 0) {
            o = {};
            o.first = t;
        } else {
            const double push = std::clamp(-u.velocity.dot(axis) / 160., -1., 1.);
            const double weight = std::min(.55, dt * 3.);
            o.pressure += (push - o.pressure) * weight;
            if (o.shot >= 0 && t - o.shot >= .14) {
                const double side = axis.cross(u.velocity);
                if (t - o.shot <= .4 && std::abs(side) > 90 && std::abs(side - o.lateral) > 85 &&
                    len(u.velocity) < 550) {
                    o.response = .65 * o.response + .35 * std::copysign(1., side);
                    o.reactions = std::min(6, o.reactions + 1);
                } else
                    o.response *= .65;
                o.shot = -1;
            }
        }
        if (u.lastVolley > o.volley && u.lastVolley >= 0) {
            o.pressure = std::min(1., o.pressure + .32);
            o.volley = u.lastVolley;
        }
        o.seen = t;
    }
}

void CombatForecast::fired(const Object &u, V me, double t) {
    auto it = opponents.find(u.id);
    if (it == opponents.end() || it->second.shot >= 0)
        return;
    const double lateral = norm(u.p - me, 1).cross(u.velocity);
    if (std::abs(lateral) > 85)
        return;
    it->second.shot = t;
    it->second.lateral = lateral;
}

double CombatForecast::correction(const Object &u, double flight) const {
    auto it = opponents.find(u.id);
    if (it == opponents.end() || it->second.reactions < 3 || std::abs(it->second.response) < .60 ||
        !u.predictable || len(u.velocity) > 85 || u.invulnerable)
        return 0;
    return it->second.response * std::clamp((flight - .12) * 130., 0., 26.);
}

void CombatForecast::choose(const Scene &s, const Object &player, const Object &target, double range,
                            double t, Decision &d) {
    d.pathsEvaluated = d.predictedAttackers = 0;
    const auto focus = opponents.find(target.id);
    if (focus == opponents.end() || t - focus->second.first < .3)
        return;
    const auto &foe = focus->second;
    if (t != foe.seen || len(d.move) < 1)
        return;
    d.enemyStyle = foe.pressure > .32 ? "aggressive" : foe.pressure < -.32 ? "passive" : "neutral";
    const V me = player.p;
    struct Threat {
        std::array<V, 4> pos;
        double reach, ready, weight;
    };
    cv::AutoBuffer<Threat, 12> threats(s.units.size());
    size_t count = 0;
    for (const auto &u : s.units) {
        if (u.kind != "enemy" || u.confidence < .7 || u.invulnerable || len(u.p - me) > 1050)
            continue;
        const double ready =
            std::max(u.reloading ? u.refillAt - t : 0., u.lastVolley >= 0 ? u.lastVolley + .38 - t : 0.);
        if (ready > 1)
            continue;
        auto &th = threats[count++];
        th.ready = ready;
        th.reach = u.reach > 0 ? u.reach : 425.;
        const auto it = opponents.find(u.id);
        th.weight = 1. + (it == opponents.end() ? 0 : .35 * it->second.pressure);
        V step = u.predictable ? norm(u.velocity, std::min(80., len(u.velocity) * .25)) : V{};
        V pos = u.p;
        for (auto &next : th.pos) {
            if (len(step) > 1 && !s.blocked(pos, pos + step, false, 8))
                pos += step;
            else
                step = {};
            next = pos;
            step *= .76;
        }
    }
    if (baitTarget == target.id && t - baitAt < .48 &&
        (target.lastVolley >= baitAt || !s.projectiles.empty())) {
        if (!s.blocked(me, me - baitStep) && !s.nearTile(me - baitStep, Tile::gas, 40)) {
            d.move = -baitStep;
            d.reason = "withdrawing after feint";
            return;
        }
        baitTarget = 0;
    }
    if (!count)
        return;
    const auto damageRace = d.survivalSeconds > 0 && d.survivalSeconds < 1.6 &&
                            (d.killSeconds < 0 || d.killSeconds + .12 > d.survivalSeconds);
    const V intended = norm(d.move, 1);
    const double speed = std::clamp(len(player.velocity), 235., 335.);
    auto risk = [&](V dir) {
        ++d.pathsEvaluated;
        double cost = 0;
        V pos = me;
        for (int k = 0; k < 4; ++k) {
            const double dt = .25 * (k + 1);
            const V next = pos + dir * (speed * .25);
            if (s.blocked(pos, next) || s.nearTile(next, Tile::gas, 35)) {
                if (!k)
                    return 1e5;
                cost += (4 - k) * (40. + 24. * count);
                break;
            }
            pos = next;
            int open = 0;
            double sum = 0;
            for (size_t j = 0; j < count; ++j) {
                const auto &th = threats[j];
                if (th.ready > dt)
                    continue;
                const auto gap = len(pos - th.pos[k]);
                if (gap > th.reach + 25 || s.blocked(th.pos[k], pos, true))
                    continue;
                ++open;
                sum += th.weight * (1. + std::max(0., 1. - gap / th.reach));
            }
            if (d.pathsEvaluated == 1)
                d.predictedAttackers = std::max(d.predictedAttackers, open);
            cost += (1.2 - .18 * k) * (sum * 14 + std::max(0, open - 1) * 32);
            if (!damageRace && !s.ammoEmpty && len(pos - target.p) > range)
                cost += 8;
        }
        return cost;
    };
    const double base = risk(intended);
    const int projected = d.predictedAttackers;
    const bool continuing = t < evasionUntil && len(evasion) > .5;
    double best = base;
    double bestScore = INFINITY;
    V chosen = intended;
    for (int k = 1; k < 9; ++k) {
        const double turn = k * 2 * CV_PI / 9;
        const V dir(intended.x * std::cos(turn) - intended.y * std::sin(turn),
                    intended.y * std::cos(turn) + intended.x * std::sin(turn));
        const double cost = risk(dir) + 12 * (1 - dir.dot(intended));
        const double penalty = continuing ? 18 * (1 - dir.dot(evasion)) : 0.;
        if (cost + penalty < bestScore && cost + 16 < base) {
            bestScore = cost + penalty;
            best = cost;
            chosen = dir;
        }
    }
    const bool danger = projected >= 2 || damageRace || s.ammoEmpty ||
                        (d.enemyStyle == "aggressive" && len(target.p - me) < range * .85);
    if (danger && continuing) {
        const double previous = risk(evasion);
        if (previous < 1e5 && previous <= best + 15 && previous <= base + 3 &&
            !s.blocked(me, me + evasion * 100) && !s.nearTile(me + evasion * 100, Tile::gas, 35)) {
            d.move = evasion * 100;
            d.reason = "avoiding predicted fire";
            baitTarget = 0;
            return;
        }
    }
    if (danger && best + 16 < base && best < 1e5) {
        evasion = chosen;
        evasionUntil = t + .50;
        d.move = chosen * 100;
        d.reason = "avoiding predicted fire";
        baitTarget = 0;
        return;
    }
    if (count != 1 || danger || d.reason == "surviving showdown pressure" || range < 350 || !target.reach ||
        target.reloading || target.bubble || target.shielded || target.invulnerable ||
        !s.projectiles.empty() || s.playerHealth.value_or(0) < .78 || s.ammoEmpty || damageRace ||
        d.estimatedAttacks == 1 || s.blocked(me, target.p, true) || s.nearTile(me, Tile::gas, 140)) {
        baitTarget = 0;
        return;
    }
    if (baitTarget == target.id && t - baitAt < .48) {
        const bool retreat = t - baitAt >= .16 || target.lastVolley >= baitAt;
        const V step = retreat ? -baitStep : baitStep;
        if (!s.blocked(me, me + step) && !s.nearTile(me + step, Tile::gas, 40)) {
            d.move = step;
            d.reason = retreat ? "withdrawing after feint" : "baiting a shot";
        }
        return;
    }
    const double margin = len(target.p - me) - target.reach;
    if (t - baitAt < 3 || t - foe.first < .45 || margin < 8 || margin > 43 || target.ammoEstimate < 1 ||
        d.enemyStyle == "passive" || target.reach < 260 || len(target.velocity) > 180)
        return;
    const V forward = norm(target.p - me, 1);
    const V side(-forward.y, forward.x);
    const V step = norm(forward + side * (side.dot(intended) < 0 ? -.75 : .75));
    if (s.blocked(me, me + step) || s.blocked(me, me - step) || s.nearTile(me + step, Tile::bush, 35) ||
        s.nearTile(me - step, Tile::gas, 60))
        return;
    baitStep = step;
    baitTarget = target.id;
    baitAt = t;
    d.move = step;
    d.reason = "baiting a shot";
}
