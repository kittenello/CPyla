#include "core.hpp"
namespace {
struct Bar {
    string name;
    int filled;
    bool readable;
};
cv::Mat drawBar(const Bar &test) {
    cv::Mat rgb(900, 1600, CV_8UC3, cv::Scalar(68, 97, 80));
    auto fill = [&](int x, int y, int w, int h, cv::Scalar color) {
        if (w > 0)
            cv::rectangle(rgb, {x, y, w, h}, color, cv::FILLED);
    };
    const cv::Scalar self(15, 223, 56), ally(40, 211, 240), empty(51, 48, 98), ink(255, 255, 255),
        bright(192, 227, 26), critical(255, 17, 7), trail(220, 39, 62), cover(24, 16, 6);
    fill(751, 286, 98, 13, test.name == "ally" ? ally : self);
    if (test.name != "meter")
        for (int x : {784, 794, 804, 814})
            fill(x, 318, 5, 8, ink);
    fill(755, 327, 90, 12, empty);
    fill(755, 327, test.filled, 12, test.name == "critical" ? critical : bright);
    if (test.name == "damage" || test.name == "trail-only")
        fill(755 + test.filled, 327, 40, 12, trail);
    if (test.name == "critical-trail") {
        fill(755, 327, test.filled, 12, critical);
        fill(755 + test.filled, 327, 28, 12, trail);
    }
    if (test.name == "flash")
        fill(770, 316, 61, 11, ink);
    if (test.name == "flash-over-bar")
        fill(753, 324, 95, 16, ink);
    if (test.name == "partial")
        fill(765, 312, 11, 29, cover);
    if (test.name == "white-stripe")
        fill(801, 310, 10, 35, ink);
    if (test.name == "shield-only")
        fill(755, 327, 60, 12, ally);
    if (test.name == "shield")
        fill(790, 327, 23, 12, ally);
    if (test.name == "secondary") {
        fill(755, 344, 90, 9, empty);
        fill(755, 344, 18, 9, bright);
    }
    return rgb;
}
void repositoryFrame() {
    const auto frame = picture("docs/debug_view.png");
    for (auto size : {cv::Size(1280, 720), cv::Size(1600, 900), cv::Size(1920, 1080)}) {
        cv::Mat scaled;
        cv::resize(frame, scaled, size);
        Scene scene;
        readPlayerHud(scaled, {972, 552}, scene);
        std::cout << "debug_view " << size.height << " HP=" << scene.playerHealth.value_or(-1) << "\n";
        check(scene.playerHealth && *scene.playerHealth > .72,
              "recognize the green bar under the debug overlay");
        for (V p : {V(1217, 516), V(1202, 778), V(785, 194)}) {
            readPlayerHud(scaled, p, scene);
            check(!scene.playerHealth, "opponent or teammate labeled as player in debug_view");
        }
    }
}
} // namespace
void hudContracts() {
    const vector<Bar> bars = {
        {"low", 27, true},          {"healthy", 76, true},        {"critical", 19, true},
        {"damage", 27, true},       {"critical-trail", 18, true}, {"partial", 27, true},
        {"white-stripe", 69, true}, {"shield", 27, true},         {"secondary", 76, true},
        {"ally", 30, false},        {"meter", 27, false},         {"trail-only", 0, false},
        {"empty", 0, false},        {"flash", 27, false},         {"flash-over-bar", 27, false},
        {"shield-only", 0, false}};
    int correct = 0, tested = 0, falseLow = 0, missed = 0;
    for (auto &test : bars) {
        auto src = drawBar(test);
        for (auto size : {cv::Size(1280, 720), cv::Size(1600, 900), cv::Size(1920, 1080)}) {
            cv::Mat scaled;
            cv::resize(src, scaled, size);
            for (int noise : {0, 6}) {
                if (noise) {
                    std::mt19937 random(987);
                    for (int y = 0; y < scaled.rows; ++y) {
                        auto row = scaled.ptr<uchar>(y);
                        for (int x = 0; x < 3 * scaled.cols; ++x)
                            row[x] = uchar(
                                std::clamp(int(row[x]) + int(random() % (2 * noise + 1)) - noise, 0, 255));
                    }
                }
                Scene scene;
                readPlayerHud(scaled, {960, 540}, scene);
                auto hp = scene.playerHealth;
                ++tested;
                if (test.readable ? (hp && std::abs(*hp - test.filled / 90.) <= .06) : !hp) {
                    ++correct;
                    continue;
                }
                if (!test.readable && hp && *hp <= .42)
                    ++falseLow;
                if (test.readable && !hp)
                    ++missed;
                std::cout << test.name << " " << size.height << " noise=" << noise
                          << " got=" << hp.value_or(-1) << "\n";
            }
        }
    }
    repositoryFrame();
    std::cout << "HUD " << correct << "/" << tested << ", false low " << falseLow << ", missed " << missed
              << "\n";
    check(correct == tested, "HUD bar recognition");
    const auto cfg = settings("cfg");
    const auto healing = replay("tests/replays/healing.json", cfg);
    auto &frames = healing.at("frames");
    for (size_t n = 1; n < 6; n++)
        check(frames[n]["healing"] == true && frames[n]["actions"].empty(), "one frame ended healing");
    check(frames[6]["healing"] == false && frames[6]["actions"] == J::array({"attack"}),
          "confirmed recovery");
    check(frames[7]["healing"] == true && frames[10]["healing"] == false && vec(frames[10]["move"]).x > 80,
          "respawn must release healing and reapproach");
    const auto cover = replay("tests/replays/cover.json", cfg);
    const auto &positions = cover.at("frames");
    Scene arena;
    arena.terrain = cv::Mat1b::zeros(360, 640);
    cv::rectangle(arena.terrain, {353, 220}, {376, 293}, cv::Scalar(int(Tile::wall)), cv::FILLED);
    cv::rectangle(arena.terrain, {250, 93}, {433, 126}, cv::Scalar(int(Tile::water)), cv::FILLED);
    cv::rectangle(arena.terrain, {180, 136}, {245, 313}, cv::Scalar(int(Tile::gas)), cv::FILLED);
    const V from(960, 540);
    const auto goal = from + vec(positions[1]["move"]);
    check(!arena.blocked(from, goal) && arena.blocked({1300, 540}, goal, true),
          "seek reachable wall cover while healing");
    auto between = vec(positions[2]["move"]);
    check(between.y > 0 && std::abs(between.x) < 15, "follow a safe lane between two enemies and water");
    check(vec(positions[4]["move"]).x < 0 && positions[4]["target"] == 0 && positions[4]["actions"].empty(),
          "recent enemy in a bush may guide retreat, never an attack");
    const auto fighter = load("cfg/brawlers_info.json").at("shelly");
    const auto decide = [&](Scene s) {
        return Brain{}.decide(s, 1, Script{"default_up.pyla"}, "shelly", fighter, cfg.at("native"));
    };
    Scene wounded;
    wounded.units = {{"player", from}, {"enemy", {960, 260}}};
    wounded.terrain = cv::Mat1b::zeros(360, 640);
    wounded.playerHealth = .23;
    wounded.ballGame = wounded.carryingBall = true;
    wounded.ownGoal = V(960, 1060);
    auto d = decide(wounded);
    check(d.healing && d.move.y <= 1 && d.actions.empty(), "do not retreat to own goal while carrying");
    wounded.terrain.colRange(0, 325).setTo(int(Tile::gas));
    wounded.gas = {100, 0};
    d = decide(wounded);
    check(d.reason == "escaping poison gas" && d.move.x > 0 && d.actions.empty(),
          "exit gas while holding the ball and healing");
    wounded.ownGoal = V(960, 840);
    d = decide(wounded);
    check(d.actions == vector<string>{"kick_ball"} && d.aim.y < 0, "own goal emergency takes priority");
    wounded.terrain.setTo(int(Tile::water));
    d = decide(wounded);
    check(len(d.move) < 1, "fully blocked retreat stops");
    Scene nearCover;
    nearCover.playerHealth = .38;
    nearCover.terrain = cv::Mat1b::zeros(360, 640);
    nearCover.units = {{"player", from}, {"enemy", {1250, 540}}};
    cv::rectangle(nearCover.terrain, {356, 138}, {375, 221}, cv::Scalar(int(Tile::wall)), cv::FILLED);
    d = decide(nearCover);
    check(d.healing && d.move.x < -35 && d.actions.empty() &&
              nearCover.blocked(nearCover.units[1].p, from + d.move, true),
          "Keep moving away from a nearby enemy without breaking cover");
    nearCover.units[1].p.x += 230;
    d = decide(nearCover);
    check(d.healing && len(d.move) < 1, "Wait when already far from covered enemies");
    std::cout << "Healing: recovery confirmation, cover, bush memory, gas and ball priorities OK\n";
}
