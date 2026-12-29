#include "core.hpp"

void modeTests(const J &cfg) {
    const auto gems = replay("tests/replays/gem_blink.json", cfg);
    auto &g = gems.at("frames");
    check(g[1]["reason"] == "falling back with the gem lead" && vec(g[1]["move"]).y > 0 &&
              g[2]["perception"]["gem_source"] == "memory" && !g[2]["attack_guard"].get<bool>() &&
              g[2]["actions"] == J::array({"attack"}),
          "ignore a spurious ball during a gem panel gap");
    check(g[3]["reason"] == "covering the gem carrier" &&
              g[3]["perception"]["units"][1]["gem_carrier"] == true &&
              g[4]["perception"]["gem_lead"] == false,
          "use only a confirmed gem lead and a unique carrier");
    auto ambiguous = load("tests/replays/gem_blink.json");
    ambiguous["frames"][4]["gem_source"] = "hud";
    auto both = replayTrace(ambiguous, cfg);
    auto &players = both["frames"][4]["perception"]["units"];
    check(players[1]["gem_carrier"] == false && players[2]["gem_carrier"] == false,
          "do not duplicate an ambiguous gem icon across overlapping fighters");
    ambiguous["frames"][4]["units"][1][1] = 1190;
    auto unique = replayTrace(ambiguous, cfg);
    check(unique["frames"][4]["perception"]["units"][2]["gem_carrier"] == true,
          "closest eligible fighter owns the single marker");
    auto blockedHome = load("tests/replays/gem_blink.json");
    blockedHome["frames"][1]["tiles"] = J::array({J::array({"gas", 610, 570, 1320, 830})});
    check(vec(replayTrace(blockedHome, cfg)["frames"][1]["move"]).y <= 1,
          "a gem lead cannot authorize retreat into poison");
    std::cout << "Gem source, overlap, carrier and mode gap OK\n";
    const auto placement = replay("tests/replays/showdown_rank.json", cfg);
    check(placement["history"].size() == 1 && placement["history"][0]["place"] == 3 &&
              placement["history"][0]["screen"] == "3rd_alt" &&
              placement["history"][0]["result"] == "unconfirmed" && placement["queue"][0]["wins"] == 0 &&
              placement["frames"][5]["actions"].empty(),
          "refine an existing generic result without replaying rewards or button presses");
    auto weak = load("tests/replays/showdown_rank.json");
    weak["frames"][5]["state"] = "unknown";
    check(!replayTrace(weak, cfg)["history"][0].contains("place"), "one rank frame is insufficient");
    weak["frames"][3]["state"] = "1st";
    weak["frames"][2]["state"] = "1st";
    check(replayTrace(weak, cfg)["history"][0]["place"] == 1, "record a confirmed direct rank");
    const auto heist = replay("tests/replays/heist.json", cfg);
    const auto &h = heist["frames"];
    check(h[1]["actions"].empty() && h[2]["reason"] == "attacking the confirmed safe" &&
              h[2]["actions"] == J::array({"attack"}) && vec(h[2]["aim"]).x > 85,
          "require a confirmed enemy safe");
    check(h[3]["reason"] == "defending our safe" && vec(h[3]["aim"]).x < -85,
          "prioritize a threat to the home safe");
    check(h[4]["actions"].empty() && std::abs(vec(h[4]["move"]).y) > 1 &&
              h[5]["reason"] == "approaching the enemy safe" && vec(h[5]["move"]).x > 1,
          "approach a reachable lane without firing through a wall");
    auto arc = load("tests/replays/heist.json");
    arc["brawler"] = "barley";
    check(replayTrace(arc, cfg)["frames"][4]["actions"] == J::array({"attack"}),
          "wall-capable fire at a confirmed safe");
    arc["frames"][4]["safes"][1]["confidence"] = .3;
    check(replayTrace(arc, cfg)["frames"][4]["actions"].empty(), "ignore a low-confidence safe");
    const auto zones = replay("tests/replays/hot_zone.json", cfg);
    const auto &z = zones["frames"];
    check(vec(z[1]["move"]).x > 120 && vec(z[2]["move"]).x < -150 &&
              z[3]["reason"] == "holding a safe position in the zone" && len(vec(z[3]["move"])) == 0,
          "choose an uncovered zone and then hold it");
    for (int i : {4, 5})
        check(z[i]["reason"] == "no safe entry to the zone" && len(vec(z[i]["move"])) == 0,
              "do not enter blocked or exposed approach");
    std::cout << "Heist and Hot Zone objectives OK\n";
}
