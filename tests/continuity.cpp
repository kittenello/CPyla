#include "core.hpp"

namespace {
J drag(const J &cfg, double dt, bool accepted, bool camera) {
    auto input = load("tests/replays/respawn_drag.json");
    auto &frames = input.at("frames");
    const auto sample = frames[1];
    frames = J::array({frames[0]});
    for (int i = 0; i < 13; ++i) {
        auto f = sample;
        const double t = dt * i;
        const double moved = std::max(0., t - (accepted ? 0. : .19)) * 200;
        const double shift = std::max(0., t - dt - (accepted ? 0. : .19)) * 200;
        f["t"] = .1 + t;
        if (camera)
            f["camera_shift"] = {0, moved - shift};
        else
            f["units"][0][2] = 540 - moved;
        f["destination"] = {960, 90 + (camera ? moved : 0.)};
        frames.push_back(f);
    }
    frames.push_back({{"t", .1 + dt * 13}, {"event", "stop"}});
    return replayTrace(input, cfg);
}
} // namespace

void continuityTests(const J &cfg) {
    const auto escape = replay("tests/replays/healing_pause.json", cfg);
    const auto &frames = escape.at("frames");
    check(escape.at("metrics")["safe_route_frames"] == 5 && escape.at("metrics")["avoidable_pauses"] == 0 &&
              frames[6]["movement_status"] == "blocked" && frames[7]["movement_status"] == "healing pause",
          "distinguish a blocked escape from a justified pause");
    for (int i = 1; i <= 5; ++i) {
        check(vec(frames[i]["move"]).x < -25 && frames[i]["actions"].empty() && frames[i]["target"] == 0,
              "retreat during short contact loss and in confined space");
    }
    auto memory = load("tests/replays/healing_pause.json");
    auto &observed = memory["frames"];
    observed.erase(observed.begin() + 5, observed.end());
    for (size_t i = 2; i < observed.size(); ++i)
        observed[i]["camera_shift"] = J::array({12, 0});
    observed.push_back({{"t", .63},
                        {"state", "match"},
                        {"units", J::array({J::array({"player", 960, 540})})},
                        {"tiles", J::array()},
                        {"player_health", .31}});
    const auto end = replayTrace(memory, cfg);
    check(frames[4]["movement_status"] == "stationary with joystick" &&
              vec(end["frames"][4]["move"]).x < -25 &&
              end["frames"].back()["movement_status"] == "healing pause",
          "a stale position cannot keep retreating");
    std::cout << "Healing pauses on labelled steps: " << escape["metrics"]["avoidable_pauses"] << "/5\n";
    for (const double dt : {.04, .08, .135})
        for (bool camera : {false, true})
            for (bool accepted : {false, true}) {
                auto out = drag(cfg, dt, accepted, camera);
                const auto &m = out["metrics"];
                check(m["movement_retries"] == (accepted ? 0 : 1) &&
                          m["movement_presses"] == (accepted ? 1 : 2) &&
                          m["movement_releases"] == m["movement_presses"] && m["unnecessary_releases"] == 0 &&
                          m["observed_progress_px"] > 45 && m["reversals_over_120_deg"] == 0,
                      "drag recovery dt=" + std::to_string(dt) + " " + m.dump());
                if (!accepted) {
                    auto &e = out["touches"];
                    check(e[2]["action"] == 1 && e[3]["action"] == 0 && e[4]["action"] == 2 &&
                              e[2]["time"] < e[3]["time"] && e[3]["time"] < e[4]["time"],
                          "regrab must release, press, then drag");
                }
            }
    auto jitter = load("tests/replays/jitter_drag.json");
    const auto irregular = replayTrace(jitter, cfg);
    const auto &events = irregular["touches"];
    const auto &metrics = irregular["metrics"];
    check(metrics["dropped"] == 2 && metrics["stale"] == 1 && metrics["movement_timeouts"] == 1 &&
              metrics["movement_retries"] == 1 && metrics["movement_presses"] == 3 &&
              metrics["movement_releases"] == 3 && metrics["unnecessary_release_fraction"] == 0 &&
              metrics["reversals_over_120_deg"] == 0 && metrics["observed_progress_px"] == 111 &&
              irregular["frames"][4]["movement_status"] == "reacquiring" &&
              irregular["frames"][8]["movement_status"] == "expired" &&
              irregular["frames"][8]["actions"].empty() && irregular["frames"][9]["joystick_held"] == true &&
              events.size() == 9 && events[6]["time"] == .799 && events[6]["action"] == 0,
          "unreliable camera shift cannot confirm a drag, expired input cannot block a fresh press");
    jitter["frames"][2]["camera_reliable"] = true;
    check(replayTrace(jitter, cfg)["metrics"]["movement_retries"] == 0,
          "a reliable camera shift confirms an accepted drag under jitter");
    auto input = load("tests/replays/respawn_drag.json");
    auto out = replayTrace(input, cfg);
    const auto &f = out["frames"];
    check(f[3]["movement_status"] == "reacquiring" && f[3]["joystick_pending"] == true &&
              f[6]["movement_status"] == "hud gap" && f[6]["joystick_held"] == true &&
              f[6]["actions"].empty() && f[6]["touch_range"][0] == f[6]["touch_range"][1],
          "weak HUD may bridge only existing movement");
    auto blink = input["frames"][6];
    auto narrow = load("tests/replays/healing_pause.json");
    auto &nearWater = narrow["frames"];
    nearWater.erase(nearWater.begin() + 6, nearWater.end());
    nearWater.push_back(blink);
    nearWater.back()["t"] = .46;
    nearWater.back()["units"][0][2] = 540;
    nearWater.back()["player_health"] = .32;
    auto interruptedStep = replayTrace(narrow, cfg);
    const auto &last = interruptedStep["frames"].back();
    check(last["joystick_held"] == false && last["reason"] == "unsafe movement during occlusion" &&
              last["actions"].empty() && interruptedStep["touches"].back()["time"] == .46,
          "an occlusion without a new terrain mask must not extend a short escape into water");
    nearWater.back()["tiles"] = J::array();
    check(replayTrace(narrow, cfg)["frames"].back()["joystick_held"] == true,
          "fresh clear terrain supersedes the last visible obstacle");
    nearWater[5]["map_id"] = "previous";
    nearWater.back()["map_id"] = "next";
    check(replayTrace(narrow, cfg)["frames"].back()["joystick_held"] == false,
          "a map change must terminate a blind gesture");
    for (auto event : {"pause", "stop", "generation", "disconnect", "respawn", "exit", "cancel", "blink"})
        for (double offset : {.01, .017, .021, .029}) {
            auto interrupted = input;
            auto &seq = interrupted["frames"];
            seq.erase(seq.begin() + 4, seq.end());
            J last = {{"event", event}};
            if (string(event) == "exit")
                last = {{"state", "lobby_menu"}};
            if (string(event) == "cancel") {
                last = seq[1];
                last["player_health"] = .31;
            }
            if (string(event) == "blink")
                last = blink;
            last["t"] = .19 + offset;
            seq.push_back(last);
            seq.push_back({{"t", .51}, {"event", "drop"}});
            const auto checked = replayTrace(interrupted, cfg);
            for (auto &e : checked["touches"]) {
                check(e["time"] <= last["t"], "deferred movement leaked after " + string(event));
                if (e["time"] == last["t"])
                    check(e["action"] == 1, "coincident regrab before cancellation");
            }
            check(checked["metrics"]["movement_presses"] == checked["metrics"]["movement_releases"],
                  "unbalanced regrab");
        }
    auto repeated = input;
    auto &seq = repeated["frames"];
    seq.erase(seq.begin() + 7, seq.end());
    for (auto t : {.46, .52, .62}) {
        blink["t"] = t;
        seq.push_back(blink);
    }
    auto faded = replayTrace(repeated, cfg);
    check(faded["frames"][8]["joystick_held"] == false && faded["frames"].back()["joystick_pending"] == false,
          "bad HUD kept movement alive");
    input["frames"][6]["tiles"] = J::array({J::array({"water", 900, 420, 1020, 463})});
    check(replayTrace(input, cfg)["frames"][6]["joystick_held"] == false, "blind movement into water");
    input["frames"][6]["tiles"] = J::array();
    input["frames"][6]["hazards"] = J::array(
        {J{{"kind", "mine"}, {"point", {960, 430}}, {"radius", 32}, {"confidence", .9}, {"ttl_ms", 300}}});
    check(replayTrace(input, cfg)["frames"][6]["joystick_held"] == false, "blind movement into a new hazard");
    for (bool delayed : {false, true}) {
        InputTimeline sender(cfg.at("buttons"), .18);
        vector<Event> sent;
        EventSink record = [&](const Event &e) { sent.push_back(e); };
        Decision move;
        move.move = {0, -90};
        sender.submit(move, 1, 0, 1, 0, record);
        move.regrabMovement = true;
        sender.submit(move, 1.14, 0, 1.14, 0, record);
        if (!delayed) {
            move.regrabMovement = false;
            move.move = {90, 0};
            sender.submit(move, 1.15, 0, 1.15, 0, record);
            sender.tick(1.18, 0, record);
            check(sent.back().action == 2 &&
                      sent.back().point == vec(cfg.at("buttons").at("movement_joystick")) + V(100, 0),
                  "regrab used obsolete direction");
        } else {
            sender.tick(1.6, 0, record);
            check(sent.size() == 3 && sender.controls.active.empty() && sender.controls.pending.empty(),
                  "late sender resurrected an expired joystick gesture");
        }
    }
    std::cout << "Regrab: 12 time/camera cases, 32 interrupted gestures and HUD gaps OK\n";
}
