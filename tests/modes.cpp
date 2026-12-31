#include "core.hpp"
#include "battle_clip.hpp"

void modeTests(const J &cfg) {
    {
        Flow flow;
        Brain brain;
        Scene gift;
        gift.state = "daily_gift";
        gift.battleHud = false;
        J data = {{"queue", J::array()}, {"history", J::array()}};
        InputTimeline timeline(cfg.at("buttons"), .09, 1);
        vector<Event> events;
        auto send = [&](const Event &event) { events.push_back(event); };
        auto step = [&](double t, bool enabled = true) {
            auto d = flow.process(gift, t, data, cfg, enabled);
            flow.interrupt(brain, gift, t, d);
            timeline.submit(d, t, 1, t, 1, send);
        };
        step(.8, false);
        step(.9, false);
        check(events.empty(), "no reward gesture with menu input disabled");
        for (double t : {1., 2.4, 3.8}) {
            step(t);
            step(t + .04);
            step(t + .09);
            timeline.tick(t + .15, 1, send);
            check(events.size() == 10 && events.front().action == 0 && events.back().action == 1 &&
                      events.front().point.x - events.back().point.x > 500 && timeline.controls.active.empty(),
                  "repeat the full swipe while a gift is visible");
            events.clear();
            step(t + .4);
            check(events.empty(), "wait for the gift animation");
        }
        gift.state = "unknown";
        step(5.2);
        step(5.3);
        check(events.empty(), "never swipe outside the gift screen");
        gift.state = "daily_reward";
        step(5.5);
        step(5.6);
        timeline.tick(5.7, 1, send);
        check(events.size() == 2 && events.front().point == vec(cfg.at("buttons").at("middle")),
              "dismiss the revealed reward");
        events.clear();
        gift.state = "daily_gift";
        step(7.);
        step(7.1);
        timeline.tick(7.25, 1, send);
        check(events.size() == 10 && timeline.controls.active.empty(), "open the next gift");
    }
    {
        Flow flow;
        J data = {{"queue", J::array({"colt"})}};
        Scene cards;
        cards.state = "lineup";
        cards.battleHud = false;
        cards.lineup = 12;
        cards.menuPoint = V(960, 270);
        check(!flow.process(cards, 1, data, cfg, true).menuTap, "confirm lineup first");
        check(!flow.process(cards, 1.1, data, cfg, false).menuTap, "manual lineup");
        check(flow.process(cards, 1.2, data, cfg, true).menuTap.has_value(), "reveal names");
        check(!flow.process(cards, 1.3, data, cfg, true).menuTap, "avoid toggling cards twice");
        cards.identified = 9;
        check(!flow.process(cards, 10, data, cfg, true).menuTap, "names already shown");
        cards.identified = 0;
        flow.inMatch = true;
        check(!flow.process(cards, 11, data, cfg, true).menuTap, "no lineup taps in combat");
    }
    {
        cv::Mat rgb = cv::Mat::zeros(900, 1600, CV_8UC3);
        cv::putText(rgb, "BOT", {780, 420}, cv::FONT_HERSHEY_SIMPLEX, .5, cv::Scalar(240, 100, 100), 2);
        cv::Mat mask;
        cv::extractChannel(rgb, mask, 0);
        auto label = mask(cv::boundingRect(mask)).clone();
        Lineup lineup;
        lineup.names = {label, label};
        lineup.roster = {"sprout", "colt"};
        Scene scene;
        scene.units = {{"enemy", {960, 620}}};
        auto &enemy = scene.units.front();
        enemy.healthBar = V(800, 450);
        lineup.identify(rgb, scene);
        check(enemy.identity.empty(), "duplicate names stay unknown");
        lineup.names.pop_back();
        lineup.roster.pop_back();
        enemy.ambiguousHealth = true;
        lineup.identify(rgb, scene);
        check(enemy.identity.empty(), "ignore uncertain health bars");
        enemy.ambiguousHealth = false;
        lineup.identify(rgb, scene);
        check(enemy.identity == "sprout", "link nickname to brawler");
    }
    auto battle = [&](string mode, vector<Object> units, int fallen = 0) {
        Scene scene;
        scene.mode = mode;
        scene.units = units;
        scene.fallen = fallen;
        scene.terrain = cv::Mat1b::zeros(360, 640);
        Brain brain;
        Script strategy{"universal_smart"};
        const auto info = load("cfg/brawlers_info.json").at("colt");
        brain.decide(scene, 1., strategy, "colt", info, cfg.at("native"));
        return brain.decide(scene, 1.1, strategy, "colt", info, cfg.at("native"));
    };
    Object player{"player", {960, 540}}, mate{"teammate", {1250, 540}}, foe{"enemy", {1300, 540}};
    {
        const auto root = fs::temp_directory_path() / ("cpyla-clip-" + token());
        BattleClip clip;
        Scene s;
        s.mode = "solo_showdown";
        s.units = {player};
        const cv::Mat rgb = cv::Mat::zeros(450, 800, CV_8UC3);
        clip.sample(rgb, s, {}, 1.);
        clip.save(root, {{"result", "interrupted"}});
        const auto path = clip.lastReview;
        auto first = load(path);
        clip.revise({{"result", "unconfirmed"}});
        clip.revise({{"result", "unconfirmed"}, {"place", 8}});
        const auto late = load(path);
        check(late["frames"] == first["frames"] && late["match"]["place"] == 8,
              "late rank updates the same clip without losing frames");
        clip.sample(rgb, s, {}, 9.);
        clip.revise({{"place", 1}});
        check(load(path) == late, "resumed play detaches the earlier clip");
        fs::remove(path.parent_path() / "0.jpg");
        fs::remove(path);
        fs::remove(path.parent_path());
        fs::remove(root / "training");
        fs::remove(root);
    }
    {
        for (const string mode : {"solo_showdown", "duo_showdown"}) {
            Flow flow;
            J data = {{"queue", J::array({J{{"brawler", "colt"}}})}, {"history", J::array()}};
            Scene scene;
            scene.mode = mode;
            scene.state = "match";
            scene.units = {player};
            scene.terrain = cv::Mat1b::zeros(360, 640);
            for (double t : {1., 1.1})
                flow.process(scene, t, data, cfg, false);
            scene.state = "showdown_result";
            scene.resultPlace = 9;
            flow.process(scene, 2., data, cfg, false);
            scene.resultPlace = 10;
            flow.process(scene, 2.1, data, cfg, false);
            auto &history = data["history"];
            check(history.size() == 1 && !history.back().contains("place"), "reject a flickering rank");
            flow.process(scene, 2.2, data, cfg, false);
            check(flow.placementUpdated == (mode == "solo_showdown") &&
                      history.back().value("place", 0) == (mode == "solo_showdown" ? 10 : 0),
                  "confirm numeric placement only for solo");
            flow.process(scene, 2.3, data, cfg, false);
            check(!flow.placementUpdated && history.size() == 1, "do not duplicate a late placement");
        }
    }
    {
        Brain brain;
        brain.firstActive = 1;
        Scene s;
        s.mode = "solo_showdown";
        s.units = {player};
        s.terrain = cv::Mat1b::zeros(360, 640);
        auto retry = [&](double t) {
            Decision d;
            d.move = {100, 0};
            brain.recoverMovement(s, d, t);
            return d.regrabMovement;
        };
        check(!retry(2), "start moving");
        s.units[0].p.x += 12;
        check(!retry(2.1) && brain.motionAccepted, "movement accepted");
        s.centeredMovement = true;
        check(!retry(2.3) && retry(2.6) && !retry(2.8) && !retry(3.2), "recover lost mid-match drag once");
        cv::rectangle(s.terrain, {336, 160}, {341, 200}, int(Tile::wall), cv::FILLED);
        check(!retry(4.) && !retry(4.3), "do not regrab against a wall");
        s.terrain.setTo(0);
        s.cameraReliable = false;
        check(!retry(4.4) && !retry(4.8), "do not regrab on uncertain camera");
        s.cameraReliable = true;
        check(!retry(4.9), "wait for persistent loss of movement");
        s.centeredMovement = false;
        check(!retry(5.2), "active drag cancels retry");
    }
    {
        auto evaluate = [&](Scene scene) {
            scene.mode = scene.remaining == 2 ? "duo_showdown" : "solo_showdown";
            scene.terrain = cv::Mat1b::zeros(360, 640);
            return Brain{}.decide(scene, 1., Script{"universal_smart"}, "colt",
                                  load("cfg/brawlers_info.json").at("colt"), cfg.at("native"));
        };
        Scene duel;
        duel.units = {player, foe};
        duel.ammoEmpty = true;
        const auto retreat = evaluate(duel);
        check(retreat.move.x < 0 && retreat.reason == "surviving showdown pressure" && len(retreat.aim) == 0,
              "withdraw on empty ammo");
        duel.playerHealth = 1.;
        duel.units[1].health = .15;
        check(evaluate(duel).move.x < 0, "avoid chasing a wounded enemy while reloading");
        duel.playerHealth.reset();
        duel.ammoEmpty = false;
        duel.units[1].cubes = 7;
        duel.units[1].health = .2;
        check(evaluate(duel).reason != "surviving showdown pressure", "safe finish despite cube gap");
        duel.units.push_back({"enemy", {660, 540}});
        auto crossfire = evaluate(duel);
        check(crossfire.reason == "surviving showdown pressure" && std::abs(crossfire.move.y) > 70,
              "escape between opponents");
        duel.units = {player, {"enemy", {1210, 540}}, {"enemy", {960, 930}}};
        duel.units.back().health = .2;
        duel.remaining = 2;
        check(evaluate(duel).aim.y > 80, "prioritize wounded target in final duel");
        Scene split;
        split.units = {player, {"teammate", {610, 540}}, {"power_cube", {1260, 540}}};
        check(battle("duo_showdown", split.units).move.x < 0, "do not split for a cube");
        Scene edge;
        edge.mode = "solo_showdown";
        edge.units = {player, {"power_cube", {1060, 540}}};
        edge.terrain = cv::Mat1b::zeros(360, 640);
        cv::rectangle(edge.terrain, {380, 0}, {639, 359}, int(Tile::gas), cv::FILLED);
        const auto avoid = Brain{}.decide(edge, 1., Script{"universal_smart"}, "colt",
                                          load("cfg/brawlers_info.json").at("colt"), cfg.at("native"));
        check(avoid.move.x < 0 && avoid.reason == "moving ahead of gas",
              "avoid approaching poison for a pickup");
        Scene hud;
        hud.mode = "duo_showdown";
        cv::Mat screen = cv::Mat::zeros(900, 1600, CV_8UC3);
        readShowdownHud(screen, hud);
        check(hud.remaining == -1, "unreadable count stays unknown");
        cv::rectangle(screen, {244, 40, 6, 6}, cv::Scalar::all(255), cv::FILLED);
        cv::rectangle(screen, {244, 55, 6, 6}, cv::Scalar::all(255), cv::FILLED);
        const string two = "11110111110001100110011101111111111";
        for (int i = 0; i < 35; ++i)
            if (two[i] == '1')
                cv::rectangle(screen, {260 + i % 5 * 4, 31 + i / 5 * 5, 4, 5}, cv::Scalar::all(255),
                              cv::FILLED);
        readShowdownHud(screen, hud);
        check(hud.remaining == 2, "read a final showdown");
        screen({259, 28, 38, 42}).setTo(cv::Scalar::all(0));
        const string one = "11111111110011100111001110011100111";
        for (int i = 0; i < 35; ++i)
            if (one[i] == '1')
                cv::rectangle(screen, {263 + i % 5 * 3, 31 + i / 5 * 5, 3, 5}, cv::Scalar::all(255),
                              cv::FILLED);
        readShowdownHud(screen, hud);
        check(hud.remaining == 1, "read the last surviving team");
        hud.units = {player};
        MatchReview lastTeam;
        lastTeam.nextEscape = 4;
        for (double t : {1., 1.2, 1.4})
            lastTeam.observe(hud, t, J::array(), "colt");
        J ended;
        lastTeam.record(ended, 1.6);
        check(ended["review"].value("last_team_visible", false) && !ended["review"].contains("end_risk") &&
                  !ended.contains("place"), "post-battle stillness is not a death or a verified rank");
        Tracker tracker;
        Scene turn;
        turn.mode = "solo_showdown";
        turn.units = {foe};
        tracker.update(turn, 1., true, {});
        turn.units[0].p.x += 24;
        tracker.update(turn, 1.1, true, {});
        turn.units[0].p.y += 24;
        tracker.update(turn, 1.2, true, {});
        check(!turn.units[0].predictable, "wait for a stable heading after a sharp turn");
    }
    {
        Scene end;
        end.mode = "solo_showdown";
        end.units = {player, foe};
        end.ammoEmpty = true;
        end.playerHealth = .22;
        J history = J::array();
        for (int i = 0; i < 3; ++i) {
            MatchReview match;
            for (double t : {1., 1.2, 1.4})
                match.observe(end, t, history, "colt");
            check(match.caution == 0, "avoid adapting from a tiny sample");
            J entry = {{"brawler", "colt"}, {"result", "defeat"}};
            match.record(entry, 2.);
            check(entry["review"]["exposure"] == true, "detect repeated exposure without ammo");
            history.push_back(entry);
            J stale;
            match.record(stale, 8.);
            check(!stale["review"].contains("exposure"), "no learning from missing final frames");
        }
        MatchReview learned;
        learned.observe(end, 1., history, "colt");
        check(learned.caution == 3, "bounded caution after three exposed defeats");
        MatchReview other;
        other.observe(end, 1., history, "pam");
        check(other.caution == 0, "keep brawlers separate");
        end.mode = "duo_showdown";
        learned.observe(end, 2., history, "colt");
        check(learned.caution == 0, "keep modes separate");
        end.mode = "solo_showdown";
        for (auto &row : history)
            row["result"] = "unconfirmed";
        learned.observe(end, 3., history, "colt");
        check(learned.caution == 0, "unknown results do not teach losses");
        end.mode = "trio_showdown";
        for (auto &row : history) {
            row["review"]["mode"] = end.mode;
            row["place"] = 4;
        }
        learned.observe(end, 4., history, "colt");
        check(learned.caution == 3, "confirmed last place in trio counts as a loss");
        end.mode = "solo_showdown";
        for (auto &row : history)
            row["review"]["mode"] = end.mode;
        learned.observe(end, 5., history, "colt");
        check(learned.caution == 0, "fourth in solo is not a loss");
    }
    foe.cubes = 6;
    player.cubes = 1;
    check(battle("solo_showdown", {player, foe}).reason == "surviving showdown pressure",
          "avoid stronger solo");
    check(battle("duo_showdown", {player}, 1).reason == "waiting in cover for respawn", "wait for duo");
    check(battle("trio_showdown", {player}, 2).reason == "waiting in cover for respawn", "wait for trio");
    check(battle("trio_showdown", {player, mate, {"teammate", {1220, 690}}}).reason == "regrouping with trio",
          "trio center");
    check(battle("duo_showdown", {player, mate, {"power_cube", {1260, 550}}}).reason ==
              "covering teammate pickup",
          "share pickup");
    foe.cubes = 1;
    mate.health = .2;
    check(battle("duo_showdown", {player, mate, foe}).reason == "supporting wounded teammate",
          "rescue partner");
    Scene closing;
    closing.mode = "solo_showdown";
    closing.terrain = cv::Mat1b::zeros(360, 640);
    closing.units = {player};
    cv::rectangle(closing.terrain, {213, 120}, {250, 240}, int(Tile::gas), cv::FILLED);
    cv::rectangle(closing.terrain, {344, 165}, {372, 195}, int(Tile::bush), cv::FILLED);
    closing.gas = {1, 0};
    Brain survivor;
    auto hide = survivor.decide(closing, 1., Script{"universal_smart"}, "elprimo",
                                load("cfg/brawlers_info.json").at("elprimo"), cfg.at("native"));
    check(hide.reason == "holding safe showdown ground" && hide.move.x > 0 &&
              !closing.blocked(player.p, player.p + hide.move),
          "solo late circle cover");
    const auto knockout = replay("tests/replays/knockout.json", cfg);
    auto &team = knockout.at("frames");
    check(team[1]["reason"] == "regrouping in knockout" && vec(team[1]["move"]).x < -350 &&
              team[2]["reason"] == "regrouping in knockout" && vec(team[2]["move"]).y < -325 &&
              team[3]["reason"] == "taking cover from multiple enemies" &&
              team[4]["reason"] != "regrouping in knockout",
          "prefer safe support, avoid gas, respect numerical advantage");
    auto basic = load("tests/replays/knockout.json");
    basic["style"] = "default_up.pyla";
    const auto normal = replayTrace(basic, cfg);
    check(normal["frames"][3]["reason"] == "taking cover from multiple enemies" &&
              vec(normal["frames"][3]["move"]).x < 0 &&
              normal["frames"][4]["reason"] != "regrouping in knockout",
          "basic movement must count both teams before choosing cover or regrouping");
    basic["frames"][4]["tiles"] = J::array({J::array({"gas", 1050, 555, 1160, 635})});
    check(replayTrace(basic, cfg)["frames"][4]["reason"] == "regrouping in knockout",
          "a nearby ally in gas cannot justify staying separated from safe support");
    const auto solo = replay("tests/replays/showdown_pickups.json", cfg);
    auto &drops = solo.at("frames");
    Scene cover;
    cover.terrain = cv::Mat1b::zeros(360, 640);
    cv::rectangle(cover.terrain, {353, 220}, {377, 290}, int(Tile::wall), cv::FILLED);
    const V sheltered = V(960, 540) + vec(drops[3]["move"]);
    check(drops[1]["reason"] == "collecting a nearby power cube" && drops[1]["actions"].empty() &&
              drops[2]["reason"] == "opening an isolated power cube box" &&
              drops[2]["actions"] == J::array({"attack"}) &&
              drops[3]["reason"] == "seeking cover instead of contesting a cube" &&
              !cover.blocked({960, 540}, sheltered) && cover.blocked({1310, 540}, sheltered, true) &&
              drops[4]["reason"] != "collecting a nearby power cube",
          "choose cube, isolated crate and cover according to exposure");
    std::cout << "Knockout and Showdown choices OK\n";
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
