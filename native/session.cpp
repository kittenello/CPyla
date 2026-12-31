#include "core.hpp"
#include "duplicates.hpp"
#include "brawltools.hpp"
#include "battle_clip.hpp"
#include <winhttp.h>
#include <set>
namespace {
J error(int status, string code, string msg) {
    return {{"_status", status}, {"ok", false}, {"code", code}, {"message", msg}};
}
J exposed(J cfg) {
    auto &w = cfg["webhook"];
    w.erase("discord_bot_token");
    w.erase("discord_guild_id");
    for (string key : {"webhook_url", "telegram_token"}) {
        bool has = !w.value(key, "").empty();
        w["_secret_status"][key] = {
            {"configured", has}, {"masked", has ? "********" : ""}, {"length", has ? 8 : 0}};
        w[key] = "";
    }
    return cfg;
}
J normalize(J item, const J &catalog) {
    check(item.is_object(), "Expected queue item");
    string name = item.at("brawler");
    check(catalog.contains(name) && leaf(name), "Unknown brawler");
    string type = item.value("type", "trophies");
    check(type == "wins" || type == "trophies", "Unknown target type");
    item["type"] = type;
    for (string key : {"push_until", "trophies", "wins", "win_streak"}) {
        int value = 0;
        if (item.contains(key)) {
            if (item[key].is_string()) {
                auto val = item[key].get<string>();
                if (!val.empty())
                    value = std::stoi(val);
            } else {
                check(item[key].is_number_integer(), "Expected integer: " + key);
                value = item[key].get<int>();
            }
        }
        check(value >= 0 && value <= 10000000, "Invalid " + key);
        item[key] = value;
    }
    if (item.contains("win_streak_below_two") &&
        (item["win_streak_below_two"] != true || item.at("win_streak") != 0))
        item.erase("win_streak_below_two");
    item["automatically_pick"] = item.value("automatically_pick", true);
    for (auto key : {"discord_bot_token", "telegram_token", "webhook_url", "token"})
        item.erase(key);
    return item;
}
J normalizeQueue(J a, const J &catalog) {
    if (a.is_object() && a.contains("items"))
        a = a.at("items").get<J>();
    check(a.is_array() && a.size() <= 500, "Invalid queue");
    J result = J::array();
    std::set<string> names;
    for (auto &x : a) {
        auto v = normalize(x, catalog);
        check(names.insert(v["brawler"]).second, "Duplicate brawler");
        result.push_back(v);
    }
    return result;
}
J queueView(J q) {
    for (auto &x : q) {
        bool wins = x["type"] == "wins";
        x["current_value"] = x.at(wins ? "wins" : "trophies");
        x["target_label"] = wins ? "Target Wins" : "Target Trophies";
        x["current_label"] = wins ? "Current Wins" : "Current Trophies";
        x["icon_url"] = "/api/assets/brawlers/" + x["brawler"].get<string>();
    }
    return q;
}
J importHistory(fs::path p, int &bad) {
    J result = J::array();
    std::istringstream input(read(p));
    string line;
    std::getline(input, line);
    check(line.find("date_time,brawler_name,result,current_trophies,trophy_delta,new_winstreak") !=
              string::npos,
          "Invalid match_history.csv columns");
    while (std::getline(input, line)) {
        vector<string> fields;
        bool quoted = false;
        string value;
        for (size_t j = 0; j < line.size(); j++) {
            char c = line[j];
            if (c == '"') {
                if (quoted && j + 1 < line.size() && line[j + 1] == '"') {
                    value += '"';
                    j++;
                } else
                    quoted = !quoted;
            } else if (c == ',' && !quoted) {
                fields.push_back(value);
                value.clear();
            } else if (c != '\r')
                value += c;
        }
        fields.push_back(value);
        if (line.empty() || line.find_first_not_of(",\r") == string::npos)
            continue;
        if (quoted || fields.size() < 8 || !leaf(fields[1]) || fields[0].size() < 10) {
            bad++;
            continue;
        }
        try {
            int delta = fields[4].empty() ? 0 : std::stoi(fields[4]);
            int streak = fields[5].empty() ? 0 : std::stoi(fields[5]);
            J after = nullptr;
            if (!fields[3].empty())
                after = std::stoll(fields[3]) + delta;
            result.push_back({{"date_time", fields[0]},
                              {"brawler", fields[1]},
                              {"result", fields[2]},
                              {"trophy_after", after},
                              {"trophy_delta", delta},
                              {"win_streak", streak},
                              {"playstyle_name", fields[7]}});
        } catch (...) {
            bad++;
        }
    }
    check(result.size() <= 5000, "History exceeds 5000 rows");
    return result;
}
J historyView(const J &list, J since, const J &q) {
    string begin = q.value("start_date", ""), end = q.value("end_date", "");
    for (auto &d : {begin, end})
        if (!d.empty()) {
            std::istringstream in(d);
            std::tm tm{};
            in >> std::get_time(&tm, "%Y-%m-%d");
            check(!in.fail() && d.size() == 10 &&
                      std::chrono::year_month_day(std::chrono::year(tm.tm_year + 1900),
                                                  std::chrono::month(tm.tm_mon + 1),
                                                  std::chrono::day(tm.tm_mday))
                          .ok(),
                  "Expected YYYY-MM-DD");
        }
    check(end.empty() || begin <= end, "Invalid date range");
    J groups = J::object(), items = J::array();
    int n = 0, w = 0, l = 0, sw = 0, sl = 0;
    for (auto row : list) {
        string date = row.at("date_time"), b = row.at("brawler"), result = row.at("result");
        auto day = date.substr(0, 10);
        if (day < begin || (!end.empty() && day > end))
            continue;
        if (!since.is_null() && row.value("session", 0.) == since.get<double>()) {
            sw += result == "victory";
            sl += result == "defeat";
        }
        auto &g = groups[b];
        if (g.is_null())
            g = {{"brawler", b},
                 {"icon_url", "/api/assets/brawlers/" + b},
                 {"wins", 0},
                 {"losses", 0},
                 {"total_matches", 0},
                 {"best_win_streak", 0},
                 {"trophy_delta", 0},
                 {"trophy_points", J::array()},
                 {"recent_matches", J::array()},
                 {"playstyles", J::array()},
                 {"current_trophies", nullptr},
                 {"peak_trophies", nullptr},
                 {"lowest_trophies", nullptr},
                 {"latest_power_level", nullptr},
                 {"best_trophy_delta", 0},
                 {"worst_trophy_delta", 0}};
        if (result == "victory" || result == "defeat") {
            n++;
            w += result == "victory";
            l += result == "defeat";
            auto k = result == "victory" ? "wins" : "losses";
            g[k] = g.value(k, 0) + 1;
            g["total_matches"] = g.value("total_matches", 0) + 1;
        }
        g["last_played"] = g["last_played_sort"] = date;
        g["best_win_streak"] = std::max(g.value("best_win_streak", 0), row.value("win_streak", 0));
        row["date_sort"] = date;
        row["playstyle_gamemodes"] = J::array();
        row["power_level"] = nullptr;
        if (!row.contains("trophy_before"))
            row["trophy_before"] = nullptr;
        auto &recent = g["recent_matches"];
        recent.insert(recent.begin(), row);
        if (recent.size() > 8)
            recent.erase(recent.end() - 1);
        if (row["trophy_after"].is_number()) {
            g["current_trophies"] = row["trophy_after"];
            g["trophy_points"].push_back({{"value", row["trophy_after"]}, {"date_time", date}});
            if (row["trophy_delta"].is_number_integer())
                g["trophy_delta"] = g.value("trophy_delta", 0) + row.at("trophy_delta").get<int>();
        }
    }
    auto rate = [](int k, int total) { return total ? std::round(1000. * k / total) / 10 : 0.; };
    for (auto &g : groups) {
        g["win_rate"] = rate(g["wins"], g["total_matches"]);
        g["loss_rate"] = rate(g["losses"], g["total_matches"]);
        items.push_back(g);
    }
    return {{"summary",
             {{"wins", w},
              {"losses", l},
              {"total_matches", n},
              {"tracked_brawlers", items.size()},
              {"win_rate", rate(w, n)},
              {"loss_rate", rate(l, n)}}},
            {"items", items},
            {"date_filter",
             {{"start_date", begin.empty() ? J(nullptr) : J(begin)},
              {"end_date", end.empty() ? J(nullptr) : J(end)},
              {"inclusive", true}}},
            {"session_summary",
             {{"started_at", since},
              {"active", !since.is_null()},
              {"wins", sw},
              {"losses", sl},
              {"total_matches", sw + sl},
              {"win_rate", rate(sw, sw + sl)},
              {"trophy_delta", 0}}}};
}
struct Internet {
    HINTERNET h;
    ~Internet() {
        if (h)
            WinHttpCloseHandle(h);
    }
};

J fetchPlayer(const string &tag, const J &catalog) {
    auto unavailable = [] { return error(502, "BRAWLTOOLS", "BrawlTools is unavailable. Try again later."); };
    Internet client{WinHttpOpen(L"CPyla/1", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0)};
    if (!client.h || !WinHttpSetTimeouts(client.h, 1500, 2000, 1500, 3500))
        return unavailable();
    Internet conn{WinHttpConnect(client.h, L"api.brawltools.net", INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!conn.h)
        return unavailable();
    const auto path = path8("/players/" + tag.substr(1));
    Internet req{WinHttpOpenRequest(conn.h, L"GET", path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE)};
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    DWORD status = 0, size = sizeof status;
    if (!req.h || !WinHttpSetOption(req.h, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof disable) ||
        !WinHttpSendRequest(req.h, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(req.h, nullptr) ||
        !WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status,
                             &size, nullptr))
        return unavailable();
    if (status == 429)
        return error(429, "RATE_LIMIT", "BrawlTools request limit reached. Try again later.");
    if (status == 400 || status == 404 || status == 422)
        return error(404, "PLAYER_NOT_FOUND", "Player not found. Check your Brawl Stars tag.");
    if (status != 200)
        return unavailable();
    string bytes;
    char buffer[16384];
    DWORD read = 0;
    do {
        if (!WinHttpReadData(req.h, buffer, sizeof buffer, &read) || bytes.size() + read > 2 * 1024 * 1024)
            return unavailable();
        bytes.append(buffer, read);
    } while (read);
    try {
        return brawltools::profile(J::parse(bytes), tag, catalog);
    } catch (const std::exception &) {
        return error(502, "INVALID_PROFILE", "BrawlTools returned incomplete player data.");
    }
}

void sortQueue(J &queue, const string &order) {
    if (order != "in_order")
        std::stable_sort(queue.begin(), queue.end(), [&](const J &a, const J &b) {
            return order == "lowest_to_highest" ? a["trophies"] < b["trophies"] : a["trophies"] > b["trophies"];
        });
}

void notify(J w, string msg) {
    auto send = [&](const wchar_t *host, string path, J body) {
        Internet client{WinHttpOpen(L"CPyla/1", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0)};
        if (!client.h)
            return;
        WinHttpSetTimeouts(client.h, 2000, 2000, 2500, 2500);
        Internet conn{WinHttpConnect(client.h, host, 443, 0)};
        if (!conn.h)
            return;
        Internet req{WinHttpOpenRequest(conn.h, L"POST", path8(path).c_str(), nullptr, nullptr, nullptr,
                                        WINHTTP_FLAG_SECURE)};
        if (!req.h)
            return;
        DWORD disable = WINHTTP_DISABLE_REDIRECTS;
        WinHttpSetOption(req.h, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof disable);
        auto bytes = body.dump();
        if (WinHttpSendRequest(req.h, L"Content-Type: application/json\r\n", -1, bytes.data(),
                               DWORD(bytes.size()), DWORD(bytes.size()), 0))
            WinHttpReceiveResponse(req.h, nullptr);
    };
    auto tok = w.value("telegram_token", ""), url = w.value("webhook_url", "");
    if (w.value("telegram_enabled", false) && std::regex_match(tok, std::regex("[0-9]+:[A-Za-z0-9_-]+")) &&
        !w.value("telegram_chat_id", "").empty())
        send(L"api.telegram.org", "/bot" + tok + "/sendMessage",
             {{"chat_id", w["telegram_chat_id"]}, {"text", msg}});
    if (w.value("webhook_enabled", false) && url.starts_with("https://discord.com/api/webhooks/"))
        send(L"discord.com", url.substr(19),
             {{"content", msg}, {"allowed_mentions", {{"parse", J::array()}}}});
}
struct Session {
    string serial;
    fs::path dir;
    J config, data, logs = J::array(), stat = J::object(), catalog;
    std::mutex mx;
    std::jthread worker;
    std::atomic<uint64_t> gen = 0;
    std::atomic<bool> paused = false, running = false;
    J started = nullptr;
    J player = J::object();
    double playerFetched = -1;
    string lastError;
    std::jthread notifier;
    std::atomic<bool> notifying = false;
    void log(string s) {
        logs.push_back(dateTime() + " " + s.substr(0, 550));
        if (logs.size() > 300)
            logs.erase(logs.begin());
    }
    fs::path file() const { return dir / "profile.json"; }
    void save() {
        auto snapshot = data;
        snapshot["schema"] = 1;
        snapshot["settings"] = config;
        snapshot["catalog"] = catalog;
        if (fs::exists(file()))
            fs::copy_file(file(), dir / "profile.bak", fs::copy_options::overwrite_existing);
        writeFile(file(), snapshot.dump(1));
    }
    Session(string id, fs::path base, const J &defaults)
        : serial(id), dir(local() / "profiles" / hexId(id)), config(defaults) {
        catalog = load(fs::exists(base / "brawlers_info.json") ? base / "brawlers_info.json"
                                                               : fs::path("cfg/brawlers_info.json"));
        data = {{"queue", J::array()}, {"history", J::array()}};
        if (fs::exists(file())) {
            try {
                auto saved = load(file());
                check(saved.value("schema", 0) == 1 && saved.at("history").is_array(), "Bad profile");
                config.merge_patch(saved.at("settings"));
                if (config["native"].erase("confirmed"))
                    config["native"]["menu"] = defaults.at("native").at("menu");
                catalog = saved.at("catalog");
                data["queue"] = normalizeQueue(saved.at("queue"), catalog);
                data["history"] = saved.at("history");
            } catch (...) {
                fs::copy_file(file(), dir / ("invalid-" + token() + ".json"));
                throw runtime_error("Profile damaged. Original retained. Restore profile.bak in " + utf(dir));
            }
        } else if (id == "default" && fs::exists(base.parent_path() / "latest_brawler_data.json") &&
                   config["general"].value("auto_load_queue_on_startup", true))
            data["queue"] = normalizeQueue(load(base.parent_path() / "latest_brawler_data.json"), catalog);
    }
    ~Session() {
        stop();
        if (notifier.joinable())
            notifier.join();
    }
    J status() {
        auto q = stat;
        q["state"] = running ? (paused ? "paused" : "running") : lastError.empty() ? "idle" : "error";
        q["is_running"] = running.load();
        q["session_started_at"] = started;
        q["last_error"] = lastError;
        q["device"] = serial;
        q["brawler"] = data["queue"].empty() ? J(nullptr) : data["queue"][0]["brawler"];
        q["strategy"] = config["bot"]["current_playstyle"];
        q["remaining"] = data["queue"].size();
        q["generation"] = gen.load();
        if (q.contains("received"))
            q["age_ms"] = (now() - q["received"].get<double>()) * 1000;
        return q;
    }
    void stop() {
        worker.request_stop();
        gen++;
        if (worker.joinable())
            worker.join();
        running = false;
        paused = false;
    }
    void start() {
        if (running) {
            if (paused.exchange(false)) {
                gen++;
                log("Resumed");
            }
            return;
        }
        check(serial != "default" && safeSerial(serial), "Select an ADB serial first");
        string style = config.at("bot").at("current_playstyle");
        check(leaf(style), "Invalid playstyle");
        auto script = parseStyle(style, read(fs::path("playstyles") / path8(style)));
        if (worker.joinable())
            worker.join();
        lastError.clear();
        stat = J::object();
        started = epoch();
        running = true;
        paused = false;
        auto cfg = config;
        log("Starting " + serial);
        cfg["native"]["stuck_delay"] = cfg["bot"]["unstuck_movement_delay"];
        cfg["native"]["escape_time"] = cfg["bot"]["unstuck_movement_hold_time"];
        worker = std::jthread([this, cfg, script](std::stop_token stop) mutable {
            string reason = "stopped";
            try {
                Vision v(cfg);
                auto &native = cfg.at("native");
                native["max_age_ms"] = inputAgeLimitMs(native, v.providers);
                {
                    lock_guard lock(mx);
                    stat["models"] = v.providers;
                    stat["provider_selection"] = v.selection;
                    stat["effective_max_age_ms"] = native.at("max_age_ms");
                }
                Brain brain;
                Flow flow;
                GameRecovery recovery;
                BattleClip clip;
                bool recording = native.value("training_clips", false);
                auto reviseClip = [&] {
                    if (!recording || data["history"].empty())
                        return;
                    try {
                        clip.revise(data["history"].back());
                    } catch (const std::exception &e) {
                        recording = false;
                        log(string("Training capture stopped: ") + e.what());
                    }
                };
                InputCalibration calibration;
                const double configuredDelay = native.value("latency_ms", 65.);
                bool unchanged = false;
                const auto package = cfg["general"].value("brawl_stars_package", "com.supercell.brawlstars");
                uint64_t prev = 0;
                bool fallbackReported = false;
                double start = now(), lastChange = start, missing = start, queueCompletedAt = -1;
                cv::Mat last, background;
                RecentBattleFrame recent;
                uint64_t repeats = 0;
                Device device{serial, gen};
                auto report = [&](const J &patch) {
                    lock_guard lock(mx);
                    stat.update(patch);
                    if (patch.contains("connection_error"))
                        log(patch["connection_error"]);
                };
                auto finish = [&](string why) -> Decision {
                    reason = why;
                    throw std::logic_error("session complete");
                };
                auto recover = [&](const Scene *scene) {
                    const double frozen = cfg["timers"].value("frozen_screen_restart", 60.);
                    const double unknown = cfg["timers"].value("no_detections_restart", 300.);
                    const double tick = now();
                    const bool blank =
                        !scene || scene->state == "unknown" || (scene->state == "match" && !scene->battleHud);
                    if (!blank)
                        missing = tick;
                    const bool stalled = (frozen > 0 && tick - lastChange > frozen) ||
                                         (unknown > 0 && tick - missing > unknown);
                    if (blank || stalled) {
                        if (stalled || tick - missing > 2)
                            recovery.stableSince = -1;
                        if (tick >= recovery.probeAt && !paused && !stop.stop_requested() && gen == prev) {
                            recovery.probeAt = tick + 2;
                            try {
                                const bool alive = gameRunning(serial, package);
                                if (gen != prev || paused || stop.stop_requested())
                                    return true;
                                if (!alive)
                                    recovery.stableSince = -1;
                                if (recovery.observe(tick, alive, stalled)) {
                                    {
                                        lock_guard lock(mx);
                                        if (data["queue"].empty())
                                            finish("queue complete");
                                        if (gen != prev || paused || stop.stop_requested())
                                            return true;
                                        log(string(alive ? "Game stalled, restarting "
                                                         : "Game exited, opening ") +
                                            package + " attempt " + std::to_string(recovery.attempts));
                                        stat["game_restarts"] = stat.value("game_restarts", 0) + 1;
                                    }
                                    brain = {};
                                    background.release();
                                    flow.count = flow.pick = flow.selectionAttempts = 0;
                                    flow.cups = flow.streak = {};
                                    flow.resultSince = -1;
                                    flow.picked.clear();
                                    flow.candidate.clear();
                                    flow.lastBattle = -1;
                                    lastChange = missing = tick;
                                    openGame(serial, package, alive);
                                }
                            } catch (const runtime_error &e) {
                                lock_guard lock(mx);
                                log(string("Game recovery: ") + e.what());
                            }
                            return true;
                        }
                        if (recovery.pending || stalled)
                            return true;
                    } else {
                        if (recovery.pending) {
                            lock_guard lock(mx);
                            log("Game returned to " + scene->state);
                        }
                        recovery.healthy(tick);
                    }
                    return false;
                };
                double lastFrame = now();
                device.run(
                    stop, cfg,
                    [&](Frame &f, uint64_t) {
                        Decision release;
                        release.reason = "release";
                        release.input = InputIntent::release;
                        if (f.generation != prev) {
                            brain = {};
                            flow.count = 0;
                            flow.candidate.clear();
                            calibration = {};
                            native["latency_ms"] = configuredDelay;
                            recovery.misses = 0;
                            recovery.stableSince = -1;
                            prev = f.generation;
                            lastChange = missing = now();
                            recent = {};
                            last.release();
                            background.release();
                        }
                        if (paused || stop.stop_requested())
                            return release;
                        auto limit = cfg["general"].value("run_for_minutes", 0);
                        if (limit > 0 && now() - start > limit * 60.)
                            return finish("time limit");
                        if (f.rgb.empty()) {
                            if (now() - lastFrame > 1.5)
                                recover(nullptr);
                            return release;
                        }
                        lastFrame = now();
                        int left = cfg["native"].value("left", 0), top = cfg["native"].value("top", 0);
                        auto rgb = f.rgb(cv::Rect(left, top, f.rgb.cols - left * 2, f.rgb.rows - top * 2));
                        cv::Mat sample;
                        cv::resize(rgb, sample, {64, 36});
                        const auto difference = last.empty() ? INFINITY : cv::norm(sample, last, cv::NORM_L1);
                        if (difference > 2304)
                            lastChange = now();
                        if (difference == 0 && unchanged && now() - missing > .5) {
                            recover(nullptr);
                            return release;
                        }
                        if (difference == 0 && flow.state == "match" && brain.hold < 0 &&
                            f.interruptedCharge < 0 && gen == prev && recent.repeated(rgb, f.received)) {
                            ++repeats;
                            Decision skip;
                            skip.input = InputIntent::discard;
                            skip.reason = "duplicate battle frame";
                            return skip;
                        }
                        recent = {};
                        last = sample;
                        auto s = v.run(rgb, f.received);
                        unchanged = s.state == "unknown" && !s.battleHud;
                        if (recover(&s))
                            return release;
                        if (!fallbackReported && v.selection.contains("runtime_fallback")) {
                            report({{"models",v.providers},{"provider_selection",v.selection}});
                            fallbackReported = true;
                        }
                        if (gen != prev || paused || stop.stop_requested())
                            return release;
                        if ((now() - f.received) * 1000 > cfg["native"].value("max_age_ms", 180)) {
                            auto expired = flow.expire(brain, s, f.received);
                            report({{"warning", expired.input == InputIntent::discard
                                                    ? "Stale decision discarded"
                                                    : "Stale screen, input released"}});
                            return expired;
                        }
                        calibration.observe(f.dragSent, f.received, s.state == "match" && s.battleHud,
                                            s.centeredMovement);
                        if (calibration.count >= 3 && native.value("auto_latency", true))
                            native["latency_ms"] = std::clamp(calibration.milliseconds, 18., 200.);
                        const V shift = native.value("camera_compensation", false)
                                            ? updateCamera(background, rgb, s)
                                            : V{};
                        lock_guard lock(mx);
                        bool allowMenu = cfg["native"].value("menu", false);
                        if (data["queue"].empty()) {
                            if (!allowMenu || queueCompletedAt < 0 || f.received - queueCompletedAt > 18)
                                return finish("queue complete");
                            auto exitDecision = flow.process(s, f.received, data, cfg, true);
                            if (flow.placementUpdated) {
                                reviseClip();
                                save();
                            }
                            if (flow.state == "lobby_menu")
                                return finish("queue complete");
                            stat["screen"] = flow.state;
                            stat["decision"] = exitDecision.json();
                            return exitDecision;
                        }
                        string name = data["queue"][0]["brawler"];
                        auto n = data["history"].size();
                        bool was = flow.inMatch;
                        auto d = flow.process(s, f.received, data, cfg, allowMenu);
                        flow.review.apply(s);
                        if (!was && flow.inMatch)
                            clip = {};
                        const bool finished = was && !flow.inMatch && !flow.lastResult.empty() &&
                                              !data["history"].empty();
                        const bool scoreChanged = flow.trophiesUpdated || flow.streakUpdated;
                        const bool sameMatch = !flow.lastResult.empty() && !data["history"].empty() &&
                                               data["history"].back().at("brawler") == name;
                        if (finished || scoreChanged) {
                            const auto &queue = data["queue"];
                            const bool queued = !queue.empty() && queue.front().at("brawler") == name;
                            J score = {{"brawler", name}, {"observed_at", epoch()}};
                            if (queued || sameMatch) {
                                const auto &row = queued ? queue.front() : data["history"].back();
                                score["win_streak"] = row.value("win_streak", 0);
                                score["win_streak_below_two"] = row.value("win_streak_below_two", false);
                                if (queued)
                                    score["trophies"] = row.at("trophies");
                                else if (row.at("trophy_after").is_number())
                                    score["trophies"] = row.at("trophy_after");
                            } else if (flow.streak.value >= 2)
                                score["win_streak"] = flow.streak.value;
                            if (flow.trophiesUpdated)
                                score["trophies"] = flow.trophyBaseline;
                            stat["last_score"] = std::move(score);
                        }
                        if (flow.placementUpdated || (scoreChanged && sameMatch) || (finished && clip.frames.empty()))
                            reviseClip();
                        if (recording && !clip.frames.empty() &&
                            (finished || (was && !flow.inMatch) || f.received - clip.frames.back().time > 5)) {
                            try {
                                if (finished)
                                    clip.save(dir, data["history"].back());
                                else {
                                    J gap = {{"brawler", name}, {"result", "interrupted"},
                                             {"duration_s", clip.frames.back().time - flow.matchStart}};
                                    flow.review.record(gap, clip.frames.back().time);
                                    clip.save(dir, gap);
                                }
                            } catch (const std::exception &e) {
                                recording = false;
                                log(string("Training capture stopped: ") + e.what());
                            }
                        }
                        stat["showdown_caution"] = s.caution;
                        if (flow.trophiesUpdated) {
                            save();
                            log(name + " trophies " + std::to_string(flow.trophyBaseline) +
                                (flow.trophyGoal ? " - target reached" : ""));
                        } else if (flow.placementUpdated || flow.streakUpdated)
                            save();
                        if (data["queue"].empty())
                            queueCompletedAt = f.received;
                        stat["duplicate_frames"] = repeats;
                        stat["received"] = f.received;
                        stat["reason"] = d.reason;
                        stat["screen"] = flow.state;
                        stat["lineup_size"] = s.lineup;
                        stat["identified_brawlers"] = s.identified;
                        stat["ammo_empty"] = s.ammoEmpty;
                        stat["player_health"] = s.playerHealth ? J(*s.playerHealth) : J(nullptr);
                        stat["healing"] = false;
                        stat["timing"] = s.timing;
                        stat["latency_samples"] = calibration.count;
                        stat["effective_latency_ms"] = native.at("latency_ms");
                        stat["match"] = data["history"].size() + int(flow.inMatch);
                        if (finished || flow.trophyGoal) {
                            string msg = name + " trophy target reached: " + std::to_string(flow.trophyBaseline);
                            if (finished) {
                                data["history"].back()["session"] = started;
                                save();
                                msg = name + " " + flow.lastResult;
                                log(msg);
                            }
                            auto w = cfg["webhook"];
                            auto every = w.value("ping_every_x_match", 0);
                            bool goal =
                                data["queue"].empty() || data["queue"][0]["brawler"].get<string>() != name;
                            if (((goal && w.value("ping_when_target_is_reached", true)) ||
                                 (finished && every > 0 && (n + 1) % every == 0)) &&
                                !notifying.exchange(true)) {
                                notifier = std::jthread([this, w, msg] {
                                    try {
                                        notify(w, msg);
                                    } catch (...) {
                                    }
                                    notifying = false;
                                });
                            }
                        }
                        if (flow.state != "match" || !s.get("player")) {
                            flow.interrupt(brain, s, f.received, d);
                            stat["reason"] = d.reason;
                            stat["decision"] = d.json();
                            return d;
                        }
                        missing = now();
                        brain.syncCharge(f.interruptedCharge);
                        auto choice = brain.decide(s, f.received, script, name, catalog.at(name), native, shift,
                                                   now() - f.received);
                        brain.recoverMovement(s, choice, f.received, shift);
                        flow.review.measure(s, choice, f.received, shift, brain.projectileTracks);
                        flow.review.assess(s, choice, f.received);
                        if (recording) {
                            try {
                                clip.sample(rgb, s, choice, f.received);
                            } catch (const std::exception &e) {
                                recording = false;
                                log(string("Training capture stopped: ") + e.what());
                            }
                        }
                        stat["movement_stationary"] = choice.stationary;
                        if (choice.regrabMovement)
                            stat["movement_reacquisitions"] = stat.value("movement_reacquisitions", 0) + 1;
                        stat["warning"] = "";
                        stat["camera_shift"] = xy(shift);
                        stat["projectile_observations"] = s.projectiles.size();
                        stat["carrying_ball"] = s.carryingBall;
                        stat["healing"] = choice.healing;
                        stat["gem_game"] = s.gemGame;
                        stat["mode"] = s.mode;
                        stat["gem_lead"] = s.gemLead;
                        stat["enemy_goal"] = s.enemyGoal ? xy(*s.enemyGoal) : J(nullptr);
                        if (choice.healing)
                            stat["healing_frames"] = stat.value("healing_frames", 0) + 1;
                        if (choice.waitedForAmmo)
                            stat["reload_blocked_frames"] = stat.value("reload_blocked_frames", 0) + 1;
                        if (choice.reason == "dodging incoming fire")
                            stat["dodge_frames"] = stat.value("dodge_frames", 0) + 1;
                        stat["reason"] = choice.reason;
                        if (choice.reason == "clearing the ball away from goal")
                            stat["last_clearance_aim"] = xy(choice.aim);
                        if (s.battleHud && !choice.protectAttack)
                            recent = {rgb, f.received};
                        stat["decision"] = choice.json();
                        return choice;
                    },
                    report);
            } catch (const std::exception &e) {
                lock_guard lock(mx);
                if (!stop.stop_requested() && string(e.what()) != "session complete")
                    lastError = e.what();
            }
            lock_guard lock(mx);
            stat["stop_reason"] = lastError.empty() ? reason : lastError;
            log(stat["stop_reason"]);
            started = nullptr;
            paused = false;
            running = false;
        });
    }
};
J styles(const J &config) {
    J a = J::array(), current = nullptr;
    for (auto &e : fs::directory_iterator("playstyles"))
        if (e.path().extension() == ".pyla") {
            auto name = utf(e.path().filename());
            try {
                auto s = parseStyle(name, read(e.path()));
                auto obj = s.metadata;
                obj["filename"] = name;
                obj["is_active"] = config["bot"]["current_playstyle"] == name;
                if (obj["is_active"] == true)
                    current = obj;
                a.push_back(obj);
            } catch (const std::exception &ex) {
                a.push_back({{"name", name},
                             {"filename", name},
                             {"description", ex.what()},
                             {"author", "?"},
                             {"is_active", false},
                             {"brawlers", J::array()},
                             {"gamemodes", J::array()}});
            }
        }
    return {{"items", a}, {"current", current}};
}
void validate(J &cfg) {
    auto &n = cfg.at("native");
    check(n.value("estimate_trophies", J(false)).is_boolean(), "Expected estimate_trophies checkbox");
    check(n.value("confirm_recovery", J(true)).is_boolean(), "Expected confirm_recovery checkbox");
    for (string k : {"menu", "nvdec", "tracking", "predictive_aim", "pathfinding",
                     "game_objects", "objectives", "target_lock"})
        check(n.at(k).is_boolean(), "Expected checkbox " + k);
    for (string k : {"left", "top", "max_age_ms", "latency_ms", "pixels_per_second"})
        check(n.at(k).is_number() && n.at(k) >= 0 && n.at(k) <= 10000, "Invalid " + k);
    check(n["max_age_ms"] >= 25 && n["max_age_ms"] <= 500 && n["left"] < 4096 && n["top"] < 2048,
          "Invalid age or margins");
    const auto cpuAge = n.value("cpu_max_age_ms", J(320));
    check(cpuAge.is_number_integer() && cpuAge >= 25 && cpuAge <= 500, "Invalid CPU frame age");
    auto style = cfg.at("bot").at("current_playstyle").get<string>();
    check(leaf(style), "Unsafe name");
    parseStyle(style, read(fs::path("playstyles") / path8(style)));
    auto port = cfg["general"].value("emulator_port", 5037);
    check(port > 0 && port < 65536, "Invalid port");
    for (auto &[k, v] : cfg.at("buttons").items())
        if (k != "idle_reconnect") {
            auto p = vec(v);
            check(p.x >= 0 && p.x < 1920 && p.y >= 0 && p.y < 1080, "Invalid button");
        }
}
} // namespace

struct Service::Impl {
    fs::path base;
    J defaults;
    std::mutex guard, benchLock;
    std::map<string, std::unique_ptr<Session>> sessions;
    J job = nullptr;
    std::jthread bench;
    Session &select(const string &serial) {
        check(safeSerial(serial), "Invalid device");
        if (!sessions.contains(serial)) {
            check(sessions.size() < 64, "Device limit");
            sessions.emplace(serial, std::make_unique<Session>(serial, base, defaults));
        }
        return *sessions.at(serial);
    }
};
Service::Service(fs::path cfg) : impl(std::make_shared<Impl>()) {
    impl->base = cfg;
    impl->defaults = settings(cfg);
    validate(impl->defaults);
}
void Service::shutdown() {
    lock_guard lock(impl->guard);
    for (auto &[id, s] : impl->sessions)
        s->worker.request_stop();
    for (auto &[id, s] : impl->sessions)
        s->stop();
}
J Service::dispatch(const J &r) try {
    auto &i = *impl;
    std::unique_lock serialLock(i.guard);
    string path = r.at("path"), method = r.at("method"), id = r.value("device", "default");
    J body = r.value("body", J::object()), query = r.value("query", J::object());
    check(body.is_object(), "Expected JSON object");
    auto &s = i.select(id);
    auto &cfg = s.config;
    auto &data = s.data;
    auto &q = data["queue"];
    bool get = method == "GET", post = method == "POST", put = method == "PUT", del = method == "DELETE";
    if (path == "/api/runtime/stop" && post)
        s.stop();
    std::unique_lock lock(s.mx);
    if (path == "/api/player" && get) {
        const auto tag = brawltools::tag(query.value("tag", cfg.at("general").value("player_tag", "")));
        check(!tag.empty(), "Enter a player tag");
        if (s.player.value("player_tag", "") == tag && now() - s.playerFetched < 30)
            return s.player;
        auto catalog = s.catalog;
        lock.unlock();
        serialLock.unlock();
        auto result = fetchPlayer(tag, catalog);
        if (result.value("ok", false)) {
            lock.lock();
            s.player = result;
            s.playerFetched = now();
        }
        return result;
    }
    if (path == "/api/bootstrap" && get) {
        J catalog = J::array();
        for (auto &[name, info] : s.catalog.items())
            catalog.push_back({{"name", name}, {"slug", name}, {"icon_url", "/api/assets/brawlers/" + name}});
        return {{"app",
                 {{"name", "CPyla"},
                  {"version", "0.1-preview"},
                  {"warnings", J::array()},
                  {"latest_version", nullptr},
                  {"download_url", ""}}},
                {"links", {{"discord", {{"url", "https://discord.gg/xUusk3fw4A"}}}}},
                {"announcements", J::array()},
                {"privacy_prompt", {{"show", false}}},
                {"auth", {{"required", false}, {"authenticated", true}, {"premium", false}}},
                {"runtime", s.status()},
                {"settings", exposed(cfg)},
                {"brawlers", catalog},
                {"queue", queueView(q)},
                {"history", historyView(data["history"], s.started, query)},
                {"playstyles", styles(cfg)}};
    }
    if (path == "/api/adb/devices" && get || path == "/api/adb/devices/scan" && post) {
        int port = cfg["general"].value("emulator_port", 5037);
        lock.unlock();
        return {{"ok", true},
                {"devices", devices(post ? port : 0)},
                {"selected_port", port},
                {"was_deep", false}};
    }
    if (path == "/api/runtime/status" && get)
        return {{"ok", true}, {"runtime", s.status()}};
    if (path == "/api/instances" && get) {
        lock.unlock();
        J all = J::array();
        for (auto &[name, x] : i.sessions) {
            lock_guard g(x->mx);
            all.push_back(x->status());
        }
        return {{"ok", true}, {"items", all}};
    }
    if (path == "/api/runtime/logs" && (get || del)) {
        if (del)
            s.logs.clear();
        return {{"ok", true}, {"logs", s.logs}, {"items", s.logs}};
    }
    if (path == "/api/runtime/start" && post) {
        if (q.empty()) {
            auto result = error(400, "EMPTY_QUEUE", "Queue is empty.");
            result["runtime"] = s.status();
            return result;
        }
        {
            lock_guard b(i.benchLock);
            if (!i.job.is_null() && i.job.value("running", false))
                return error(409, "BUSY", "Wait for benchmark");
        }
        if (!s.running)
            validate(cfg);
        s.start();
        return {{"ok", true}, {"message", "Session active"}, {"runtime", s.status()}};
    }
    if (path == "/api/runtime/pause" && post) {
        if (!s.running)
            return error(409, "IDLE", "No active session");
        if (!s.paused.exchange(true)) {
            s.gen++;
            s.log("Paused");
        }
        return {{"ok", true}, {"runtime", s.status()}};
    }
    if (path == "/api/runtime/stop" && post)
        return {{"ok", true}, {"runtime", s.status()}};
    if (path == "/api/history" && get)
        return historyView(data["history"], s.started, query);
    if (path == "/api/benchmark/status" && get || path == "/api/benchmark/start" && post) {
        lock_guard b(i.benchLock);
        if (post) {
            for (auto &[_, x] : i.sessions)
                if (x->running)
                    return error(409, "BUSY", "Stop sessions first");
            if (i.job.is_null() || !i.job.value("running", false)) {
                i.job = {{"running", true}, {"progress", {"DirectML / CPU · docs/debug_view.png · 3 × 100"}}};
                i.bench = std::jthread([&i, copy = cfg] {
                    J job = {{"running", false}};
                    try {
                        job["result"] = benchmark(copy);
                    } catch (std::exception &e) {
                        job["error"] = e.what();
                    }
                    lock_guard b(i.benchLock);
                    i.job = job;
                });
            }
        }
        return {{"ok", true}, {"benchmark", i.job}};
    }
    if (path == "/api/queue" && get)
        return {{"items", queueView(q)}};
    if (path == "/api/playstyles" && get)
        return styles(cfg);
    if (path.starts_with("/api/settings/") && get) {
        auto k = path.substr(14);
        return exposed(cfg).at(k);
    }
    if (s.running)
        return error(409, "ACTIVE", "Stop the device before editing");
    auto commit = [&](J next) {
        validate(next);
        auto prev = cfg;
        cfg = next;
        try {
            s.save();
        } catch (...) {
            cfg = prev;
            throw;
        }
    };
    if (path == "/api/player" && put) {
        const auto tag = brawltools::tag(body.at("player_tag"));
        auto next = cfg;
        next["general"]["player_tag"] = tag;
        auto updated = q;
        if (!tag.empty()) {
            check(s.player.value("player_tag", "") == tag && now() - s.playerFetched < 60,
                  "Refresh the player data before saving");
            brawltools::syncQueue(updated, s.player.at("stats"));
            sortQueue(updated, next["general"].value("play_order", "in_order"));
        }
        q.swap(updated);
        try {
            commit(next);
        } catch (...) {
            q.swap(updated);
            throw;
        }
        s.stat.erase("last_score");
        if (tag.empty())
            s.player = J::object();
        return {{"ok", true}, {"player_tag", tag}, {"items", queueView(q)}};
    }
    if (path == "/api/queue" || path.starts_with("/api/queue/")) {
        auto next = q;
        if (path == "/api/queue/import" && post)
            next = normalizeQueue(J::parse(body.at("content").get<string>()), s.catalog);
        else if (path == "/api/queue/reorder" && post) {
            J ordered = J::array();
            auto order = body.at("order");
            check(order.is_array() && order.size() == q.size(), "Invalid order");
            for (auto &name : order) {
                auto it =
                    std::find_if(next.begin(), next.end(), [&](auto &v) { return v["brawler"] == name; });
                check(it != next.end(), "Invalid order");
                ordered.push_back(*it);
                next.erase(it);
            }
            next = ordered;
        } else if (del && path == "/api/queue")
            next.clear();
        else if ((put || del) && path.size() > 11 || post && path == "/api/queue") {
            string name = post ? body.at("brawler").get<string>() : path.substr(11);
            auto it = std::find_if(next.begin(), next.end(), [&](auto &v) { return v["brawler"] == name; });
            if (del) {
                if (it != next.end())
                    next.erase(it);
            } else {
                body["brawler"] = name;
                auto entry = normalize(body, s.catalog);
                if (it == next.end())
                    next.push_back(entry);
                else {
                    if (body.contains("win_streak"))
                        it->erase("win_streak_below_two");
                    it->update(entry);
                }
            }
        } else
            return error(405, "METHOD", "Invalid queue operation");
        next = normalizeQueue(next, s.catalog);
        sortQueue(next, cfg["general"].value("play_order", "in_order"));
        q = next;
        s.save();
        return {{"ok", true}, {"items", queueView(q)}};
    }
    if (path.starts_with("/api/playstyles/")) {
        string file = del ? path.substr(16) : body.at("filename").get<string>();
        check(leaf(file) && file.ends_with(".pyla"), "Invalid filename");
        auto dest = fs::path("playstyles") / path8(file);
        if (path == "/api/playstyles/import" && post) {
            check(!fs::exists(dest), "Use a new name to preserve existing strategy");
            string content = body.at("content");
            parseStyle(file, content);
            writeFile(dest, content);
        } else if (path == "/api/playstyles/active" && put) {
            parseStyle(file, read(dest));
            auto next = cfg;
            next["bot"]["current_playstyle"] = file;
            commit(next);
        } else if (del) {
            check(!load("playstyles/registry.json").contains(file), "Bundled strategy");
            for (auto &[_, x] : i.sessions)
                check(x->config["bot"]["current_playstyle"] != file, "Strategy is active");
            check(fs::exists(dest) && !fs::is_symlink(dest), "Unknown strategy");
            fs::rename(dest, dest.wstring() + L".bak");
        } else
            return error(405, "METHOD", "Playstyle operation");
        return {{"ok", true}, {"filename", file}, {"playstyles", styles(cfg)}};
    }
    if (path == "/api/settings/import" && post) {
        auto root = path8(body.at("folder_path"));
        check(root.is_absolute() && root.has_root_name() && !root.wstring().starts_with(L"\\\\"),
              "Use a local folder");
        auto dir = fs::canonical(root);
        if (dir.filename() != "cfg")
            dir /= "cfg";
        check(fs::is_directory(dir) && !fs::is_symlink(dir), "Expected a cfg folder");
        for (auto &e : fs::directory_iterator(dir))
            check(!fs::is_symlink(e.path()), "Linked files are not allowed");
        auto imported = settings(dir);
        auto next = cfg;
        int n = 0;
        for (auto &[k, v] : imported.items())
            if (k != "webhook" && k != "lobby") {
                for (auto &[field, value] : v.items())
                    if (next[k].contains(field)) {
                        next[k][field] = value;
                        n++;
                    }
            }
        next["native"]["menu"] = cfg.at("native").at("menu");
        auto old = data, oldCatalog = s.catalog;
        int bad = 0;
        try {
            if (fs::is_regular_file(dir / "brawlers_info.json")) {
                auto additions = load(dir / "brawlers_info.json");
                check(additions.is_object() && additions.size() <= 500, "Invalid brawlers");
                for (auto &[name, item] : additions.items()) {
                    check(leaf(name) && item.is_object(), "Invalid brawler");
                    for (string key : {"safe_range", "attack_range", "super_range", "hold_attack"})
                        check(item.at(key).is_number() && item.at(key) >= 0 && item.at(key) < 10000,
                              "Invalid brawler field");
                    s.catalog[name] = item;
                }
            }
            auto queueFile = dir.parent_path() / "latest_brawler_data.json";
            if (q.empty() && fs::is_regular_file(queueFile) && !fs::is_symlink(queueFile))
                q = normalizeQueue(load(queueFile), s.catalog);
            if (data["history"].empty() && fs::is_regular_file(dir / "match_history.csv"))
                data["history"] = importHistory(dir / "match_history.csv", bad);
            commit(next);
        } catch (...) {
            data = old;
            s.catalog = oldCatalog;
            throw;
        }
        auto msg = "Imported " + std::to_string(n) + " fields. History rows skipped: " + std::to_string(bad) +
                   ". Originals unchanged.";
        s.log(msg);
        return {{"ok", true},
                {"message", msg},
                {"imported", n},
                {"skipped", bad},
                {"skipped_details", J::array()}};
    }
    if (path.starts_with("/api/settings/") && (put || post)) {
        auto k = path.substr(14);
        bool reset = post && k.ends_with("/reset");
        if (reset)
            k.resize(k.size() - 6);
        check((put || reset) && cfg.contains(k) && k != "lobby", "Unknown section");
        auto next = cfg;
        if (reset)
            next[k] = i.defaults.at(k);
        else {
            for (auto &[key, value] : body.items()) {
                if (!next[k].contains(key))
                    continue;
                if (k == "webhook" && (key == "webhook_url" || key == "telegram_token") && value == "")
                    continue;
                auto &old = next[k][key];
                if (old.is_boolean())
                    check(value.is_boolean(), "Expected checkbox " + key);
                if (old.is_number() && key != "used_threads" && key != "max_fps")
                    check(value.is_number() && value >= 0 && value <= 10000000, "Invalid " + key);
                if (key.ends_with("confidence"))
                    check(value <= 1, "Confidence outside [0,1]");
                if (old.is_string() && key != "used_threads" && key != "max_fps")
                    check(value.is_string() && value.get_ref<const string &>().size() < 1024,
                          "Expected text " + key);
                old = value;
            }
            if (k == "webhook")
                for (auto &key : body.value("_clear_secrets", J::array()))
                    if (key == "webhook_url" || key == "telegram_token")
                        next[k][key.get<string>()] = "";
        }
        next["general"]["usage_stats"] = false;
        next["native"]["hold_extra"] = next["bot"]["seconds_to_hold_attack_after_reaching_max"];
        commit(next);
        return exposed(cfg).at(k);
    }
    return error(404, "NOT_FOUND", "Unknown route");
} catch (const std::exception &e) {
    return error(400, "INVALID_REQUEST", e.what());
}
