#include "core.hpp"
int main() try {
    cv::setNumThreads(2);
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
    flow.process(screen, 6, data, cfg, true);
    screen.state = "victory";
    for (int i = 7; i < 13; i++)
        flow.process(screen, i, data, cfg, true);
    check(data["history"].size() == 1 && data["queue"][0]["wins"] == 1, "Duplicate result");
    flow = {};
    cfg["native"]["estimate_trophies"] = true;
    data = {{"queue", J::array({J{{"brawler", "shelly"}, {"type", "trophies"}, {"trophies", 995}, {"push_until", 1005}}})},
            {"history", J::array()}};
    screen.state = "match";
    flow.process(screen, 1, data, cfg, true);
    screen.state = "victory";
    flow.process(screen, 2, data, cfg, true);
    flow.process(screen, 3, data, cfg, true);
    check(data["queue"].empty() && data["history"][0]["trophy_after"] == 1005 &&
              data["history"][0]["trophy_delta"] == 10 && data["history"][0]["trophy_source"] == "estimated",
          "Estimated trophy goal");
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
    std::cout << "Contracts OK\n";
    return 0;
} catch (std::exception &e) {
    std::cerr << e.what();
    return 1;
}
