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
            t += std::array{.033, .067, .100, .125, .150, .193, .214, .12}[i % 8];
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
}
} // namespace
void offlineTests() {
    const auto cfg = settings("cfg");
    replayContracts(cfg);
    regressionTraces(cfg);
    inputTiming(cfg);
    std::cout << "Replay contracts OK\n";
}
