#include "core.hpp"
#include <iostream>

namespace {
void regressionTraces(const J &cfg) {
    const auto gap = replay("tests/replays/short_gap.json", cfg);
    int starts = 0, stops = 0;
    for (const auto &event : gap.at("touches")) {
        if (event["id"] == 1) {
            starts += event["action"] == 0;
            stops += event["action"] == 1;
        }
    }
    std::cout << "short_gap: " << starts << " downs, " << stops << " ups\n";
    check(starts == 1 && stops == 1 && gap["touches"].back()["time"] == .25,
          "joystick interrupted by one missing player sample");
    const auto pickup = replay("tests/replays/pickup_charge.json", cfg);
    auto center = vec(cfg.at("buttons").at("attack"));
    int backwards = 0, cancelled = 0;
    for (const auto &event : pickup.at("touches")) {
        if (event["id"] != 2 || event["action"] != 1)
            continue;
        backwards += vec(event["pos"]).y > center.y;
        cancelled += len(vec(event["pos"]) - center) < 1 && event["time"] < 1.18;
    }
    std::cout << "pickup_charge: " << backwards << " backward releases, " << cancelled
              << " neutral cancellations\n";
    check(!backwards && cancelled == 1 && !pickup["frames"][2]["holding"].get<bool>(),
          "unsafe ball pickup while charging");
}
void attackLifetime(const J &cfg) {
    InputTimeline input(cfg.at("buttons"), .18);
    const auto center = vec(cfg.at("buttons").at("attack"));
    vector<Event> sent;
    const EventSink record = [&](const Event &e) {
        if (e.pointer == 2)
            sent.push_back(e);
    };
    Decision held;
    held.aim = {0, 95};
    held.actions = {"down"};
    held.chargeLimit = .4;
    input.submit(held, 1, 0, 1, 0, record);
    input.tick(1.02, 0, record);
    Decision run;
    run.move = {20, 80};
    for (int i = 1; i <= 5; i++) {
        double t = 1 + i * .09;
        input.submit(run, t, 0, t, 0, record);
    }
    check(!input.controls.active.contains(2) && input.controls.active.contains(1) &&
              sent.back().action == 1 && sent.back().point == center,
          "lost up kept a charge alive during normal movement");
    sent.clear();
    input.submit(held, 1.5, 0, 1.5, 0, record);
    input.tick(1.52, 0, record);
    Decision kick;
    kick.actions = {"up", "kick_ball", "attack", "super"};
    kick.aim = {0, -95};
    input.submit(kick, 1.53, 0, 1.53, 0, record);
    input.submit(held, 1.56, 0, 1.56, 0, record);
    input.tick(1.61, 0, record);
    check(sent.size() == 4 && sent[0].action == 0 && sent[2].action == 2 &&
              sent[2].point == center + kick.aim && sent[3].kick && sent[3].action == 1 &&
              input.controls.active.empty() && input.controls.pending.empty(),
          "charge and ball kick must share one directed gesture");
    sent.clear();
    Decision tap;
    tap.aim = {0, 95};
    tap.actions = {"attack"};
    input.submit(tap, 2, 0, 2, 0, record);
    Decision pickup;
    pickup.protectAttack = true;
    input.submit(pickup, 2.005, 0, 2.005, 0, record);
    input.tick(2.04, 0, record);
    check(sent.size() == 2 && sent.back().action == 1 && sent.back().point == center,
          "a queued attack survived pickup");
    sent.clear();
    input.submit(kick, 3, 0, 3, 0, record);
    input.clear(3.01, record);
    check(!sent.back().kick && sent.back().point == center && input.controls.active.empty(),
          "interrupted kick counted as applied");
    input.submit(held, 4, 0, 4, 0, record);
    input.tick(4.02, 0, record);
    bool failed = false;
    try {
        input.clear(4.1, [&](const Event &e) {
            if (e.action == 1)
                throw runtime_error("sink dropped up");
        });
    } catch (const std::exception &) {
        failed = true;
    }
    check(failed && input.controls.active.contains(2), "a failed send removed the active pointer");
    input.clear(4.11, record);
    check(input.controls.active.empty() && sent.back().action == 1 && sent.back().point == center,
          "retry missing up");
    InputTimeline stationary(cfg.at("buttons"), .32);
    stationary.submit(held, 4.7, 0, 5, 0, record);
    stationary.tick(5.15, 0, record);
    check(stationary.controls.active.contains(2), "slow stationary frame cancelled a valid charge early");
    stationary.tick(5.35, 0, record);
    check(stationary.controls.active.empty() && stationary.interruptedCharge == 4.7,
          "the timeout must report which charge was interrupted");
    Brain newer;
    newer.hold = 5.4;
    newer.syncCharge(stationary.interruptedCharge);
    check(newer.hold == 5.4, "a delayed timeout must not cancel a newer charge");
    Decision bridge;
    bridge.input = InputIntent::bridge;
    input.submit(tap, 6, 0, 6, 0, record);
    input.submit(bridge, 6.028, 0, 6.028, 0, record);
    check(sent.back().point == center && sent.back().action == 1, "cancel before flushing a coincident shot");
    auto recovery = replay("tests/replays/stalled_charge.json", cfg);
    check(!recovery["frames"][3]["holding"].get<bool>() &&
              recovery["frames"][4]["actions"] == J::array({"down"}) &&
              std::ranges::count_if(recovery["touches"],
                                    [](const J &e) { return e.at("id") == 2 && e.at("action") == 0; }) == 2,
          "resume charging after a video stall");
}
void inputTiming(const J &cfg) {
    for (const double maxAge : {.18, .32}) {
        InputTimeline input(cfg.at("buttons"), maxAge, 5);
        vector<Event> events;
        const EventSink record = [&](const Event &e) { events.push_back(e); };
        auto advance = [&](double t) {
            while (input.nextWake() <= t)
                input.tick(input.nextWake(), 5, record);
        };
        Decision run;
        double t = 10;
        for (int i = 0; i < 120; ++i) {
            t += std::array{.033, .214, .067, .100, .125, .150, .193, .12}[i % 8];
            advance(t);
            run.move = i % 2 ? V(80, 60) : V(60, 80);
            input.submit(run, t - .045, 5, t, 5, record);
        }
        check(events.size() == 121 && events.front().action == 0 &&
                  std::ranges::count_if(events, [](auto &e) { return e.action == 2; }) == 120,
              "extra release when changing direction under load");
        Decision stale = run;
        stale.move = -run.move;
        stale.actions = {"attack"};
        auto deadline = input.deadline;
        for (double age : {.3, .4, .5}) {
            if (age <= maxAge)
                continue;
            t += .01;
            check(!input.submit(stale, t - age, 5, t, 5, record) && events.size() == 121 &&
                      input.deadline == deadline,
                  "expired input was accepted or renewed an earlier command");
        }
        advance(deadline + .01);
        check(input.timeouts == 1 && events.size() == 122 && events.back().action == 1 &&
                  input.controls.active.empty(),
              "failed to release after stall");
        t += 1;
        check(!input.submit(stale, t - .01, 4, t, 5, record), "previous generation sent commands");
        input.submit(stale, t - .02, 5, t, 5, record);
        input.tick(t + .003, 6, record);
        const auto count = events.size();
        input.tick(t + .2, 6, record);
        check(events.size() == count && input.controls.active.empty() && input.controls.pending.empty(),
              "old gesture escaped generation change");
    }
    for (string event : {"pause", "stop", "freeze", "disconnect", "generation", "respawn"}) {
        auto content = load("tests/replays/pickup_charge.json");
        content["frames"].erase(content["frames"].begin() + 2, content["frames"].end());
        content["frames"].push_back({{"t", 1.08}, {"event", event}});
        content["frames"].push_back({{"t", 1.5}, {"event", "drop"}});
        auto out = replayTrace(content, cfg);
        std::map<int, int> balance;
        for (auto &e : out.at("touches")) {
            check(e.at("time") <= 1.08, "touch survived " + event);
            int &held = balance[e.at("id").get<int>()];
            held += e.at("action") == 0 ? 1 : e.at("action") == 1 ? -1 : 0;
            check(held >= 0 && held <= 1, "unbalanced touch on " + event);
        }
        check(balance.size() == 2 && !balance[1] && !balance[2], "did not release on " + event);
    }
}
void replayContracts(const J &cfg) {
    auto input = load("tests/replays/observations.json");
    const auto output = replayTrace(input, cfg);
    const auto &frames = output.at("frames");
    check(output.at("live") == false && output.at("metrics").at("stale") == 2, "stale frame accounting");
    check(output.at("metrics").at("dropped") == 1, "missing frame accounting");
    const auto &obs = frames[1].at("perception");
    check(obs.at("ball_game") == true && obs.at("own_goal") == J::array({960, 940}) &&
              obs.at("ammo_empty") == true && obs.at("super_ready") == true &&
              obs.at("gadget_ready") == true && obs.at("hypercharge_ready") == true &&
              obs.at("camera_shift") == J::array({12, -6}) && obs["projectiles"].size() == 1 &&
              obs["water_pixels"] > 0,
          "replay loses a supplied observation");
    for (size_t n : {2, 3})
        check(frames[n]["reason"] == "stale frame" && frames[n]["actions"].empty() &&
                  len(vec(frames[n]["move"])) == 0,
              "expired frames produce no movement or attack");
    auto other = replayTrace(input, cfg);
    other["frames"][1]["perception"]["timing_ms"]["total_ms"] = 1234.;
    check(compareReplay(output, other).at("equal") == true, "comparing decisions must ignore machine timing");
    auto otherTerrain = input;
    otherTerrain["frames"][1]["tiles"].push_back(J::array({"wall", 1680, 200, 1705, 250}));
    auto wall = replayTrace(otherTerrain, cfg);
    auto difference = compareReplay(output, wall);
    check(difference["equal"] == false && difference["observations"]["first"] == 1 &&
              difference["observations"]["changed"] == 1 && difference["frames"]["changed"] == 0 &&
              difference["touches"]["changed"] == 0,
          "detect a different wall outside the chosen path");
    auto legacy = output;
    for (auto &frame : legacy["frames"])
        frame["perception"].erase("terrain_sha256");
    check(compareReplay(legacy, wall)["equal"] == true, "older output has no terrain digest");
    other["frames"][1]["reload_limited"] = true;
    check(compareReplay(output, other)["frames"]["first"] == 1, "ammo retry guard diff");
    other["frames"][1]["reload_limited"] = false;
    other["frames"][1]["perception"]["ammo_empty"] = false;
    const auto changed = compareReplay(output, other);
    check(changed["observations"]["first"] == 1 && changed["observations"]["changed"] == 1 &&
              changed["frames"]["changed"] == 0 && changed["equal"] == false,
          "separate observational differences");
    other["frames"][1]["perception"]["ammo_empty"] = true;
    other["frames"][1]["reason"] = "changed";
    check(compareReplay(output, other)["frames"]["first"] == 1, "reason diff");
    other["touches"][0]["pos"][0] = 876;
    check(compareReplay(output, other)["touches"]["first"] == 0, "touch diff");
    const auto reject = [&](J patch, string hint) {
        J invalid = input;
        invalid["frames"][1].update(patch);
        try {
            replayTrace(invalid, cfg);
        } catch (const std::exception &e) {
            const string msg = e.what();
            check(msg.find("frames[1]") != string::npos && msg.find(hint) != string::npos,
                  msg + " lacks field/index");
            return;
        }
        throw runtime_error("invalid trace accepted: " + hint);
    };
    reject({{"player_health", 1.01}}, "player_health");
    reject({{"player_health", "?"}}, "player_health");
    reject({{"delay_ms", -1}}, "delay_ms");
    reject({{"send_delay_ms", "bad"}}, "send_delay_ms");
    reject({{"super_ready", 1}}, "super_ready");
    reject({{"camera_shift", {2}}}, "camera_shift");
    reject({{"units", J::array({J::array({"player", 10, 10}), J::array({"player", 11, 12})})}}, "duplicate");
    reject({{"tiles", J::array({J::array({"lava", 10, 0, 500, 700})})}}, "tile");
    reject({{"projectiles", J::array({J{{"point", {1, 1}}, {"axis", {0, 0}}}})}}, "axis");
    reject({{"t", 0}}, "increase");
    reject({{"extra_scene", true}}, "extra_scene");
    reject({{"frame_id", 3.1}}, "frame_id");
    reject({{"ammo_state", "full"}}, "ammo_state");
    reject({{"health_confidence", .9}}, "health_confidence");
    reject({{"camera_reliable", 1}}, "camera_reliable");
    reject({{"hazards",
             J::array({J{
                 {"kind", "area"}, {"radius", 80}, {"point", {1, 1}}, {"ttl_ms", -1}, {"confidence", .9}}})}},
           "ttl_ms");
    reject({{"mode", "heist"},
            {"safes", J::array({J{{"point", {90, 630}}, {"team", "both"}, {"confidence", 1}}})}},
           "owner");
    reject({{"mode", "hot_zone"},
            {"zones",
             J::array({J{{"point", {70, 630}}, {"owner", "ally"}, {"radius", 0}, {"confidence", .9}}})}},
           "zone radius");
    reject({{"gem_game", true}, {"gem_score", {9, -1}}}, "score");
    reject({{"gem_game", true}, {"gem_carriers", {99}}}, "gem_carrier");
    reject({{"ball_game", false}}, "ball_game");
    reject({{"projectiles", J::array({J{{"point", {2, 1}}}})}}, "axis");
    reject({{"projectiles", J::array({J{{"point", {1, 1}}, {"axis", {1, 2}}, {"side", 4}}})}}, "side");
    reject({{"state", false}}, "state");
    reject({{"tiles", J::array({J::array({1, 50, 20, 70, 30})})}}, "tile");
    auto active = load("tests/replays/short_gap.json");
    active["max_age_ms"] = 180;
    auto &sequence = active["frames"];
    sequence.erase(sequence.begin() + 2, sequence.end());
    sequence[1]["t"] = .1;
    J late = sequence[1];
    late.update(J{{"t", .31}, {"delay_ms", 200}});
    sequence.push_back(late);
    sequence.push_back(
        {{"t", .32}, {"state", "match"}, {"units", J::array({J::array({"player", 960, 540})})}});
    auto kept = replayTrace(active, cfg);
    check(kept["frames"][2]["reason"] == "stale frame" && kept["metrics"]["movement_presses"] == 1,
          "stale visible frame must not interrupt a bounded movement");
    sequence[2]["battle_hud"] = false;
    auto cleared = replayTrace(active, cfg);
    check(cleared["frames"][2]["reason"] == "stale screen" && cleared["metrics"]["movement_presses"] == 2 &&
              cleared["touches"][2]["time"] == .31 && cleared["touches"][2]["action"] == 1,
          "release on a stale screen without the HUD");
}
} // namespace
void hudContracts();
void combatContracts();
void navigationContracts();
void ballContracts();
void terrainContracts();
void continuityTests(const J &cfg);
void modeTests(const J &cfg);
void providerTests();
void offlineTests() {
    const auto buttons = settings("cfg").at("buttons");
    Controls spawn{buttons};
    Decision move;
    move.move = {0, -100};
    vector<Event> events;
    const auto record = [&](const Event &e) { events.push_back(e); };
    spawn.apply(move, 1);
    spawn.flush(1, record);
    move.regrabMovement = true;
    spawn.apply(move, 1.2);
    spawn.flush(1.2, record);
    check(events.size() == 3 && events.back().action == 1, "Release the ignored spawn press");
    move.regrabMovement = false;
    spawn.apply(move, 1.21);
    spawn.flush(1.24, record);
    check(events.size() == 5 && events[3].action == 0 && events[4].action == 2,
          "Send a fresh delayed drag when respawning");
    move.regrabMovement = true;
    spawn.apply(move, 1.4);
    spawn.flush(1.4, record);
    spawn.apply(Decision{}, 1.41);
    spawn.flush(1.5, record);
    check(spawn.active.empty() && spawn.pending.empty(), "Stopping cancels a queued respawn press");
    const auto cfg = settings("cfg");
    replayContracts(cfg);
    regressionTraces(cfg);
    inputTiming(cfg);
    attackLifetime(cfg);
    hudContracts();
    combatContracts();
    navigationContracts();
    ballContracts();
    terrainContracts();
    continuityTests(cfg);
    modeTests(cfg);
    providerTests();
    std::cout << "Replay contracts OK\n";
}
