#include "core.hpp"
#include <psapi.h>
J settings(fs::path cfg) {
    J out = J::object();
    for (auto [section, name] : std::map<string, string>{{"general", "general_config"},
                                                         {"bot", "bot_config"},
                                                         {"debug", "debug_settings"},
                                                         {"webhook", "webhook_config"},
                                                         {"timers", "time_tresholds"},
                                                         {"native", "cpyla"},
                                                         {"buttons", "buttons_config"},
                                                         {"lobby", "lobby_config"}}) {
        auto p = cfg / (name + ".toml");
        if (!fs::exists(p))
            p = fs::path("cfg") / (name + ".toml");
        out[section] = fromToml(p);
    }
    auto &b = out["bot"];
    auto again = b.value("play_again_on_win", J(false));
    b["play_again_on_win"] = again == "yes" || again == true;
    out["general"]["usage_stats"] = false;
    out["native"]["hold_extra"] = b.value("seconds_to_hold_attack_after_reaching_max", 1.5);
    out["native"]["stuck_delay"] = b.value("unstuck_movement_delay", 2.4);
    out["native"]["escape_time"] = b.value("unstuck_movement_hold_time", 1.4);
    out["native"]["shot_interval"] = .12;
    out["native"]["super_interval"] = .34;
    if (!out["native"].contains("confirm_recovery"))
        out["native"]["confirm_recovery"] = true;
    auto &w = out["webhook"];
    w.erase("discord_bot_token");
    w.erase("discord_guild_id");
    w["webhook_enabled"] = false;
    w["telegram_enabled"] = false;
    return out;
}
static std::optional<int> estimateTrophies(int before, int streak, const string &result, int multiplier) {
    if (multiplier < 1 || multiplier > 10 || before < 0 || before > 10000000)
        return {};
    static constexpr std::pair<int, int> wins[] = {{1999, 10}, {2499, 8}, {2799, 6},
                                                   {2999, 4},  {3099, 2}, {INT_MAX, 1}};
    static constexpr std::pair<int, int> losses[] = {{49, 0},   {299, 1},  {599, 2},   {799, 3},
                                                     {999, 4},  {1099, 5}, {1199, 6},  {1299, 7},
                                                     {1499, 8}, {1799, 9}, {3999, 10}, {INT_MAX, 15}};
    int delta = 0;
    if (result == "victory") {
        auto [limit, gain] = *std::ranges::find_if(wins, [before](auto row) { return before <= row.first; });
        delta = gain * multiplier + (before < 2000 ? std::clamp(streak - 1, 0, 10) : 0);
    } else if (result == "defeat") {
        auto [limit, loss] =
            *std::ranges::find_if(losses, [before](auto row) { return before <= row.first; });
        delta = -loss;
    } else if (result != "draw")
        return {};
    int floor = before >= 2000 ? 2000 : before >= 1000 ? 1000 : 0;
    return std::clamp(before + delta, floor, 10000000);
}

Decision Flow::process(const Scene &s, double t, J &data, const J &cfg, bool allowMenu) {
    Decision d;
    d.reason = "release";
    d.input = InputIntent::release;
    const string observed = s.state == "match" && !s.battleHud ? "unknown" : s.state;
    if (candidate != observed) {
        candidate = observed;
        count = 0;
    }
    if (count < 2)
        ++count;
    const bool resumesBattle = observed == "match" && inMatch && lastBattle >= 0 && t >= lastBattle &&
                               t - lastBattle <= .6;
    if (count < 2 && !resumesBattle) {
        state = "unknown";
        return d;
    }
    state = observed;
    auto &queue = data.at("queue");
    auto tap = [&](string key) {
        if (allowMenu && t - lastClick >= 1.25) {
            if (((state == "lobby_menu" && key == "proceed") || key == "clear_brawler_search") && s.menuPoint)
                d.menuTap = s.menuPoint;
            else
                d.actions = {key};
            d.reason = state;
            d.input = InputIntent::apply;
            lastClick = t;
            return true;
        }
        return false;
    };
    const bool resultScreen = state == "victory" || state == "defeat" || state == "draw" || state == "1st" ||
                              state == "2nd" || state == "3rd" || state == "3rd_alt" || state == "4th" ||
                              state == "showdown_result";
    if (state == "lobby_menu" || state == "match")
        resultAction.clear();
    if (resultScreen && !inMatch) {
        if (t - lastClick < 4)
            return d;
        if (state == lastResult && !resultAction.empty())
            tap(resultAction);
        else if (lastResult.empty() && !queue.empty())
            tap("proceed");
        return d;
    }
    if (!lastResult.empty() && (state == "star_drop" || state == "daily_wins" || state == "trophies_screen")) {
        tap(state == "daily_wins" ? "middle" : "proceed");
        return d;
    }
    if (queue.empty())
        return d;
    auto &item = queue.at(0);
    string name = item.at("brawler");
    if (name != selecting) {
        selecting = name;
        pick = selectionAttempts = 0;
    }
    if (state == "match") {
        lastBattle = t;
        if (!inMatch) {
            matchStart = t;
            inMatch = true;
            lastResult.clear();
        }
        return {};
    }
    if (resultScreen) {
        if (inMatch) {
            inMatch = false;
            lastResult = state;
            string result =
                state == "victory" || state == "defeat" || state == "draw" ? state : "unconfirmed";
            if (result == "victory") {
                item["wins"] = item.value("wins", 0) + 1;
                item["win_streak"] = item.value("win_streak", 0) + 1;
            } else if (result == "defeat")
                item["win_streak"] = 0;
            J before = nullptr, after = nullptr, delta = nullptr;
            if (cfg["native"].value("estimate_trophies", false) && item.contains("trophies")) {
                int old = item.at("trophies").get<int>();
                auto next = estimateTrophies(old, item.value("win_streak", 0), result,
                                             cfg["general"].value("trophies_multiplier", 1));
                if (next) {
                    before = old;
                    after = *next;
                    delta = *next - old;
                    item["trophies"] = *next;
                }
            }
            auto &history = data["history"];
            history.push_back({{"brawler", name},
                               {"result", result},
                               {"screen", state},
                               {"win_streak", item.value("win_streak", 0)},
                               {"date_time", dateTime()},
                               {"trophy_before", before},
                               {"trophy_after", after},
                               {"trophy_delta", delta},
                               {"trophy_source", after.is_null() ? "unknown" : "estimated"},
                               {"playstyle_name", cfg["bot"]["current_playstyle"]},
                               {"duration_s", t - matchStart}});
            if (history.size() > 5000)
                history.erase(history.begin());
            auto type = item.value("type", "wins");
            bool completed =
                item.value("push_until", 0) > 0 && item.value(type, 0) >= item.value("push_until", 0);
            bool again = cfg["bot"].value("play_again_on_win", false) && result == "victory" && !completed;
            if (completed) {
                queue.erase(queue.begin());
                picked.clear();
                pick = 0;
                if (!queue.empty() && !queue.front().value("automatically_pick", false))
                    restUntil = t + 10;
            }
            auto pause = cfg["native"].value("break_seconds", 0);
            if (pause > 0) {
                restUntil = std::max(restUntil, t + pause);
                again = false;
            }
            resultAction = again ? "play_again" : "proceed";
            tap(resultAction);
        }
        return d;
    }
    if (state == "lobby_menu") {
        inMatch = false;
        if (t < restUntil)
            return d;
        if (item.value("automatically_pick", false) && picked != name) {
            if (pick == 4) {
                picked = name;
                pick = 0;
                selectionAttempts = 0;
                lastClick = t;
            } else {
                if (pick && t - lastClick > 8)
                    pick = 0;
                if (selectionAttempts >= 3)
                    d.reason = "Brawler selection timed out. Select manually or restart the session.";
                else if (pick == 0 && tap("brawlers_menu")) {
                    ++selectionAttempts;
                    pick = 1;
                }
            }
        } else if (t - lastClick > 4)
            tap("proceed");
    } else if (state.starts_with("brawler_") &&
               item.value("automatically_pick", false) && picked != name) {
        if (pick == 0 && selectionAttempts < 3) {
            ++selectionAttempts;
            pick = 1;
        }
        const bool filtered = state == "brawler_search_results" || state == "brawler_search_empty";
        const bool roster = state == "brawler_menu_search" || state == "brawler_menu_heart";
        if (pick == 2 && state == "brawler_search_input") {
            static const auto brawlers = load("cfg/brawlers_info.json");
            auto search = brawlers.value(name, J::object()).value("actual_name", name);
            if (tap("text:" + search))
                pick = 3;
        } else if (pick == 3 && state == "brawler_search_results" && tap("first_brawler_icon"))
            pick = 5;
        else if (pick == 1 && filtered && s.menuPoint)
            tap("clear_brawler_search");
        else if (pick == 1 && state == "brawler_search_input")
            pick = 2;
        else if (pick == 1 && roster && tap("brawler_search"))
            pick = 2;
        else if (pick > 1 && t - lastClick > 7 && (roster || filtered || state == "brawler_search_input")) {
            pick = 0;
            if (selectionAttempts >= 3)
                d.reason = "Brawler selection timed out. Select manually or restart the session.";
        }
    } else if (state == "powerpoint" && pick == 5) {
        if (tap("select_brawler"))
            pick = 4;
    } else if (!inMatch && (state == "close_popup" || state == "go_back_arrow" || state == "brawl_pass_house") &&
               s.menuPoint && allowMenu && t - lastClick >= 1.25 && (!pick || t - lastClick > 8)) {
        pick = 0;
        d.menuTap = s.menuPoint;
        d.input = InputIntent::apply;
        d.reason = "returning to lobby from " + state;
        lastClick = t;
    } else if (state == "friend_menu_icon")
        tap("exit_friend_menu");
    else if (state == "showdown_exit" && inMatch && lastBattle >= 0 && t - lastBattle >= 1.25 &&
             cfg["debug"].value("press_showdown_exit", true))
        tap("exit_showdown");
    return d;
}
void Flow::interrupt(Brain &brain, const Scene &scene, double t, Decision &d) const {
    const bool lostPlayer = inMatch && scene.battleHud && !scene.get("player") &&
                            (scene.state == "match" || scene.state == "unknown");
    const bool recentlySeen = brain.lastActive >= 0 && t >= brain.lastActive && t - brain.lastActive <= .15;
    brain.suspend(t, lostPlayer || (inMatch && state == "unknown"));
    if (lostPlayer && recentlySeen) {
        d.input = InputIntent::bridge;
        d.reason = "brief player occlusion";
    } else if (d.actions.empty() && !d.menuTap) {
        d.input = InputIntent::release;
        d.reason = "release";
    }
}
J benchmark(const J &cfg, int loops) {
    auto rgb = picture("docs/debug_view.png");
    auto copy = cfg;
    copy["bot"]["entity_detection_confidence"] = .5;
    auto start = now();
    Vision v(copy);
    auto first = v.run(rgb, 0, false);
    double cold = (now() - start) * 1000;
    J counts = J::object();
    for (auto &u : first.units)
        counts[u.kind] = counts.value(u.kind, 0) + 1;
    for (int k = 0; k < 10; ++k)
        v.run(rgb, k, false);
    J runs = J::array();
    std::map<string, vector<double>> stages;
    for (int r = 0; r < 3; r++) {
        vector<double> samples;
        for (int k = 0; k < loops; k++) {
            double a = now();
            auto s = v.run(rgb, k, false);
            samples.push_back((now() - a) * 1000);
            for (auto &[key, ms] : s.timing.items())
                stages[key].push_back(ms.get<double>());
        }
        std::sort(samples.begin(), samples.end());
        J q = J::array();
        for (int p : {50, 95, 99})
            q.push_back(samples[std::max(0, int(samples.size() * p / 100) - 1)]);
        runs.push_back(q);
    }
    J times = J::object();
    for (auto &[k, vv] : stages) {
        std::sort(vv.begin(), vv.end());
        times[k] = vv[vv.size() / 2];
    }
    PROCESS_MEMORY_COUNTERS pm{};
    GetProcessMemoryInfo(GetCurrentProcess(), &pm, sizeof(pm));
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    return {{"source", "docs/debug_view.png"},
            {"provider", v.providers},
            {"cold_ms", cold},
            {"counts", counts},
            {"loops", loops},
            {"runs", runs},
            {"median_ms", times},
            {"handles", handles},
            {"peak_mib", pm.PeakWorkingSetSize / 1048576.},
            {"rss_mib", pm.WorkingSetSize / 1048576.}};
}
J selfTest(const J &cfg) {
    Vision v(cfg);
    auto s = v.run(picture("docs/debug_view.png"), 0);
    J counts = J::object();
    for (auto &u : s.units)
        counts[u.kind] = counts.value(u.kind, 0) + 1;
    check(s.state == "match" && s.battleHud && s.get("player") && s.get("enemy"),
          "Reference recognition failed");
    cv::Mat menu;
    cv::resize(picture("docs/debug_view.png"), menu, {1920, 1080});
    const auto pass = picture("images/states/brawl_pass_house.png");
    const auto roi = cfg["lobby"]["template_matching"]["brawl_pass_house"];
    pass.copyTo(menu(cv::Rect(roi[0], roi[1], pass.cols, pass.rows)));
    const auto blockedMenu = v.run(menu, 1);
    check(blockedMenu.state == "brawl_pass_house" && !blockedMenu.get("player"),
          "Brawl Pass template must gate gameplay inference");
    cv::Mat charged;
    cv::resize(picture("docs/debug_view.png"), charged, {1920, 1080});
    cv::circle(charged, vec(cfg["buttons"]["super"]), 38, cv::Scalar(255, 195, 0), cv::FILLED);
    check(!v.run(charged, 2).super && v.run(charged, 2.1).super && !v.run(menu, 2.2).super,
          "Super must require consecutive observations of its own button");
    auto trace = replay("tests/match.json", cfg);
    check(trace.at("history").size() == 1 && !trace["touches"].empty(), "Replay failed");
    return {{"ok", true},
            {"models", v.providers},
            {"detections", counts},
            {"timing_ms", s.timing},
            {"replay_actions", trace["touches"].size()},
            {"decode", decodeTest("tests/720.h264p", false)}};
}
