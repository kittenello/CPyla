#include "core.hpp"

namespace {
using Track = Brain::ProjectileTrack;

void source(Track &track, const Scene &scene) {
    if (track.sample.side != ProjectileSide::unknown) {
        track.fromEnemy = track.sample.side == ProjectileSide::enemy;
        track.fromAlly = !track.fromEnemy;
        return;
    }
    const V direction = norm(track.velocity, 1);
    double enemy = INFINITY, ally = INFINITY;
    for (const auto &u : scene.units) {
        if (u.kind != "enemy" && u.kind != "teammate")
            continue;
        const V offset = u.p - track.sample.point;
        const double along = offset.dot(direction), across = std::abs(offset.cross(direction));
        if (along > 10 || along < -760 || across >= 85 || scene.blocked(u.p, track.sample.point, true))
            continue;
        double &origin = u.kind == "enemy" ? enemy : ally;
        origin = std::min(origin, across + .06 * std::abs(along));
    }
    track.fromEnemy |= enemy + 15 < ally;
    track.fromAlly |= std::isfinite(ally) && ally <= enemy + 15;
}

vector<Track> associate(const Scene &scene, const vector<Track> &previous, V camera, double dt) {
    struct Pair {
        double cost;
        size_t prior, current;
    };
    vector<Pair> pairs;
    vector<Track> next;
    for (const auto &sample : scene.projectiles) {
        next.push_back({sample});
        if (dt < .015 || dt > .28)
            continue;
        for (size_t i = 0; i < previous.size(); ++i) {
            const auto &prior = previous[i];
            if (sample.side != ProjectileSide::unknown && prior.sample.side != ProjectileSide::unknown &&
                sample.side != prior.sample.side)
                continue;
            const V offset = sample.point - prior.sample.point - camera;
            const double speed = len(offset) / dt;
            if (speed < 265 || speed > 1900)
                continue;
            const V direction = norm(offset, 1);
            const double alignment = std::abs(sample.axis.dot(prior.sample.axis));
            if (alignment < .6 || std::abs(sample.axis.dot(direction)) < .66 ||
                std::abs(prior.sample.axis.dot(direction)) < .66 ||
                (prior.observations > 1 && norm(prior.velocity, 1).dot(direction) < .88))
                continue;
            const double error =
                prior.observations > 1 ? len(prior.velocity * dt - offset) : len(offset) * .2;
            if (error <= 45 && !scene.blocked(prior.sample.point + camera, sample.point, true))
                pairs.push_back({error + 18 * (1 - alignment), i, next.size() - 1});
        }
    }
    std::ranges::sort(pairs, {}, &Pair::cost);
    vector<bool> used(previous.size());
    for (const auto &pair : pairs) {
        auto &track = next[pair.current];
        if (used[pair.prior] || track.observations > 1)
            continue;
        const auto &prior = previous[pair.prior];
        used[pair.prior] = true;
        const auto velocity = (track.sample.point - prior.sample.point - camera) / dt;
        track.velocity = prior.observations > 1 ? .7 * velocity + .3 * prior.velocity : velocity;
        track.observations = std::min(8, prior.observations + 1);
        track.fromEnemy = prior.fromEnemy;
        track.fromAlly = prior.fromAlly;
        if (track.sample.side == ProjectileSide::unknown)
            track.sample.side = prior.sample.side;
        source(track, scene);
    }
    return next;
}

struct Threat {
    V sample, relative, velocity;
};
} // namespace

V Brain::evadeProjectiles(const Scene &scene, const Object &player, V preferred, double t, V camera,
                          double frameAge) {
    const double dt = t - projectileAt;
    const bool possibleThreat = std::ranges::any_of(scene.projectiles, [](const auto &shot) {
        return shot.side != ProjectileSide::ally;
    });
    if (projectileAt >= 0 && dt > 0 && dt < .015 && possibleThreat && !projectileTracks.empty()) {
        // Accumulate displacement until it exceeds frame-to-frame detection jitter.
        for (auto &track : projectileTracks)
            track.sample.point += camera;
    } else {
        projectileTracks = associate(scene, projectileTracks, camera, dt);
        projectileAt = t;
    }
    const double lag = std::clamp(frameAge + .018, .018, .518);
    vector<Threat> threats;
    for (const auto &track : projectileTracks) {
        if (track.fromAlly || track.observations < (track.fromEnemy ? 3 : 5))
            continue;
        const V atDelivery = track.sample.point + track.velocity * (lag + t - projectileAt);
        const V relative = atDelivery - player.p - player.velocity * lag;
        if (len(relative) > 400 || relative.dot(track.velocity) >= 0 ||
            scene.blocked(track.sample.point, player.p, true))
            continue;
        threats.push_back({track.sample.point, relative, track.velocity});
    }
    if (threats.empty()) {
        evadeUntil = 0;
        return {};
    }
    const auto danger = [&](V movement) {
        double worst = 0, sum = 0;
        const V running = norm(movement, 305);
        for (const auto &shot : threats) {
            const V relative = shot.velocity - running;
            const double squared = relative.dot(relative);
            if (squared < 1)
                continue;
            const double closest = -shot.relative.dot(relative) / squared;
            if (closest < 0 || closest > .48)
                continue;
            const auto separation = len(shot.relative + relative * closest);
            if (separation >= 56)
                continue;
            const V impact = shot.sample + shot.velocity * (lag + t - projectileAt + closest);
            if (scene.blocked(shot.sample, impact, true))
                continue;
            const double risk = (56 - separation) * (1 - closest);
            worst = std::max(worst, risk);
            sum += risk;
        }
        return worst + (threats.size() >= 3 ? .6 : .4) * (sum - worst);
    };
    const auto safe = [&](V step) {
        if ((scene.carryingBall || t < ballHeldUntil) &&
            (scene.headsToGoal(player.p, step) || crossesOwnGoal(player.p, step)))
            return false;
        if (healing)
            for (const auto &enemy : tracks.last) {
                if (enemy.kind != "enemy" && enemy.kind != "enemy_spawnable")
                    continue;
                const V offset = enemy.p - player.p;
                if (len(offset) < 540 && len(offset - step) + 12 < len(offset))
                    return false;
            }
        return !scene.blocked(player.p, player.p + step);
    };
    const double initial = danger(preferred);
    if (initial < 9) {
        if (t < evadeUntil && safe(evadeDirection) && danger(evadeDirection) < 9)
            return evadeDirection;
        return {};
    }
    V dodge;
    double best = initial - 6;
    const int sectors = threats.size() > 1 ? 24 : 12;
    for (int i = 0; i < sectors; ++i) {
        const double angle = i * (2 * CV_PI / sectors);
        const V step = V(std::cos(angle), std::sin(angle)) * 96;
        if (!safe(step))
            continue;
        if (threats.size() > 1 && !safe(step * 1.35))
            continue;
        const double terrainRisk = threats.size() > 1 && scene.mode.ends_with("showdown")
                                       ? 4 * strategy.risk(player.p + step) +
                                             (scene.nearTile(player.p + step, Tile::gas, 70) ? 8 : 0)
                                       : 0;
        const double risk = danger(step) + terrainRisk - 3 * norm(step, 1).dot(norm(preferred, 1)) -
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
