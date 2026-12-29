#include "core.hpp"
#include "spawn_health.hpp"
int main() try {
    cv::setNumThreads(2);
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
    combat.units.pop_back();
    const auto flank = combatBrain.decide(combat, 2, basic, "shelly", shelly, J{{"pathfinding", true}});
    check(flank.reason == "moving to clear the shot" &&
              !combat.blocked({960, 540}, V(960, 540) + flank.move) &&
              !combat.blocked(V(960, 540) + flank.move, {1110, 540}, true) &&
              std::ranges::find(flank.actions, "attack") == flank.actions.end(),
          "Move to a clear angle before firing");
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
    c.release(2);
    c.flush(2, send);
    check(c.active.empty() && n == 5, "Release");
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
    screen.state = "brawl_pass_house";
    check(flow.process(screen, 6.2, data, cfg, true).reason == "release" && flow.state != "match",
          "Pass screen immediately releases input");
    screen.state = "victory";
    for (int i = 7; i < 13; i++)
        flow.process(screen, i, data, cfg, true);
    check(data["history"].size() == 1 && data["queue"][0]["wins"] == 1, "Duplicate result");
    flow = {};
    cfg["native"]["estimate_trophies"] = true;
    data = {
        {"queue",
         J::array({J{{"brawler", "shelly"}, {"type", "trophies"}, {"trophies", 995}, {"push_until", 1005}}})},
        {"history", J::array()}};
    screen.state = "match";
    flow.process(screen, 1, data, cfg, true);
    flow.process(screen, 1.1, data, cfg, true);
    screen.state = "victory";
    flow.process(screen, 2, data, cfg, true);
    flow.process(screen, 3, data, cfg, true);
    check(data["queue"].empty() && data["history"][0]["trophy_after"] == 1005 &&
              data["history"][0]["trophy_delta"] == 10 && data["history"][0]["trophy_source"] == "estimated",
          "Estimated trophy goal");
    check(flow.process(screen, 5, data, cfg, true).actions == vector<string>{"proceed"},
          "Retry the results button after the final queued goal");
    screen.state = "trophies_screen";
    flow.process(screen, 6, data, cfg, true);
    check(flow.process(screen, 7, data, cfg, true).actions == vector<string>{"proceed"},
          "Leave the trophy screen after the final queued goal");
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
    check(transition("brawler_menu_heart") == vector<string>{"text:El Primo"}, "Display name");
    check(transition("brawler_menu_search") == vector<string>{"first_brawler_icon"}, "Pick search result");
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
