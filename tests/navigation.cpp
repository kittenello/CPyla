#include "core.hpp"

namespace {
const V me(960, 540);
const Script plain{"default_up.pyla"};
const string evading = "dodging incoming fire";

Scene arena() {
    Scene s;
    s.terrain = cv::Mat1b::zeros(360, 640);
    s.units = {{"player", me}, {"enemy", {960, 190}}};
    return s;
}

void volleys(const J &cfg, const J &fighter) {
    const auto run = [&](ProjectileSide side, double dt, int frames, V camera, double speed, bool wall,
                         bool mixed, bool wounded = false) {
        Brain brain;
        int dodges = 0;
        for (int i = 0; i < frames; ++i) {
            Scene s = arena();
            const auto shift = camera * i;
            for (auto &u : s.units)
                u.p += shift;
            if (wall)
                s.terrain.rowRange(154, 158).setTo(int(Tile::indestructibleWall));
            if (mixed)
                s.units.push_back({"teammate", V(960, 195) + shift});
            if (wounded)
                s.playerHealth = .28;
            s.projectiles = {{V(960, (speed < 0 ? 445. : 260.) + speed * dt * i) + shift, {0, 1}, side}};
            auto d = brain.decide(s, 1 + dt * i, plain, "shelly", fighter, cfg, i ? camera : V{});
            if (d.reason == evading) {
                ++dodges;
                check(i >= 2 && std::abs(d.move.x) > 30 && !s.blocked(me + shift, me + shift + d.move),
                      "evade only after confirmation and on clear ground");
                if (wounded)
                    check(d.healing && d.actions.empty() && d.move.y >= -1, "evade while healing");
            }
        }
        return dodges;
    };
    using enum ProjectileSide;
    const auto friendly = run(ally, .05, 6, {}, 740, false, false);
    const auto ambiguous = run(unknown, .05, 6, {}, 740, false, true);
    const auto fast = run(enemy, .008, 26, {}, 740, false, false);
    const auto pan = run(enemy, .05, 6, {45, -5}, 740, false, false);
    const auto wall = run(enemy, .05, 6, {}, 740, true, false);
    const auto still = run(unknown, .05, 6, {0, 37}, 0, false, false);
    const auto outgoing = run(enemy, .05, 6, {}, -580, false, false);
    const auto wounded = run(enemy, .05, 5, {}, 1000, false, false, true);
    std::cout << "Dodge frames: ally " << friendly << ", ambiguous " << ambiguous << ", high rate " << fast
              << ", pan " << pan << ", wall " << wall << ", static " << still << ", away " << outgoing
              << ", healing " << wounded << '\n';
    check(!friendly && !ambiguous && fast > 0 && pan > 0 && !wall && !still && !outgoing && wounded > 0,
          "projectile ownership, timing or geometry");
    auto crossing = [&](bool reversed) {
        Brain brain;
        Decision result;
        for (int i = 0; i <= 4; ++i) {
            auto s = arena();
            s.projectiles = {{{960., 240. + 42 * i}, {0, -1}, enemy},
                             {{876. + 42 * i, 324.}, {1, 0}, ally},
                             {{1005., 240. + 42 * i}, {0, 1}, enemy}};
            if (reversed != bool(i % 2))
                std::ranges::reverse(s.projectiles);
            result = brain.decide(s, 1 + .06 * i, plain, "shelly", fighter, cfg, {}, .04);
        }
        check(result.reason == evading && result.move.x < -40,
              "evade a volley on the side away from the second shot");
        auto safe = arena();
        safe.projectiles = {{{960, 450}, {0, 1}, ally}};
        check(brain.decide(safe, 1.31, plain, "shelly", fighter, cfg).reason != evading,
              "do not extend a dodge on an allied shot");
        return result.move;
    };
    check(len(crossing(false) - crossing(true)) < 1, "crossing match depends on detection order");
}
} // namespace

void navigationContracts() {
    const auto settingsData = settings("cfg");
    const auto &cfg = settingsData.at("native");
    const auto fighter = load("cfg/brawlers_info.json").at("shelly");
    volleys(cfg, fighter);
    auto playback = replay("tests/replays/volley.json", settingsData);
    check(playback["metrics"]["reversals_over_120_deg"] == 0 &&
              playback["frames"][3]["reason"] == evading && vec(playback["frames"][5]["move"]).x < -40,
          "crossing volley with camera motion and frame delay");
}
