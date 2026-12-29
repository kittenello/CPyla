#include "core.hpp"
#include <iostream>

namespace {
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
    std::cout << "Replay contracts OK\n";
}
