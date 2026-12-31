#include "core.hpp"
#include "spawn_health.hpp"
#include "brawltools.hpp"
void offlineTests();
int main(int argc, char **argv) try {
    cv::setNumThreads(2);
    if (argc == 2 && std::string_view(argv[1]) == "--offline") {
        offlineTests();
        return 0;
    }
    {
        const J catalog = {{"gene", {}}, {"8bit", {}}, {"larrylawrie", {}}};
        const auto data = J::parse(R"({"tag":"#2PP","data":{"name":"Player","brawlers":[
            {"name":"GENE","trophies":35,"highestTrophies":100,"power":8,"winStreak":0,"highestWinStreak":9},
            {"name":"8-BIT","trophies":0,"power":1,"winStreak":2},
            {"name":"LARRY & LAWRIE","trophies":200,"power":11},
            {"name":"UNKNOWN","trophies":300}]}})");
        auto stats = brawltools::profile(data, brawltools::tag("2pp"), catalog).at("stats");
        check(stats.size() == 3 && stats.at("8bit").at("trophies") == 0 &&
                  stats.at("gene").at("power_level") == 8 && !stats.at("larrylawrie").contains("win_streak"),
              "Map BrawlTools names and distinguish missing stats from zero");
        J queue = J::parse(R"([{"brawler":"gene","win_streak":5,"push_until":70,"wins":3},
                               {"brawler":"colt","trophies":99}])");
        brawltools::syncQueue(queue, stats);
        check(queue[0]["trophies"] == 35 && queue[0]["win_streak"] == 0 && queue[0]["wins"] == 3 &&
                  queue[0]["push_until"] == 70 && queue[1]["trophies"] == 99,
              "Sync current stats without changing targets, wins or unrelated brawlers");
        for (auto tag : {"#2PP/path", "#2PP?x", "#2PG", ""}) {
            bool rejected = false;
            try {
                brawltools::profile(data, brawltools::tag(tag), catalog);
            } catch (const runtime_error &) {
                rejected = true;
            }
            check(rejected, "Reject invalid and mismatched player tags");
        }
    }
    InputCalibration calibration;
    for (double t : {1., 2., 3.}) {
        calibration.observe(-1, t, true, true);
        calibration.observe(t + .02, t + .1, true, false);
        calibration.observe(t + .02, t + .15, true, false);
    }
    check(calibration.count == 3 && std::abs(calibration.milliseconds - 80) < .01,
          "drag response calibration");
    Scene warning;
    cv::Mat dangerImage = cv::Mat::zeros(540, 960, CV_8UC3);
    cv::circle(dangerImage, {420, 231}, 42, cv::Scalar(245, 10, 10), 5);
    cv::circle(dangerImage, {570, 279}, 11, cv::Scalar(245, 10, 10), 3);
    cv::circle(dangerImage, {570, 279}, 5, cv::Scalar(255, 215, 5), -1);
    readThreats(dangerImage, warning, {960, 540});
    check(warning.hazards.size() == 2, "mine and area telegraph");
    warning.hazards.clear();
    cv::circle(dangerImage, {420, 231}, 46, cv::Scalar(10, 150, 240), -1);
    cv::circle(dangerImage, {570, 279}, 15, cv::Scalar(245, 10, 10), -1);
    readThreats(dangerImage, warning, {960, 540});
    check(warning.hazards.empty(), "reject blue ring and solid decoration");
    Tracker tracker;
    Scene duel;
    duel.units = {{"player", {960, 540}}, {"enemy", {1200, 540}}};
    duel.units.back().appearance = "stu";
    duel.projectiles = {{{1130, 540}, {-1, 0}, ProjectileSide::enemy},
                        {{1140, 540}, {-1, 0}, ProjectileSide::enemy}};
    for (int frame = 0; frame <= 8; ++frame) {
        Scene next = duel;
        if (frame % 4)
            next.projectiles.clear();
        tracker.update(next, frame * .1, true);
        const auto &foe = next.units.back();
        check(foe.ammoEstimate == 2 - frame / 4, "volley and reload prediction");
        if (frame == 8)
            check(foe.reloading && foe.identity == "stu" && foe.reach == 490, "recognized enemy range");
    }
    duel.projectiles.clear();
    for (int i = 9; i <= 16; ++i) {
        Scene next = duel;
        tracker.update(next, i * .1, true);
        if (i == 16)
            check(next.units.back().ammoEstimate == 1, "one shot recovered");
    }
    GameRecovery gameRetry;
    check(!gameRetry.observe(0, false, false) && !gameRetry.observe(2, true, false), "transient pid miss");
    check(!gameRetry.observe(4, false, false) && gameRetry.observe(6, false, false), "confirmed crash");
    check(!gameRetry.observe(8, true, true) && gameRetry.observe(18, true, true), "startup grace");
    check(gameRetry.observe(42, true, true), "third attempt");
    bool exhausted = false;
    try {
        gameRetry.observe(91, true, true);
    } catch (const std::logic_error &) {
        exhausted = true;
    }
    check(exhausted, "bounded game restarts");
    gameRetry.healthy(92);
    gameRetry.healthy(153);
    check(!gameRetry.pending && !gameRetry.attempts, "stable game resets retry budget");
    cv::Mat health = cv::Mat::zeros(100, 100, CV_8UC3);
    const auto side = [&] {
        return spawn_health::read(health.ptr<std::uint8_t>(), health.step, health.cols, health.rows, .2, .2, .6, .6);
    };
    check(side() == spawn_health::Side::unknown, "An empty crop cannot decide a spawnable's side");
    cv::line(health, {30, 29}, {69, 29}, cv::Scalar(25, 200, 247), 2);
    check(side() == spawn_health::Side::teammate, "Cyan health bar confirms an allied spawnable");
    cv::line(health, {30, 29}, {69, 29}, cv::Scalar(239, 51, 79), 2);
    check(side() == spawn_health::Side::enemy, "Red health bar confirms an enemy spawnable");
    auto infos = load("cfg/brawlers_info.json");
    auto trace = load("tests/strategy.json");
    Brain brain;
    int passed = 0;
    for (auto &f : trace) {
        string filename = f["style"], name = f["brawler"];
        double t = f["t"];
        if (t == 10)
            brain = {};
        auto script = parseStyle(filename, read(fs::path("playstyles") / filename));
        Scene s;
        s.units = {{"player", {960, 540}}, {"teammate", {700, 540}}};
        s.super = s.gadget = s.hyper = true;
        if (!f["enemy"].is_null())
            s.units.push_back({"enemy", vec(f["enemy"])});
        auto d = brain.decide(s, t, script, name, infos.at(name), J::object());
        auto hold = f["persistent"]["time_since_holding_attack"];
        bool ok = len(d.move - vec(f["move"])) < .001 && J(d.actions) == f["actions"] &&
                  (hold.is_null() ? brain.hold < 0 : brain.hold == hold.get<double>());
        if (ok)
            passed++;
        else
            std::cerr << filename << " " << name << " " << t << ": " << d.json().dump() << '\n';
    }
    std::cout << passed << " / " << trace.size() << " strategy steps\n";
    check(passed == 60, "Strategy mismatch");
    check(!intercept({100, 0}, {800, 0}, 300, 0, 500), "Unreachable");
    check(!intercept({100, 0}, {0, 0}, 0, 0, 500), "Zero speed");
    check(intercept({100, 0}, {-500, 0}, 500, 0, 500)->x == 50, "Linear");
    for (Transform tr : vector<Transform>{
             {1920, 1080}, {1280, 720}, {2400, 1080, 240, 0}, {1080, 1920, 0, 0, 1}, {1200, 800, 0, 62}})
        check(len(tr.game(tr.screen({590, 345})) - V(590, 345)) < 1e-6, "Transform");
    Scene trap;
    trap.terrain = cv::Mat1b(360, 640, uchar(1));
    check(len(route(trap, {600, 300}, {50, 10})) == 0, "Enclosed");
    trap.terrain.setTo(4);
    check(!trap.blocked({60, 60}, {90, 90}, true) && trap.blocked({60, 60}, {90, 90}), "Water");
    Scene shore;
    shore.terrain = cv::Mat1b::zeros(360, 640);
    shore.terrain.rowRange(0, 172).setTo(4);
    const V atBank(960, 530);
    check(shore.blocked(atBank, atBank) && !shore.blocked(atBank, atBank, false, 0), "Shore fixture");
    const auto away = route(shore, atBank, {0, -100});
    check(away.y > 0 && !shore.blocked(atBank + away, atBank + away), "Retreat from water");
    const V beforeBank(960, 557);
    const auto around = route(shore, beforeBank, {0, -100});
    check(len(around) > 1 && !shore.blocked(beforeBank, beforeBank + around), "Slide along water");
    check(len(route(shore, {960, 490}, {0, 100})) == 0, "Avoid steering through water");
    Scene longWall;
    longWall.terrain = cv::Mat1b::zeros(360, 640);
    cv::rectangle(longWall.terrain, {333, 105}, {360, 287}, cv::Scalar(int(Tile::wall)), cv::FILLED);
    const V beforeWall(960, 540);
    const V aroundLongWall = route(longWall, beforeWall, {270, 0});
    check(aroundLongWall.y < -60 && !longWall.blocked(beforeWall, beforeWall + aroundLongWall),
          "Plan toward the nearer opening around a long wall");
    Scene poison;
    poison.terrain = cv::Mat1b::zeros(360, 640);
    poison.terrain.rowRange(0, 172).setTo(int(Tile::gas));
    poison.units = {{"player", {960, 480}}};
    poison.gas = {0, 100};
    const auto shelly = load("cfg/brawlers_info.json").at("shelly");
    const auto basic = Script{"default.pyla", {}, {}};
    Brain gasBrain;
    const auto escape = gasBrain.decide(poison, 0, basic, "shelly", shelly, J{{"pathfinding", true}});
    check(escape.move.y > 0 && escape.reason == "escaping poison gas", "Escape poison to clear ground");
    poison.terrain.rowRange(172, 360).setTo(int(Tile::water));
    const auto enclosed = gasBrain.decide(poison, .1, basic, "shelly", shelly, J{{"pathfinding", true}});
    check(len(enclosed.move) < 1, "Do not cross water to escape poison");
    Scene combat;
    combat.terrain = cv::Mat1b::zeros(360, 640);
    combat.units = {{"player", {960, 540}}, {"enemy", {1110, 540}}, {"enemy", {940, 830}}};
    cv::rectangle(combat.terrain, {341, 167}, {349, 192}, cv::Scalar(int(Tile::wall)), cv::FILLED);
    Brain combatBrain;
    const auto attack = combatBrain.decide(combat, 1, basic, "shelly", shelly, J::object());
    check(std::ranges::find(attack.actions, "attack") != attack.actions.end() &&
              attack.aim.dot(V(-20, 290)) > 27000,
          "Aim at the reachable enemy rather than the closer enemy behind a wall");
    combat.super = true;
    const auto aimedSuper = Brain{}.decide(combat, 1, basic, "colt", infos.at("colt"), J::object());
    check(std::ranges::find(aimedSuper.actions, "super") != aimedSuper.actions.end() &&
              aimedSuper.superAim.dot(V(-20, 290)) > 27000,
          "Aim a directional super at the selected clear target");
    combat.super = false;
    for (const int tint : {0, 175}) {
        const auto emptyAmmoBar = [](const cv::Mat &frame, V point) {
            Scene observed;
            readPlayerHud(frame, point, observed);
            return observed.ammoEmpty;
        };
        cv::Mat hud(900, 1600, CV_8UC3, cv::Scalar(68, 97, 80));
        cv::rectangle(hud, {755, 328, 90, 14}, cv::Scalar(72, 227, 53), cv::FILLED);
        const auto bar = [&](int x) {
            cv::rectangle(hud, {x, 346, 28, 10}, cv::Scalar(34 + tint, 41, 65), cv::FILLED);
            cv::rectangle(hud, {x, 346, 28, 4}, cv::Scalar(101 + tint, 106, 122), cv::FILLED);
        };
        bar(755);
        bar(785);
        check(!emptyAmmoBar(hud, {960, 540}), "Do not infer depletion from two slots");
        bar(815);
        cv::rectangle(hud, {755, 346, 17, 10}, cv::Scalar(111 + tint, 142, 182), cv::FILLED);
        for (auto size : {cv::Size(1600, 900), cv::Size(1280, 720), cv::Size(1920, 1080)}) {
            cv::Mat scaled;
            cv::resize(hud, scaled, size);
            check(emptyAmmoBar(scaled, {960, 540}), "Recognize the first slot reloading under the player");
            check(!emptyAmmoBar(scaled, {60, 60}), "Ignore distant bars near the screen edge");
        }
        cv::rectangle(hud, {755, 346, 28, 10}, cv::Scalar(235, 110, 30), cv::FILLED);
        check(!emptyAmmoBar(hud, {960, 540}), "One full slot still allows attacks");
    }
    Scene reload = combat;
    reload.ammoEmpty = true;
    reload.super = true;
    Brain marksman;
    const auto waiting = marksman.decide(reload, 1, basic, "colt", infos.at("colt"), J::object());
    check(waiting.waitedForAmmo && waiting.actions == vector<string>{"super"} && len(waiting.move) > 1,
          "Wait for ammo without blocking supers or movement");
    reload.ammoEmpty = reload.super = false;
    const auto ready = marksman.decide(reload, 1.03, basic, "colt", infos.at("colt"), J{{"shot_interval", .12}});
    check(ready.actions == vector<string>{"attack"}, "Fire immediately after reloading");
    combat.units.pop_back();
    const auto flank = combatBrain.decide(combat, 2, basic, "shelly", shelly, J{{"pathfinding", true}});
    check(flank.reason == "moving to clear the shot" &&
              !combat.blocked({960, 540}, V(960, 540) + flank.move) &&
              !combat.blocked(V(960, 540) + flank.move, {1110, 540}, true) &&
              std::ranges::find(flank.actions, "attack") == flank.actions.end(),
          "Move to a clear angle before firing");
    Scene aimScene;
    aimScene.units = {{"player", {960, 540}}, {"enemy", {1110, 540}}};
    Brain timedBrain;
    const J timedOptions{{"shot_interval", .12}};
    const auto firstShot = timedBrain.decide(aimScene, 1, basic, "shelly", shelly, timedOptions);
    check(firstShot.actions == vector<string>{"attack"}, "First shot is issued");
    timedBrain.suspend(1.04, true);
    check(timedBrain.target == firstShot.target, "Short interruption preserves the target");
    aimScene.units = {{"player", {960, 540}}, {"enemy", {1110, 540}}};
    check(timedBrain.decide(aimScene, 1.07, basic, "shelly", shelly, timedOptions).actions.empty(),
          "Short interruption cannot bypass the shot interval");
    aimScene.units = {{"player", {960, 540}}, {"enemy", {1110, 540}}};
    check(timedBrain.decide(aimScene, 1.15, basic, "shelly", shelly, timedOptions).actions == vector<string>{"attack"},
          "A fresh shot is allowed after the interval");
    timedBrain.suspend(2, true);
    check(timedBrain.target == 0 && timedBrain.tracks.last.empty(), "Long interruption clears the target");
    Brain latencyBrain;
    const J latencyOptions{{"predictive_aim", true}, {"camera_compensation", true}};
    Scene movingShooter;
    movingShooter.units = {{"player", {960, 520}}, {"enemy", {1110, 540}}};
    latencyBrain.decide(movingShooter, 1, basic, "shelly", shelly, latencyOptions);
    movingShooter.units = {{"player", {960, 540}}, {"enemy", {1110, 540}}};
    const auto delayed = latencyBrain.decide(movingShooter, 1.1, basic, "shelly", shelly, latencyOptions, {}, .2);
    check(delayed.aim.x > 0 && std::abs(delayed.aim.y / delayed.aim.x + 40. / 150) < .001,
          "Shooter movement changes the firing position before the shot only");
    Scene football;
    football.terrain = cv::Mat1b::zeros(360, 640);
    football.units = {{"player", {960, 540}}, {"ball", {1120, 540}}};
    Brain footballBrain;
    const auto approach = footballBrain.decide(football, 1, basic, "shelly", shelly, J{{"objectives", true}});
    check(approach.reason == "moving to the loose ball" && approach.move.x > 0, "Take an unclaimed safe ball");
    football.units.push_back({"teammate", {980, 530}});
    football.units.push_back({"teammate", {1120, 530}});
    const auto support = footballBrain.decide(football, 1.2, basic, "shelly", shelly, J{{"objectives", true}});
    check(support.reason == "supporting the teammate with the ball" && support.move.y < 0,
          "Support the teammate closest to the ball even if another teammate is closer to the player");
    football.units = {{"player", {960, 540}}, {"ball", {1008, 540}}};
    check(Brain{}.decide(football, 1, basic, "shelly", shelly, J{{"objectives", true}}).reason ==
              "moving to the loose ball",
          "Close the short gap to a loose ball");
    football.units = {{"player", {960, 540}}, {"ball", {1180, 540}}, {"enemy", {1170, 540}},
                      {"enemy", {960, 720}}};
    check(Brain{}.decide(football, 1, basic, "shelly", shelly, J{{"objectives", true}}).aim.x > 0,
          "Prioritize the enemy on the ball when both targets are within range");
    football.units = {{"player", {960, 540}}, {"enemy", {960, 735}}, {"ball", {960, 514}}};
    football.ballGame = true;
    football.super = true;
    check(Brain{}.decide(football, 1, basic, "colt", infos.at("colt"), J{{"objectives", true}}).actions.empty(),
          "Do not fire backwards in the pickup window at our goal");
    football.carryingBall = true;
    football.ownGoal = V(960, 775);
    Brain ballCarrier;
    const auto clearance = ballCarrier.decide(football, 1, basic, "colt", infos.at("colt"), J::object());
    check(clearance.actions == vector<string>{"kick_ball"} && clearance.aim.y < -70 &&
              clearance.reason == "clearing the ball away from goal",
          "Turn off combat targeting and aim the clearance away from our goal");
    football.carryingBall = false;
    check(ballCarrier.decide(football, 1.08, basic, "colt", infos.at("colt"), J::object()).actions.empty(),
          "Do not retry a kick on a transient ownership dropout");
    football.carryingBall = true;
    football.ownGoal = V(960, 430);
    const auto behindGoal = Brain{}.decide(football, 1, basic, "colt", infos.at("colt"), J::object());
    check(behindGoal.actions.empty() && std::abs(behindGoal.move.x) > 300,
          "Move wide instead of kicking into the goal from behind the net");
    football.ownGoal = V(960, 775);
    football.terrain.rowRange(0, 157).setTo(int(Tile::wall));
    const auto blockedBall = Brain{}.decide(football, 1, basic, "colt", infos.at("colt"), J::object());
    check(blockedBall.actions.empty(), "Keep possession when there is no safe forward kick");
    const J grounded{{"pathfinding", true}};
    const auto rush = Script{"universal_smart.pyla", {}, {}};
    cv::Mat healthHud(900, 1600, CV_8UC3, cv::Scalar(68, 97, 80));
    cv::rectangle(healthHud, {751, 286, 98, 13}, cv::Scalar(15, 223, 56), cv::FILLED);
    cv::rectangle(healthHud, {755, 327, 90, 12}, cv::Scalar(51, 48, 98), cv::FILLED);
    cv::rectangle(healthHud, {755, 327, 27, 12}, cv::Scalar(192, 227, 26), cv::FILLED);
    Scene wounded;
    readPlayerHud(healthHud, {960, 540}, wounded);
    check(!wounded.playerHealth, "A secondary ability meter without health digits cannot trigger retreat");
    for (int x : {784, 794, 804, 814})
        cv::rectangle(healthHud, {x, 318, 5, 8}, cv::Scalar(255, 255, 255), cv::FILLED);
    for (auto size : {cv::Size(1600, 900), cv::Size(1280, 720), cv::Size(1920, 1080)}) {
        cv::Mat scaled;
        cv::resize(healthHud, scaled, size);
        readPlayerHud(scaled, {960, 540}, wounded);
        check(wounded.playerHealth && std::abs(*wounded.playerHealth - .3) < .05, "Read player health by fill");
    }
    cv::rectangle(healthHud, {755, 327, 27, 12}, cv::Scalar(255, 17, 7), cv::FILLED);
    readPlayerHud(healthHud, {960, 540}, wounded);
    check(wounded.playerHealth && std::abs(*wounded.playerHealth - .3) < .05, "Read critical red health");
    cv::rectangle(healthHud, {751, 286, 98, 13}, cv::Scalar(40, 211, 240), cv::FILLED);
    readPlayerHud(healthHud, {960, 540}, wounded);
    check(!wounded.playerHealth, "Ignore a teammate health bar");
    wounded.terrain = cv::Mat1b::zeros(360, 640);
    wounded.units = {{"player", {960, 540}}, {"enemy", {1100, 540}}, {"power_cube", {1020, 520}}};
    wounded.playerHealth = .28;
    wounded.super = wounded.gadget = wounded.hyper = true;
    Brain patient;
    const auto heal = [&](double t) {
        return patient.decide(wounded, t, rush, "elprimo", infos.at("elprimo"), grounded);
    };
    const auto retreat = heal(1);
    check(retreat.healing && retreat.move.x < -50 && retreat.actions.empty(), "Low HP overrides close combat");
    wounded.terrain.colRange(0, 300).setTo(int(Tile::gas));
    const auto safeHealing = heal(1.05);
    check(safeHealing.healing && len(safeHealing.move) > 1 &&
              !wounded.blocked({960, 540}, V(960, 540) + safeHealing.move),
          "Never retreat into poison while healing");
    wounded.playerHealth = .55;
    check(heal(2).healing, "Wait beyond the first healing tick");
    wounded.playerHealth.reset();
    check(heal(2.2).healing && heal(4).healing && !heal(5.6).healing,
          "Tolerate short occlusion without waiting forever");
    wounded.playerHealth = .25;
    patient.hold = 6;
    check(heal(6.1).actions == vector<string>{"cancel_attack"} && patient.hold < 0,
          "Cancel charging before healing");
    wounded.playerHealth = .8;
    const auto recovered = heal(6.2);
    check(!recovered.healing && !recovered.actions.empty(), "Resume combat when healthy");
    wounded.playerHealth = .25;
    wounded.units.resize(1);
    const auto quiet = heal(7);
    check(quiet.healing && len(quiet.move) == 0 && quiet.actions.empty(), "Stay in cover while recovering");
    wounded.terrain.setTo(0);
    wounded.carryingBall = true;
    wounded.ownGoal = V(960, 745);
    check(heal(7.1).actions == vector<string>{"kick_ball"}, "Clear our own goal before healing");
    wounded.ownGoal.reset();
    wounded.units.push_back({"enemy", {960, 185}});
    const auto woundedCarrier = heal(7.6);
    check(woundedCarrier.healing && woundedCarrier.move.y > 0 && woundedCarrier.actions.empty(),
          "A wounded ball carrier must not dribble straight into the enemy");
    wounded.carryingBall = false;
    wounded.units.back().p = {1160, 540};
    cv::rectangle(wounded.terrain, {277, 174, 13, 12}, cv::Scalar(int(Tile::bush)), cv::FILLED);
    const auto openRetreat = heal(8);
    check(openRetreat.move.x < 0 && !wounded.nearTile(V(960, 540) + openRetreat.move, Tile::bush),
          "Prefer a clear retreat over unknown bushes");
    cv::rectangle(wounded.terrain, {380, 172, 14, 16}, cv::Scalar(int(Tile::bush)), cv::FILLED);
    heal(8.1);
    wounded.units.resize(1);
    check(heal(8.2).move.x < 0, "Keep retreating from an enemy who just disappeared into a bush");
    for (const auto &[name, info] : infos.items()) {
        Brain fighter;
        Scene duel;
        duel.units = {{"player", {960, 540}}, {"enemy", {1060, 540}}};
        duel.terrain = cv::Mat1b::zeros(360, 640);
        const auto step = [&](double time, double health) {
            duel.playerHealth = health;
            return fighter.decide(duel, time, rush, name, info, grounded);
        };
        for (const auto action : {step(.1, .3), step(1., .55), step(3., .69)})
            check(action.healing && action.actions.empty() && action.move.x < 0, name + " retreat while healing");
        const auto back = step(4., .83);
        check(!back.healing && (back.actions == vector<string>{"attack"} || back.actions == vector<string>{"down"}),
              name + " resume attack after healing");
    }
    Scene steering;
    steering.terrain = cv::Mat1b::zeros(360, 640);
    steering.units = {{"player", {960, 540}}, {"enemy", {1215, 540}}};
    Brain steeringBrain;
    const auto startStrafe = steeringBrain.decide(steering, 1.95, rush, "shelly", shelly, grounded);
    const auto sameStrafe = steeringBrain.decide(steering, 2.05, rush, "shelly", shelly, grounded);
    check(startStrafe.move.dot(sameStrafe.move) > 9000, "Do not reverse a clear strafe on a timer");
    steeringBrain = {};
    steering.units = {{"player", {960, 540}}};
    steeringBrain.decide(steering, 3, basic, "shelly", shelly, grounded);
    steering.units.push_back({"ball", {1120, 540}});
    const auto blended = steeringBrain.decide(steering, 3.05, basic, "shelly", shelly,
                                              J{{"pathfinding", true}, {"objectives", true}});
    check(blended.move.x > 0 && blended.move.y < 0, "Smooth a clear turn without delaying forward input");
    Scene ranged;
    ranged.terrain = cv::Mat1b::zeros(360, 640);
    ranged.units = {{"player", {960, 540}}, {"enemy", {1360, 540}}};
    const auto midRange = Brain{}.decide(ranged, 1, rush, "colt", infos.at("colt"), grounded);
    check(std::abs(midRange.move.x) < 1 && len(midRange.aim) > 1, "Shoot from a clear range without rushing closer");
    ranged.units.back().p = {1170, 540};
    check(Brain{}.decide(ranged, 1, rush, "colt", infos.at("colt"), grounded).move.x < -90,
          "Make room when a ranged brawler is too close");
    ranged.units.back().p = {1260, 540};
    check(Brain{}.decide(ranged, 1, rush, "elprimo", infos.at("elprimo"), grounded).move.x > 90,
          "Close the distance when a melee brawler is outside range");
    Scene frozen;
    frozen.terrain = cv::Mat1b::zeros(360, 640);
    frozen.units = {{"player", {960, 540}}};
    Brain recovery;
    const J recoverOptions{{"pathfinding", true}, {"camera_compensation", true}, {"unstuck", true}};
    recovery.decide(frozen, 1, basic, "shelly", shelly, recoverOptions);
    const auto alternate = recovery.decide(frozen, 3.5, basic, "shelly", shelly, recoverOptions);
    check(alternate.reason == "recovering from no movement" && std::abs(alternate.move.x) > 80,
          "Try another route after no progress even when the terrain model sees no wall");
    Scene dangerous;
    dangerous.terrain = cv::Mat1b::zeros(360, 640);
    dangerous.units = {{"player", {960, 540}}, {"enemy", {960, 190}}};
    Brain dodge;
    dangerous.projectiles = {{{960, 270}, {0, 1}}};
    check(dodge.decide(dangerous, 1, basic, "shelly", shelly, grounded).reason != "dodging incoming fire",
          "Do not dodge on a single ambiguous observation");
    dangerous.projectiles.front().point = {960, 330};
    dodge.decide(dangerous, 1.08, basic, "shelly", shelly, grounded);
    dangerous.projectiles.front().point = {960, 390};
    dangerous.terrain.colRange(334, 369).setTo(int(Tile::water));
    const auto evade = dodge.decide(dangerous, 1.16, basic, "shelly", shelly, grounded);
    check(evade.reason == "dodging incoming fire" && evade.move.x < -45 &&
              !dangerous.blocked({960, 540}, V(960, 540) + evade.move),
          "Dodge a confirmed incoming shot toward the clear side of a water obstacle");
    Brain outgoing;
    dangerous.projectiles.front().point.y = 445;
    outgoing.decide(dangerous, 1, basic, "shelly", shelly, grounded);
    dangerous.projectiles.front().point.y = 385;
    outgoing.decide(dangerous, 1.08, basic, "shelly", shelly, grounded);
    dangerous.projectiles.front().point.y = 325;
    check(outgoing.decide(dangerous, 1.16, basic, "shelly", shelly, grounded).reason != "dodging incoming fire",
          "Do not evade a projectile travelling away from the player");
    Brain friendlyProjectile;
    dangerous.units.back().kind = "teammate";
    for (int i = 0; i < 6; ++i) {
        dangerous.projectiles.front().point.y = 245. + 36 * i;
        check(friendlyProjectile.decide(dangerous, 1 + .06 * i, basic, "shelly", shelly, grounded).reason !=
                  "dodging incoming fire",
              "Do not evade a tracked projectile from a teammate");
    }
    for (const auto &[name, info] : infos.items()) {
        const auto range = info.at("attack_range").get<double>();
        if (range < 520 || info.at("ignore_walls_for_attacks").get<bool>() || info.at("safe_range") <= 0)
            continue;
        ranged.units.back().p = {960 + .80 * range, 540};
        const auto keep = Brain{}.decide(ranged, 1, rush, name, info, grounded);
        check(std::abs(keep.move.x) < 1 && len(keep.aim) > 1, "Use the catalog firing range for " + name);
    }
    Scene solo;
    solo.terrain = cv::Mat1b::zeros(360, 640);
    solo.units = {{"player", {960, 220}}};
    check(Brain{}.decide(solo, 1, basic, "shelly", shelly, J{{"pathfinding", true}}).move.y > 0,
          "Explore inwards near the top edge of the map");
    solo.units.push_back({"power_cube", {1110, 220}});
    check(Brain{}.decide(solo, 1, basic, "shelly", shelly, J{{"objectives", true}}).reason ==
              "collecting a nearby power cube",
          "Collect a nearby cube with a clear route");
    Controls c{fromToml("cfg/buttons_config.toml")};
    Decision d;
    d.move = {0, 100};
    d.actions = {"down"};
    int n = 0;
    auto send = [&](auto &e) {
        check(packet(e, {1280, 720}).size() == 32, "Touch layout");
        ++n;
    };
    c.apply(d, 1);
    c.flush(1, send);
    check(c.active.size() == 2, "Hold");
    c.apply(d, 1.1);
    c.flush(1.1, send);
    check(c.active.size() == 2 && n == 3, "Keep the joystick held without resending the same point");
    c.release(2);
    c.flush(2, send);
    check(c.active.empty() && n == 5, "Release");
    auto superPoint = vec(c.buttons.at("super"));
    Decision super;
    super.actions = {"super"};
    super.superAim = {0, -95};
    c.apply(super, 3);
    c.flush(3.015, send);
    check(c.active.at(3) == superPoint + super.superAim && n == 7, "Drag the super control before releasing");
    c.flush(3.04, send);
    check(c.active.empty() && n == 8, "Release the aimed super control");
    Decision kick;
    kick.actions = {"kick_ball"};
    kick.aim = {0, 95};
    c.apply(kick, 4);
    c.flush(4, send);
    check(c.active.empty() && n == 8, "Refuse a backwards kick at the device controls");
    kick.aim.y = -95;
    c.apply(kick, 4.1);
    c.flush(4.1, send);
    check(c.active.at(2) == vec(c.buttons.at("attack")) + kick.aim && n == 10,
          "Set the kick direction immediately and hold the drag through the game update");
    c.flush(4.17, send);
    check(c.active.empty() && n == 11, "Release the aimed kick");
    Decision charging;
    charging.actions = {"down"};
    charging.aim = {85, 0};
    c.apply(charging, 5);
    c.flush(5.02, send);
    Decision cancel;
    cancel.actions = {"cancel_attack"};
    c.apply(cancel, 5.03);
    c.flush(5.03, send);
    check(c.active.at(2) == vec(c.buttons.at("attack")), "Return held attack to the center for healing");
    c.flush(5.06, send);
    check(c.active.empty() && c.pending.empty(), "Finish cancelling a charged attack");
    bool refused = false;
    try {
        parseStyle("test.pyla", "{\"name\":\"example\"}\nimport os");
    } catch (...) {
        refused = true;
    }
    check(refused, "Unsafe script");
    check(parseStyle("test.pyla", "{\"name\":\"example\"}\nmovement = (0, 100)\nattack()").commands.size() ==
              2,
          "Import");
    cv::Mat prev(180, 320, CV_8UC1), next;
    cv::randu(prev, 0, 255);
    cv::Mat shift = (cv::Mat_<double>(2, 3) << 1, 0, 4, 0, 1, -2);
    cv::warpAffine(prev, next, shift, prev.size());
    check(len(estimateCamera(prev, next, {}) - V(24, -12)) < .5, "Camera translation");
    prev.setTo(0);
    check(len(estimateCamera(prev, prev, {})) == 0, "Blank camera");
    Tracker trk;
    int movingId = 0;
    for (int j = 0; j < 5; j++) {
        Scene s;
        s.units = {{"enemy", {500. + j * 22, 300.}}, {"enemy", {600. - j * 22, 300.}}};
        if (j % 2)
            std::reverse(s.units.begin(), s.units.end());
        trk.update(s, j * .05, true);
        auto &u = s.units[j % 2];
        if (!j)
            movingId = u.id;
        check(u.id == movingId, "Crossing tracks");
    }
    auto cfg = settings("cfg");
    Flow flow;
    J data = {{"queue", J::array({J{{"brawler", "shelly"}, {"type", "wins"}, {"push_until", 2}}})},
              {"history", J::array()}};
    Scene screen;
    for (int i = 0; i < 5; i++)
        check(flow.process(screen, i, data, cfg, true).actions.empty(), "Unknown menu input");
    screen.state = "match";
    screen.battleHud = false;
    for (double t : {5.1, 5.2, 5.3})
        check(flow.process(screen, t, data, cfg, true).reason == "release" && !flow.inMatch,
              "Repeated player detections without battle controls cannot start input");
    screen.battleHud = true;
    check(flow.process(screen, 6, data, cfg, true).reason == "release" && !flow.inMatch,
          "Single gameplay frame cannot start input");
    flow.process(screen, 6.1, data, cfg, true);
    check(flow.inMatch, "Two gameplay frames confirm match");
    screen.battleHud = false;
    check(flow.process(screen, 6.15, data, cfg, true).reason == "release" && flow.state != "match",
          "Spectating without battle controls releases input");
    screen.battleHud = true;
    check(flow.process(screen, 6.16, data, cfg, true).reason.empty() && flow.state == "match",
          "Fresh battle controls resume a recently confirmed match");
    screen.state = "brawl_pass_house";
    check(flow.process(screen, 6.2, data, cfg, true).reason == "release" && flow.state != "match",
          "Pass screen immediately releases input");
    screen.state = "match";
    check(flow.process(screen, 6.9, data, cfg, true).reason == "release",
          "A match needs two new frames after a long interruption");
    screen.state = "showdown_exit";
    flow.process(screen, 7.0, data, cfg, true);
    check(flow.process(screen, 7.1, data, cfg, true).actions.empty(),
          "A brief HUD dropout cannot trigger the Showdown exit button");
    check(flow.process(screen, 7.45, data, cfg, true).actions == vector<string>{"exit_showdown"},
          "The confirmed spectating screen can lead to the Showdown result");
    screen.state = "victory";
    for (int i = 7; i < 13; i++)
        flow.process(screen, i, data, cfg, true);
    check(data["history"].size() == 1 && data["queue"][0]["wins"] == 1, "Duplicate result");
    flow = {};
    screen.state = "match";
    flow.process(screen, 1, data, cfg, true);
    flow.process(screen, 1.1, data, cfg, true);
    screen.state = "showdown_result";
    flow.process(screen, 3, data, cfg, true);
    check(flow.process(screen, 3.1, data, cfg, true).actions == vector<string>{"proceed"} &&
              data["history"].back()["result"] == "unconfirmed" && data["queue"][0]["wins"] == 1,
          "Leave a Showdown result when its exact placement is unavailable");
    screen.state = "unknown";
    flow.process(screen, 4, data, cfg, true);
    flow.process(screen, 4.1, data, cfg, true);
    screen.state = "showdown_result";
    flow.process(screen, 5, data, cfg, true);
    check(flow.process(screen, 5.1, data, cfg, true).actions.empty(),
          "Do not repeat a result click during the lobby transition");
    check(flow.process(screen, 7.5, data, cfg, true).actions == vector<string>{"proceed"} &&
              data["history"].size() == 2,
          "Retry the results button after a transient screen dropout without duplicating history");
    flow = {};
    flow.process(screen, 1, data, cfg, true);
    check(flow.process(screen, 2, data, cfg, true).actions == vector<string>{"proceed"} &&
              data["history"].size() == 2,
          "Recover from a result already present at session startup without recording another match");
    flow = {};
    cfg["native"]["estimate_trophies"] = true;
    data = {
        {"queue",
         J::array({J{{"brawler", "shelly"}, {"type", "wins"}, {"trophies", 995}, {"push_until", 1}}})},
        {"history", J::array()}};
    screen.state = "match";
    flow.process(screen, 1, data, cfg, true);
    flow.process(screen, 1.1, data, cfg, true);
    screen.state = "victory";
    flow.process(screen, 2, data, cfg, true);
    flow.process(screen, 3, data, cfg, true);
    check(data["queue"].empty() && data["history"][0]["trophy_after"] == 1005 &&
              data["history"][0]["trophy_delta"] == 10 && data["history"][0]["trophy_source"] == "estimated",
          "Estimated trophy history for a win goal");
    check(flow.process(screen, 7.25, data, cfg, true).actions == vector<string>{"proceed"},
          "Retry the results button after the final queued goal");
    screen.state = "trophies_screen";
    flow.process(screen, 8, data, cfg, true);
    check(flow.process(screen, 9, data, cfg, true).actions == vector<string>{"proceed"},
          "Leave the trophy screen after the final queued goal");
    flow = {};
    data = {{"queue", J::array({J{{"brawler", "gene"}, {"type", "trophies"}, {"trophies", 35},
                                  {"push_until", 30}, {"automatically_pick", true}}})},
            {"history", J::array()}};
    auto frame = [&](string state, double time, int trophies = -1) {
        screen.state = state;
        screen.lobbyTrophies = trophies;
        return flow.process(screen, time, data, cfg, true);
    };
    frame("lobby_menu", 1, 900);
    check(frame("lobby_menu", 2, 900).actions == vector<string>{"brawlers_menu"} &&
              data["queue"][0]["trophies"] == 35, "Ignore previous brawler trophies");
    flow.pick = 4;
    frame("lobby_menu", 3, 900);
    frame("lobby_menu", 8, 35);
    frame("lobby_menu", 9, 35);
    check(frame("lobby_menu", 10).actions.empty() && !data["queue"].empty(),
          "Unreadable count resets the confirmation before Play");
    frame("lobby_menu", 11, 25);
    frame("lobby_menu", 11.3, 25);
    check(frame("lobby_menu", 11.6, 25).actions == vector<string>{"proceed"} &&
              data["queue"][0]["trophies"] == 25, "Replace stale starting trophies");
    cfg["bot"]["play_again_on_win"] = true;
    frame("match", 15);
    frame("match", 16);
    frame("victory", 20);
    check(frame("victory", 21).actions == vector<string>{"proceed"} && !data["queue"].empty() &&
              data["queue"][0]["trophies"] == 25, "Do not stop or replay on estimated trophies");
    frame("lobby_menu", 26);
    frame("lobby_menu", 27, 24);
    frame("lobby_menu", 27.3, 24);
    frame("lobby_menu", 27.6, 24);
    check(data["history"].back()["trophy_delta"] == -1 && data["queue"][0]["trophies"] == 24,
          "Record observed decreases");
    frame("match", 30);
    frame("match", 31);
    frame("showdown_result", 35);
    frame("showdown_result", 36);
    frame("lobby_menu", 41);
    frame("lobby_menu", 42, 35);
    frame("lobby_menu", 42.3, 35);
    auto stopped = frame("lobby_menu", 42.6, 35);
    check(flow.trophyGoal && data["queue"].empty() && !stopped.menuTap && stopped.actions.empty() &&
              data["history"].back()["trophy_source"] == "lobby" &&
              data["history"].back()["trophy_delta"] == 11, "Stop after Showdown without a placement");
    flow = {};
    data["queue"] = J::array({J{{"brawler", "gene"}, {"type", "trophies"}, {"trophies", 0},
                                {"push_until", 35}}, J{{"brawler", "colt"}, {"automatically_pick", true}}});
    frame("lobby_menu", 1);
    frame("lobby_menu", 2, 35);
    frame("lobby_menu", 2.3, 35);
    check(frame("lobby_menu", 2.6, 35).actions.empty() && data["queue"].size() == 1 &&
              frame("lobby_menu", 3, 35).actions == vector<string>{"brawlers_menu"},
          "Skip a completed trophy goal before playing and select the next brawler");
    cfg["bot"]["play_again_on_win"] = false;
    for (bool late : {false, true}) {
        flow = {};
        data["queue"] = J::array({J{{"brawler", "tara"}, {"type", "wins"}, {"push_until", 1},
                                    {"win_streak", 8}, {"trophies", 103}}});
        const auto previous = data["history"].size();
        frame("match", 1);
        frame("match", 1.1);
        if (late) {
            frame("showdown_result", 4);
            frame("showdown_result", 4.1);
        }
        frame("1st", 4.3);
        if (late)
            check(!data["queue"].empty(), "A single late rank frame cannot complete a win goal");
        frame("1st", 4.4);
        frame("1st", 4.5);
        const auto &row = data["history"].back();
        check(data["history"].size() == previous + 1 && data["queue"].empty() &&
                  row["result"] == "victory" && row["place"] == 1 && row["win_streak"] == 9 &&
                  row["streak_bonus"] == 8,
              "Credit a confirmed first place exactly once without a readable flame");
    }
    flow = {};
    data["queue"] = J::array({J{{"brawler", "juju"}, {"type", "trophies"}, {"trophies", 0},
                                {"push_until", 36}, {"win_streak", 0}}});
    screen.winStreak = 2;
    for (double time : {1., 1.1, 1.4, 1.7})
        frame("lobby_menu", time, 27);
    check(data["queue"][0]["win_streak"] == 2, "Read the flame starting with the second victory");
    frame("match", 4);
    frame("match", 5);
    screen.resultPanel = true;
    screen.resultTrophies = 35;
    screen.streakBonus = 2;
    frame("showdown_result", 6);
    check(frame("showdown_result", 6.1).actions.empty(), "Wait for reward animations");
    screen.winStreak = 3;
    screen.resultTrophies = 37;
    for (double time : {6.3, 6.6, 6.9, 7.2})
        frame("showdown_result", time);
    check(data["queue"][0]["win_streak"] == 3 && data["queue"][0]["trophies"] == 37 &&
              data["history"].back()["trophy_delta"] == 10 && data["history"].back()["streak_bonus"] == 2 &&
              data["history"].back()["streak_source"] == "result", "Read the total once including bonus");
    screen = {};
    screen.winStreak = 3;
    for (double time : {8., 8.1, 8.4, 8.7})
        frame("lobby_menu", time, 37);
    check(flow.trophyGoal && data["queue"].empty(), "Confirm the result in lobby before advancing");
    for (bool readable : {true, false}) {
        flow = {};
        data["queue"] = J::array({J{{"brawler", "tara"}, {"type", "trophies"}, {"trophies", 123},
                                    {"push_until", 124}, {"win_streak", 9}}});
        screen = {};
        screen.winStreak = 9;
        for (double time : {1., 1.1, 1.4, 1.7})
            frame("lobby_menu", time, 123);
        frame("match", 4);
        frame("match", 5);
        screen.resultPanel = true;
        screen.winStreak = -1;
        for (double time : {10., 10.1, 12.2, 16.3})
            check(frame("1st", time).actions.empty(), "Wait for a late Showdown meter");
        screen.resultTrophies = 123;
        screen.winStreak = 10;
        for (double time : {16.9, 17.2, 17.5})
            check(frame("1st", time).actions.empty() && flow.inMatch, "Ignore the pre-win total");
        if (readable) {
            screen.resultTrophies = 136;
            frame("1st", 17.8);
            screen.resultTrophies = 144;
            for (double time : {18.5, 18.8, 19.1})
                frame("1st", time);
            const auto &row = data["history"].back();
            check(!flow.inMatch && row["trophy_delta"] == 21 && row["trophy_source"] == "result" &&
                      row["win_streak"] == 10 && row["streak_bonus"] == 9,
                  "Read the final Showdown total after the bonus animation");
        } else {
            check(frame("1st", 20.2).actions == vector<string>{"proceed"} &&
                      data["history"].back()["trophy_after"].is_null(),
                  "Leave a stuck meter without recording the starting total");
        }
    }
    screen = {};
    for (int initial : {1, 5}) {
        flow = {};
        data["queue"] = J::array({J{{"brawler", "gene"}, {"win_streak", initial}}});
        screen.winStreak = Scene::belowTwo;
        for (double time : {1., 1.1, 1.4, 1.7})
            frame("lobby_menu", time, 35);
        check(initial == 1 ? data["queue"][0]["win_streak"] == 1
                           : data["queue"][0].value("win_streak_below_two", false),
              "A missing flame means zero or one, not a confirmed loss");
    }
    for (int next : {1, 2, 4, 10, 11, 12, 99}) {
        flow = {};
        screen = {};
        data["queue"] = J::array({J{{"brawler", "gene"}, {"trophies", 35}, {"win_streak", next - 1}}});
        frame("match", 1);
        frame("match", 1.1);
        frame("victory", 4);
        frame("victory", 4.1);
        check(data["queue"][0]["trophies"] == 45 + std::min(next - 1, 10), "Streak bonus cap");
    }
    flow = {};
    data["queue"] = J::array({J{{"brawler", "elprimo"}, {"automatically_pick", true}}});
    double t = 10;
    auto transition = [&](string state) {
        screen.state = state;
        flow.process(screen, t, data, cfg, true);
        return flow.process(screen, t += 2, data, cfg, true).actions;
    };
    check(transition("lobby_menu") == vector<string>{"brawlers_menu"}, "Open roster");
    check(transition("brawler_menu_search") == vector<string>{"brawler_search"}, "Open search");
    check(transition("brawler_menu_heart").empty(), "Wait until the search field opens");
    check(transition("brawler_search_input") == vector<string>{"text:El Primo"}, "Display name");
    check(transition("brawler_menu_search").empty(), "Wait until the search returns a result");
    check(transition("brawler_search_results") == vector<string>{"first_brawler_icon"}, "Pick search result");
    check(transition("brawler_search_empty").empty(), "do not tap on an empty search");
    check(transition("brawler_search_results") == vector<string>{"first_brawler_icon"}, "retry missed card tap");
    check(transition("brawler_search_results").empty(), "limit card retries");
    check(transition("powerpoint") == vector<string>{"select_brawler"}, "Confirm brawler");
    transition("lobby_menu");
    check(flow.picked == "elprimo", "Return to lobby after selection");
    flow = {};
    screen.state = "close_popup";
    screen.menuPoint = V(1834, 176);
    check(!flow.process(screen, 1, data, cfg, true).menuTap, "Transient popup cannot trigger input");
    check(flow.process(screen, 2, data, cfg, true).menuTap == screen.menuPoint, "Tap the detected popup close control");
    check(!flow.process(screen, 4, data, cfg, false).menuTap, "Disabled menu control cannot close a popup");
    flow = {};
    screen.state = "brawler_menu_search";
    flow.process(screen, 8, data, cfg, true);
    check(flow.process(screen, 9, data, cfg, true).actions == vector<string>{"brawler_search"},
          "Resume selection when the roster is already open");
    flow = {};
    data["queue"][0]["automatically_pick"] = false;
    screen.state = "lobby_menu";
    screen.menuPoint = V(1670, 956);
    check(!flow.process(screen, 10, data, cfg, true).menuTap, "Lobby requires confirmation before starting");
    check(flow.process(screen, 11, data, cfg, true).menuTap == screen.menuPoint, "Start at the detected play button");
    std::cout << "Contracts OK\n";
    return 0;
} catch (std::exception &e) {
    std::cerr << e.what();
    return 1;
}
