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
        check(brain.decide(safe, 1.248, plain, "shelly", fighter, cfg).reason != evading &&
                  brain.decide(safe, 1.31, plain, "shelly", fighter, cfg).reason != evading,
              "do not extend a dodge on an allied shot");
        return result.move;
    };
    check(len(crossing(false) - crossing(true)) < 1, "crossing match depends on detection order");
}
struct Course {
    string label;
    V from, destination;
    cv::Mat1b terrain = cv::Mat1b::zeros(360, 640);
    void tile(Tile tile, int x0, int y0, int x1, int y1) {
        cv::rectangle(terrain, {x0 / 3, y0 / 3}, {x1 / 3, y1 / 3}, int(tile), cv::FILLED);
    }
};

struct Journey {
    int steps = 0, turns = 0, reversals = 0, collisions = 0;
    double progress = 0, remaining = 0;
};

Journey travel(const Course &course, const J &cfg, const J &fighter, double dt = .08) {
    V p = course.from, heading;
    Journey result;
    Brain brain;
    Scene s;
    s.terrain = course.terrain;
    for (int i = 0; i < cvRound(7.2 / dt) && len(course.destination - p) > 40; ++i) {
        s.units = {{"player", p}, {"enemy", course.destination}};
        s.gas = s.gasDirection(p);
        const auto d = brain.decide(s, 1 + i * dt, plain, "elprimo", fighter, cfg);
        ++result.steps;
        if (len(d.move) < 1) {
            std::cout << course.label << " stop at " << p << " because " << d.reason
                      << " blocked=" << s.blocked(p, p) << '\n';
            break;
        }
        const V step = norm(d.move, std::min(len(d.move), 300 * dt));
        if (s.blocked(p, p + step)) {
            ++result.collisions;
            continue;
        }
        auto next = norm(step, 1);
        if (len(heading) > 0) {
            result.turns += heading.dot(next) < .8660254;
            result.reversals += heading.dot(next) < -.5;
        }
        p += step;
        heading = next;
    }
    result.remaining = len(course.destination - p);
    result.progress = len(course.destination - course.from) - result.remaining;
    std::cout << course.label << " dt=" << dt << " steps " << result.steps << ", turns " << result.turns
              << ", turns/s " << result.turns / (dt * std::max(1, result.steps)) << ", reversals "
              << result.reversals << ", progress " << result.progress << ", remaining " << result.remaining
              << ", blocked " << result.collisions << '\n';
    return result;
}

void courses(const J &cfg) {
    const auto fighter = load("cfg/brawlers_info.json").at("elprimo");
    Course deadEnd{"dead end", me, {1440, 540}};
    deadEnd.tile(Tile::wall, 741, 405, 1110, 435);
    deadEnd.tile(Tile::wall, 741, 645, 1110, 675);
    deadEnd.tile(Tile::wall, 1080, 432, 1110, 648);
    Course water{"water", {675, 540}, {1410, 540}};
    water.tile(Tile::water, 900, 360, 1122, 780);
    Course passage{"passage", {675, 440}, {1375, 620}};
    passage.tile(Tile::wall, 900, 0, 1080, 498);
    passage.tile(Tile::indestructibleWall, 900, 579, 1080, 1080);
    Course gas{"gas edge", {675, 540}, {1410, 540}};
    gas.tile(Tile::gas, 390, 582, 1750, 1080);
    gas.tile(Tile::water, 850, 438, 1100, 504);
    int failures = 0;
    for (auto &course : {deadEnd, water, passage, gas})
        for (auto dt : {.08, .04, .135}) {
            auto j = travel(course, cfg, fighter, dt);
            failures += j.remaining > 40 || j.collisions || j.reversals > 1 || j.turns > 10;
        }
    Course box{"enclosed", me, {1440, 540}};
    box.terrain.setTo(int(Tile::wall));
    box.tile(Tile::ground, 861, 441, 1059, 639);
    auto closed = travel(box, cfg, fighter);
    check(!failures && closed.steps == 1 && closed.progress == 0, "course progress or stopping");
    Scene opening = arena();
    opening.units[1].p = deadEnd.destination;
    opening.terrain = deadEnd.terrain.clone();
    Brain brain;
    const auto turn = brain.decide(opening, 1, plain, "elprimo", fighter, cfg);
    check(turn.move.x < 0, "exit the dead end");
    opening.terrain.setTo(0);
    brain.decide(opening, 1.08, plain, "elprimo", fighter, cfg);
    auto resume = brain.decide(opening, 1.16, plain, "elprimo", fighter, cfg);
    check(resume.move.x > 0 && resume.reason != "going around obstacle", "discard detour after wall removal");
    Scene scout = arena();
    scout.units.resize(1);
    scout.mode = "solo_showdown";
    scout.terrain.rowRange(138, 158).setTo(int(Tile::wall));
    Brain moving;
    moving.headingAt = 1;
    moving.heading = {-1, 0};
    const auto juju = load("cfg/brawlers_info.json").at("juju");
    auto along = moving.decide(scout, 1.1, Script{"universal_smart"}, "juju", juju, cfg);
    check(along.move.x < -50 && !scout.blocked(me, me + along.move),
          "Preserve the previous side when two clear routes lead around a wall");
    auto exposed = arena();
    exposed.terrain.rowRange(0, 189).setTo(int(Tile::gas));
    exposed.gas = exposed.gasDirection(me);
    Brain escaping;
    for (int i = 0; i < 4; ++i) {
        exposed.projectiles = {{{960., 280. + 48 * i}, {0, 1}, ProjectileSide::enemy}};
        auto d = escaping.decide(exposed, 1 + .06 * i, plain, "elprimo", fighter, cfg);
        check(d.reason == "escaping poison gas" && d.move.y > 0, "exit gas first");
    }
}
} // namespace

void navigationContracts() {
    const auto settingsData = settings("cfg");
    const auto &cfg = settingsData.at("native");
    const auto fighter = load("cfg/brawlers_info.json").at("shelly");
    const auto crossfire = replay("tests/replays/crossfire.json", settingsData);
    for (int i = 3; i <= 5; ++i) {
        const auto &frame = crossfire["frames"][i];
        const auto step = vec(frame["move"]);
        check(frame["reason"] == evading && step.x < -30 && step.y < -30,
              "step off both incoming lines without entering water or gas");
    }
    auto expiredShots = load("tests/replays/crossfire.json");
    expiredShots["max_age_ms"] = 320;
    for (auto &frame : expiredShots["frames"]) {
        frame["t"] = frame["t"].get<double>() + .5;
        frame["delay_ms"] = 250;
    }
    check(replayTrace(expiredShots, settingsData)["frames"].back()["reason"] != evading,
          "do not dodge a volley that has already passed at delivery");
    const auto danger = replay("tests/replays/hazards.json", settingsData);
    const auto &moves = danger["frames"];
    check(moves[1]["perception"]["active_hazards"].size() == 2 && std::abs(vec(moves[1]["move"]).y) > 50 &&
              moves[2]["perception"]["active_hazards"][0]["point"] == J::array({1115, 540}) &&
              moves[4]["perception"]["active_hazards"].empty() &&
              moves[5]["reason"] == "leaving a danger area" &&
              moves[6]["perception"]["active_hazards"].empty(),
          "hazard age, confidence, translation and escape");
    auto compact = load("tests/replays/hazards.json");
    auto &zones = compact["frames"][1]["hazards"];
    zones.erase(zones.begin() + 1, zones.end());
    auto single = replayTrace(compact, settingsData);
    zones.push_back(zones[0]);
    check(compareReplay(single, replayTrace(compact, settingsData))["equal"] == true,
          "overlapping copies changed the selected lane");
    const auto memory = replay("tests/replays/map_overlap.json", settingsData);
    const auto &plan = memory["frames"];
    check(plan[2]["perception"]["remembered_tiles"] > 0 && plan[2]["perception"]["unknown_pixels"] == 0 &&
              plan[3]["perception"]["remembered_tiles"] == 0 &&
              plan[3]["reason"] != "going around obstacle" && plan[4]["reason"] == "going around obstacle" &&
              plan[7]["perception"]["remembered_tiles"] == 0 && plan[7]["perception"]["unknown_pixels"] > 0,
          "only overlapping static geometry can cover a single missing observation");
    for (string event : {"goal", "respawn", "map_change", "generation"}) {
        auto test = load("tests/replays/map_overlap.json");
        auto &seq = test["frames"];
        seq.erase(seq.begin() + 3, seq.end());
        auto missing = seq[2];
        seq[2] = {{"t", .15}, {"event", event}};
        seq.push_back(missing);
        missing["t"] = .3;
        seq.push_back(missing);
        check(replayTrace(test, settingsData)["frames"].back()["perception"]["remembered_tiles"] == 0,
              "previous wall leaked across " + event);
    }
    Scene unknown = arena();
    check(unknown.tileAt({-1, 450}) == Tile::unknown && unknown.tileAt({1920, 20}) == Tile::unknown,
          "outside the visible map must be unknown");
    auto torn = load("tests/replays/map_overlap.json");
    torn["frames"][2]["camera_reliable"] = false;
    check(replayTrace(torn, settingsData)["frames"][2]["perception"]["remembered_tiles"] == 0,
          "discard map memory on poor camera match");
    std::cout << "Map overlap, changed terrain, temporary danger and resets OK\n";
    volleys(cfg, fighter);
    auto playback = replay("tests/replays/volley.json", settingsData);
    check(playback["metrics"]["reversals_over_120_deg"] == 0 && playback["frames"][3]["reason"] == evading &&
              vec(playback["frames"][5]["move"]).x < -40,
          "crossing volley with camera motion and frame delay");
    courses(cfg);
    auto swap = replay("tests/replays/swap.json", settingsData);
    check(swap["metrics"]["target_changes"] == 1 && swap["metrics"]["reversals_over_120_deg"] == 0 &&
              swap["metrics"]["observed_progress_px"] == 27 && vec(swap["frames"].back()["move"]).x < -100,
          "switch once after losing a near-equal target");
}
