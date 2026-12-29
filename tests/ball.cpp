#include "core.hpp"

namespace {
const V me(960, 540);
void ballHud() {
    for (auto height : {720, 900, 1080}) {
        cv::Mat sample(180, 320, CV_8UC3, cv::Scalar(68, 97, 80));
        const auto glow = cv::Scalar(14, 176, 248);
        const auto observe = [&] {
            cv::Mat full;
            cv::resize(sample, full, {height * 16 / 9, height}, 0, 0, cv::INTER_NEAREST);
            Scene s;
            readBallHud(full, s);
            return s;
        };
        sample.colRange(0, 5).setTo(glow);
        sample.colRange(315, 320).setTo(glow);
        check(!observe().carryingBall, "blue edges require a game mode");
        sample({21, 5, 19, 9}).setTo(cv::Scalar(16, 52, 141));
        sample({275, 4, 17, 9}).setTo(cv::Scalar(158, 33, 22));
        sample({102, 139, 116, 5}).setTo(cv::Scalar(17, 68, 199));
        auto confirmed = observe();
        check(confirmed.ballGame && confirmed.carryingBall && confirmed.ownGoal &&
                  len(*confirmed.ownGoal - V(960, 846)) < 14,
              "possession and goal geometry");
        sample.colRange(315, 320).setTo(cv::Scalar(68, 97, 80));
        auto blink = observe();
        check(blink.ballGame && !blink.carryingBall && blink.ownGoal, "one edge is not possession");
        sample.colRange(315, 320).setTo(glow);
        sample.colRange(296, 306).setTo(glow);
        check(!observe().carryingBall, "uniform glow is not possession");
        sample.colRange(296, 306).setTo(cv::Scalar(68, 97, 80));
        sample({108, 64, 104, 6}).setTo(cv::Scalar(211, 32, 14));
        auto flare = observe();
        check(flare.carryingBall && !flare.enemyGoal, "red glow without posts is not a goal");
        sample({108, 70, 6, 14}).setTo(cv::Scalar(211, 32, 14));
        sample({206, 70, 6, 14}).setTo(cv::Scalar(211, 32, 14));
        check(observe().enemyGoal.has_value(), "two supporting posts and a matching bar");
    }
}
} // namespace

void ballContracts() {
    ballHud();
    const auto settingsData = settings("cfg");
    const auto swap = replay("tests/replays/goal_swap.json", settingsData);
    check(swap["metrics"]["ball_kicks"] == 0 && swap["frames"][3]["cancel_kick"] == true &&
              swap["frames"][7]["cancel_kick"] == true,
          "cancel a kick on loss of possession or shifted target");
    auto lane = load("tests/replays/goal_swap.json");
    lane["frames"][3]["carrying_ball"] = true;
    lane["frames"][3]["units"].push_back(J::array({"enemy", 980, 406}));
    check(replayTrace(lane, settingsData)["metrics"]["ball_kicks"] == 0, "cancel a newly intercepted lane");
    const auto &cfg = settingsData.at("native");
    const auto catalog = load("cfg/brawlers_info.json");
    const auto trace = replay("tests/replays/ball.json", settingsData);
    const auto &frames = trace.at("frames");
    check(frames[1]["reason"] == "passing to a teammate" && vec(frames[1]["aim"]).x > 40,
          "pass forward to a teammate without pressure");
    check(frames[2]["actions"].empty() && frames[3]["actions"].empty(), "do not double kick");
    check(frames[4]["actions"] == J::array({"kick_ball"}) && frames[5]["cancel_kick"] == true,
          "cancel pending kick after a goal correction");
    for (int i = 5; i <= 8; ++i)
        check(frames[i]["actions"].empty() && std::abs(vec(frames[i]["move"]).x) >= 300 &&
                  std::abs(vec(frames[i]["move"]).y) < 1,
              "remember the goal and go wide during a blink");
    int kicks = 0, cancelled = 0;
    const auto center = vec(settingsData.at("buttons").at("attack"));
    for (const auto &event : trace.at("touches")) {
        if (event["id"] != 2 || event["action"] != 1)
            continue;
        const auto offset = vec(event["pos"]) - center;
        if (event.value("kick", false)) {
            ++kicks;
            check(offset.y <= -20, "backward kick");
        } else {
            ++cancelled;
            check(len(offset) < 1, "goal correction must cancel at center");
        }
    }
    check(kicks == 2 && cancelled == 1 && trace.at("metrics")["ball_kicks"] == kicks &&
              trace.at("metrics")["ball_clearances"] == 1,
          "count only completed kicks and clearances");
    Scene s;
    s.units = {{"player", me}, {"teammate", {1100, 280}}};
    s.terrain = cv::Mat1b::zeros(360, 640);
    s.carryingBall = s.ballGame = true;
    const auto step = [&](Brain &brain, double t, const string &name = "colt") {
        return brain.decide(s, t, Script{"default_up.pyla"}, name, catalog.at(name), cfg);
    };
    Brain pass;
    s.units.push_back({"enemy", {1030, 410}});
    auto intercepted = step(pass, 1);
    check(intercepted.reason != "passing to a teammate" &&
              (intercepted.actions.empty() || std::abs(norm(intercepted.aim, 1).cross(V(70, -130))) > 60),
          "do not pass through an opponent");
    s.units.pop_back();
    s.terrain.rowRange(126, 128).setTo(int(Tile::wall));
    check(step(pass, 1.6).actions.empty(), "do not pass through a wall");
    s.ownGoal = V(960, 835);
    check(step(pass, 2.15).actions.empty(), "no clearance through a wall");
    s.terrain.setTo(0);
    s.ownGoal = V(960, 430);
    s.terrain.col(380).setTo(int(Tile::wall));
    auto wide = step(pass, 2.7);
    check(wide.actions.empty() && wide.move.x < -300 && !s.blocked(me, me + wide.move),
          "wide exit behind the line on the free side");
    s.terrain.col(260).setTo(int(Tile::wall));
    auto blocked = step(pass, 3.2);
    check(blocked.actions.empty() && len(blocked.move) < 1, "do not dribble through our own net");
    s.ownGoal = V(960, 530);
    check(s.headsToGoal(me, {0, -96}) && !s.headsToGoal(me, {96, 0}),
          "crossing the line is unsafe even if the endpoint is farther away");
    s.playerHealth = .3;
    step(pass, 3.3);
    s.ownGoal.reset();
    s.units[1] = {"enemy", {960, 770}};
    auto lostGoal = step(pass, 3.4);
    check(lostGoal.actions.empty() && len(lostGoal.move) < 1, "keep protecting the line through HUD loss");
    s.playerHealth.reset();
    s.terrain.setTo(0);
    s.ownGoal = V(1310, 940);
    s.units = {{"player", me}, {"ball", {940, 250}}, {"enemy", {945, 250}}};
    s.carryingBall = false;
    Brain defense;
    auto first = step(defense, 1, "elprimo");
    check(first.reason == "intercepting the ball carrier" && first.move.x > 0 && first.move.y < 0,
          "defend the line to our goal");
    s.units[1].p.x += 40;
    s.units[2].p.x += 40;
    auto lead = step(defense, 1.1, "elprimo");
    check(lead.reason == first.reason && lead.move.x > first.move.x + 40, "lead a moving carrier");
    s.units = {{"player", me}, {"enemy", {960, 770}}, {"ball", {970, 540}}};
    s.super = true;
    Brain pickup;
    check(step(pickup, 1).actions.empty(), "guard pickup");
    s.units.pop_back();
    s.ownGoal.reset();
    s.ballGame = false;
    check(step(pickup, 1.12).actions.empty(), "pickup guard during transient loss of all indicators");
    check(!step(pickup, 1.75).actions.empty(), "release the guard after losing possession");
    s.units = {{"player", me}};
    s.carryingBall = s.ballGame = true;
    s.enemyGoal = V(1025, 245);
    Brain scorer;
    check(step(scorer, 3).actions.empty(), "Wait for a second opposing goal observation");
    auto score = step(scorer, 3.05);
    check(score.reason == "shooting at the visible enemy goal" && score.aim.y < -75 && score.aim.x > 0,
          "Aim at a verified opposing goal with a clear lane");
    s.terrain.rowRange(115, 122).setTo(int(Tile::wall));
    Brain defender;
    step(defender, 4);
    check(step(defender, 4.1).actions.empty(), "Do not shoot at a goal through a wall");
    std::cout << "Ball: " << kicks << " completed kicks, " << cancelled << " neutral cancellation\n";
}
