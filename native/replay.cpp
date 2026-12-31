#include "core.hpp"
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
    if (out["native"].erase("confirmed"))
        out["native"]["menu"] = true;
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
        delta = gain * multiplier + std::clamp(streak - 1, 0, 10);
    } else if (result == "defeat") {
        auto [limit, loss] =
            *std::ranges::find_if(losses, [before](auto row) { return before <= row.first; });
        delta = -loss;
    } else if (result != "draw")
        return {};
    int floor = before >= 2000 ? 2000 : before >= 1000 ? 1000 : 0;
    return std::clamp(before + delta, floor, 10000000);
}

static int placement(const string &screen) {
    if (screen == "1st")
        return 1;
    if (screen == "2nd")
        return 2;
    if (screen == "3rd" || screen == "3rd_alt")
        return 3;
    return screen == "4th" ? 4 : 0;
}

static void creditWin(J &item, bool streakRead) {
    item["wins"] = item.value("wins", 0) + 1;
    if (!streakRead && !item.value("win_streak_below_two", false))
        item["win_streak"] = item.value("win_streak", 0) + 1;
}

static bool winGoalReached(const J &item) {
    const int goal = item.value("push_until", 0);
    return item.value("type", "wins") != "trophies" && goal > 0 && item.value("wins", 0) >= goal;
}

void MatchReview::observe(const Scene &s, double t, const J &history, const string &name) {
    const auto *player = s.get("player");
    if (!player || !s.mode.ends_with("showdown"))
        return;
    if (mode != s.mode || mapId != s.mapId) {
        *this = {};
        mode = s.mode;
        mapId = s.mapId;
        int matches = 0, losses = 0, observations = 0;
        int shortCount = 0, longCount = 0, goodHits = 0;
        vector<double> priorSpeeds;
        for (auto it = history.rbegin(); it != history.rend() && matches < 8; ++it) {
            const auto &entry = *it;
            if (!entry.contains("review") || !entry["review"].is_object() ||
                entry.value("brawler", "") != name)
                continue;
            const auto &review = entry["review"];
            if (review.value("mode", "") != mode || review.value("map", "") != mapId)
                continue;
            if (++observations > 8)
                break;
            if (review.contains("aim") && review["aim"].is_object()) {
                const auto &aim = review["aim"];
                const auto count = [&](const char *key) {
                    const auto value = aim.value(key, J(nullptr));
                    return value.is_number_integer() ? std::clamp(value.get<int>(), 0, 100) : 0;
                };
                shortCount += count("short");
                longCount += count("long");
                goodHits += count("hits");
                if (aim.contains("speed_px_s") && aim["speed_px_s"].is_number() && count("tracks") >= 3) {
                    const double v = aim["speed_px_s"];
                    if (v >= 300 && v <= 1900)
                        priorSpeeds.push_back(v);
                }
            }
            if (review.contains("decisions") && review["decisions"].is_object()) {
                for (const auto &[key, score] : review["decisions"].items()) {
                    if (score.is_number_integer() && key.size() < 80)
                        bias[key] += std::clamp(score.get<int>(), -1, 1);
                }
            }
            const int place = entry.value("place", 0);
            const int cutoff = mode == "solo_showdown" ? 4 : 2;
            if (entry.value("result", "") == "victory" || (place > 0 && place <= cutoff))
                ++matches;
            else if ((entry.value("result", "") == "defeat" || place > cutoff) &&
                     review.contains("exposure")) {
                ++matches;
                losses += review["exposure"] == true;
            }
        }
        if (shortCount + longCount >= 4 && std::abs(shortCount - longCount) >= 3)
            aimScale += .12 * (shortCount - longCount) / (shortCount + longCount + goodHits);
        if (!priorSpeeds.empty()) {
            std::ranges::sort(priorSpeeds);
            measuredSpeed = priorSpeeds[priorSpeeds.size() / 2];
        }
        caution = matches < 3 ? 0 : std::clamp(2 * losses - matches, 0, 3);
    }
    if (!samples.empty() && t - samples.back().time < .10)
        return;
    std::erase_if(samples, [t](const auto &sample) { return t - sample.time > 1.5; });
    int visible = 0;
    bool close = false;
    for (const auto &u : s.units) {
        if (u.kind != "enemy" || u.confidence < .7 || len(u.p - player->p) > 475 ||
            s.blocked(player->p, u.p, true))
            continue;
        ++visible;
        close |= len(u.p - player->p) < 225;
    }
    samples.push_back({t, s.healthConfidence >= .8 && s.playerHealth.value_or(1) <= .35,
                       s.ammoEmpty && visible > 0, visible >= 2, s.nearTile(player->p, Tile::gas, 20),
                       close, t < nextEscape, s.hazardous(player->p, player->p),
                       (s.mode == "duo_showdown" || s.mode == "trio_showdown") && s.remaining == 1 &&
                           visible == 0 && player->confidence >= .8});
}

void MatchReview::apply(Scene &s) const {
    s.caution = caution;
    s.planBias = bias;
    s.aimScale = aimScale;
    s.measuredSpeed = measuredSpeed;
}

void MatchReview::measure(const Scene &s, const Decision &d, double t, V camera,
                          std::span<const Brain::ProjectileTrack> tracks) {
    const auto *player = s.get("player");
    if (mode.empty() || mode != s.mode || !player || !s.cameraReliable || len(camera) > 320) {
        shot = {};
        return;
    }
    if (d.reason == "recovering from no movement" && t >= nextEscape) {
        ++escapes;
        nextEscape = t + 1.5;
    }
    const auto contested = [&](const Object &target) {
        return target.shielded || target.ambiguousHealth || target.bubble || target.invulnerable ||
               s.nearTile(target.p, Tile::gas, 28) ||
               std::ranges::any_of(s.units, [&](const Object &u) {
                   return u.id != target.id && (u.kind == "enemy" || u.kind == "teammate" ||
                          u.kind == "enemy_spawnable") && len(u.p - target.p) < 720;
               });
    };
    if (shot.target) {
        const double age = t - shot.time;
        shot.origin += camera;
        const auto who = std::ranges::find_if(s.units, [&](const Object &u) {
            return u.id == shot.target && u.kind == "enemy";
        });
        if (age <= 0 || age > shot.eta + .36) {
            shot = {};
        } else {
            if (!shot.measured && speeds.size() < 64 && age <= shot.eta + .10) {
                for (const auto &track : tracks) {
                    const V path = track.sample.point - shot.origin;
                    const double v = len(track.velocity);
                    if (track.observations < 3 || track.sample.side != ProjectileSide::ally ||
                        track.fromEnemy || v < 300 || v > 1900 ||
                        norm(track.velocity, 1).dot(shot.direction) < .97 ||
                        std::abs(path.cross(shot.direction)) > 48 || path.dot(shot.direction) < 110 ||
                        len(path) > std::min(shot.distance + 60, age * v + 70) ||
                        len(path) < (age - .20) * v - 50 ||
                        s.blocked(shot.origin, track.sample.point, true))
                        continue;
                    const bool alliedFire = std::ranges::any_of(s.units, [&](const Object &u) {
                        const V ray = track.sample.point - u.p;
                        return u.kind == "teammate" && len(ray) < 780 &&
                               std::abs(ray.cross(shot.direction)) < 95 && ray.dot(shot.direction) > -25;
                    });
                    if (!alliedFire) {
                        speeds.push_back(v);
                        shot.measured = true;
                        break;
                    }
                }
            }
            if (who == s.units.end() || who->confidence < .75 || contested(*who) ||
                s.blocked(shot.origin, who->p, true)) {
                shot.health = -1;
            } else if (shot.health >= 0 && who->health) {
                const double drop = shot.health - *who->health;
                if (drop < -.035 || drop >= .06) {
                    if (age >= .55 * shot.eta && drop >= .06 && drop <= .8) {
                        ++hits;
                        farthestHit = std::max(farthestHit, shot.distance);
                    }
                    shot.health = -1;
                } else if (age >= shot.eta + .10) {
                    const double lateral = shot.direction.cross(shot.velocity);
                    const V impact = who->p - who->velocity * (age - shot.eta) - shot.origin;
                    const double error = shot.direction.cross(impact);
                    if (who->predictable && len(shot.velocity - who->velocity) < 90 &&
                        std::abs(lateral) > 90 && std::abs(error) > 28 && std::abs(error) < 100) {
                        ++misses;
                        if (error * lateral > 0)
                            ++shortLeads;
                        else
                            ++longLeads;
                    }
                    shot.health = -1;
                }
            }
            if (shot.measured && shot.health < 0)
                shot = {};
        }
    }
    if (std::ranges::find(d.actions, "attack") == d.actions.end())
        return;
    shot = {};
    if (d.actions.size() != 1 || d.flight < .08 || d.flight > .9 || len(d.aim) < 1 || !d.target)
        return;
    for (const auto &u : s.units) {
        if (u.kind != "enemy" || u.id != d.target || u.confidence < .75)
            continue;
        const double hp = u.predictable && !contested(u) ? u.health.value_or(-1) : -1;
        shot = {u.id, t, d.flight, hp, len(u.p - player->p), player->p, norm(d.aim, 1), u.velocity};
        break;
    }
}

void MatchReview::assess(const Scene &s, const Decision &d, double t) {
    if (!s.mode.ends_with("showdown") || !s.cameraReliable || !s.playerHealth || s.healthConfidence < .8 ||
        d.healing || !d.target) {
        pending = {};
        return;
    }
    const auto target =
        std::ranges::find_if(s.units, [&](const Object &u) { return u.id == d.target && u.kind == "enemy"; });
    if (target == s.units.end() || !target->health || target->ambiguousHealth || target->shielded ||
        target->invulnerable || target->confidence < .75) {
        pending = {};
        return;
    }
    if (pending.target != d.target || t < pending.time || t - pending.time > 1.5)
        pending = {};
    if (pending.time >= 0) {
        if (t - pending.time < .85)
            return;
        const double dealt = std::max(0., pending.enemyHealth - *target->health);
        const double taken = std::max(0., pending.health - *s.playerHealth);
        if (std::abs(dealt - taken) >= .08 && outcomes.size() < 64) {
            const int delta = dealt > taken ? 1 : -1;
            outcomes[pending.key] = std::clamp(outcomes.value(pending.key, 0) + delta, -8, 8);
        }
        pending = {};
    }
    if (d.strategy.empty() || d.reason == "dodging incoming fire" ||
        d.reason == "recovering from no movement")
        return;
    const auto *player = s.get("player");
    if (!player)
        return;
    const V direction = norm(target->p - player->p, 1);
    const double forward = norm(d.move, 1).dot(direction);
    string action = d.strategy;
    if (action == "hold" || action == "attack" || action == "retreat" || action == "flank")
        action = forward > .55 ? "attack" : forward < -.55 ? "retreat" : len(d.move) > 1 ? "flank" : "hold";
    pending = {(d.matchup.empty() ? "unknown" : d.matchup) + "/" + action, t, *s.playerHealth,
               *target->health, d.target};
}

void MatchReview::record(J &entry, double t) const {
    if (mode.empty())
        return;
    auto &review = entry["review"];
    review = {{"mode", mode}, {"map", mapId}, {"caution", caution}};
    review["escapes"] = escapes;
    if (hits || misses || !speeds.empty()) {
        auto &aim = review["aim"];
        aim = {{"hits", hits}, {"misses", misses}, {"short", shortLeads}, {"long", longLeads},
               {"scale", aimScale}, {"farthest_hit_px", farthestHit}, {"tracks", speeds.size()}};
        if (speeds.size() >= 3) {
            auto sorted = speeds;
            std::ranges::sort(sorted);
            const double mid = sorted[sorted.size() / 2];
            if (std::ranges::count_if(sorted, [&](double v) { return std::abs(v - mid) <= .15 * mid; }) * 4 >=
                sorted.size() * 3)
                aim["speed_px_s"] = mid;
        }
    }
    if (!outcomes.empty())
        review["decisions"] = outcomes;
    if (samples.size() < 3 || t - samples.back().time > 5)
        return;
    if (samples.back().lastTeam && samples[samples.size() - 2].lastTeam &&
        samples[samples.size() - 3].lastTeam) {
        review["last_team_visible"] = true;
        return;
    }
    const auto sustained = [&](auto field) {
        return std::ranges::count_if(samples, [&](const auto &v) { return v.*field; }) >= 2;
    };
    const bool low = sustained(&Sample::low), empty = sustained(&Sample::empty),
               surrounded = sustained(&Sample::surrounded), gas = sustained(&Sample::gas),
               close = sustained(&Sample::close);
    review["end_risk"] = gas ? "gas" : sustained(&Sample::hazard) ? "hazard" :
                         sustained(&Sample::trapped) ? "stuck" : surrounded ? "crossfire" :
                         empty ? "out_of_ammo" : low && close ? "close_range" :
                         low ? "low_health" : "unknown";
    review["low_health"] = low;
    review["empty_under_fire"] = empty;
    review["multiple_enemies"] = surrounded;
    review["gas"] = gas;
    review["close_enemy"] = close;
    review["exposure"] = !gas && (empty || surrounded || (low && close));
}

Decision Flow::process(const Scene &s, double t, J &data, const J &cfg, bool allowMenu) {
    placementUpdated = trophiesUpdated = trophyGoal = streakUpdated = false;
    if (candidate != s.state) {
        cups = streak = {};
        resultSince = -1;
    }
    Decision d;
    d.reason = "release";
    d.input = InputIntent::release;
    const string observed = s.state == "match" && !s.battleHud ? "unknown" : s.state;
    const int rank = observed == "showdown_result" && review.mode == "solo_showdown" &&
                             s.resultPlace > 0 && s.resultPlace <= 10
                         ? s.resultPlace : 0;
    const int confirmedPlace = rank && priorPlace == rank ? rank : placement(observed);
    priorPlace = rank;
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
    auto advance = [&] {
        queue.erase(queue.begin());
        picked.clear();
        selecting.clear();
        pick = 0;
        if (!queue.empty() && !queue.front().value("automatically_pick", false))
            restUntil = std::max(restUntil, t + 10);
    };
    if (state == "lineup") {
        if ((allowMenu || cfg.at("native").value("read_lineup", false)) && !inMatch && !queue.empty() &&
            (s.lineup == 10 || s.lineup == 12) &&
            s.identified == 0 && t - cardTap > 8 && s.menuPoint) {
            d.menuTap = s.menuPoint;
            d.input = InputIntent::apply;
            d.reason = "reveal brawler names";
            cardTap = t;
        }
        return d;
    }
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
        if (confirmedPlace && lastResult == "showdown_result" && !resultAction.empty() &&
            !data.at("history").empty() && data.at("history").back().at("screen") == "showdown_result" &&
            !data.at("history").back().contains("place")) {
            auto &entry = data["history"].back();
            entry["place"] = confirmedPlace;
            entry["screen"] = state;
            if (confirmedPlace == 1 && entry.at("result") == "unconfirmed" && !queue.empty() &&
                queue.front().at("brawler") == entry.at("brawler")) {
                auto &current = queue.front();
                creditWin(current, entry.contains("streak_source"));
                entry["result"] = "victory";
                entry["win_streak"] = current.value("win_streak", 0);
                if (!current.value("win_streak_below_two", false))
                    entry["streak_bonus"] = std::clamp(current.value("win_streak", 0) - 1, 0, 10);
                streakUpdated = true;
                if (winGoalReached(current))
                    advance();
            }
            lastResult = state;
            placementUpdated = true;
            return d;
        }
        if (t - lastClick < 4)
            return d;
        if (state == lastResult && !resultAction.empty())
            tap(resultAction);
        else if (lastResult.empty() && !queue.empty())
            tap("proceed");
        return d;
    }
    if (state == "daily_reward" && !inMatch) {
        if (tap("middle"))
            giftSwipe = t;
        return d;
    }
    if (state == "daily_gift" && !inMatch && allowMenu) {
        if (tap("open_daily_gift"))
            giftSwipe = t;
        else if (t - giftSwipe < .22) {
            d.input = InputIntent::apply;
            d.reason = "opening daily gift";
        }
        return d;
    }
    if (state == "match" || state == "lobby_menu")
        giftSwipe = -100;
    if ((!lastResult.empty() || t - giftSwipe < 15) &&
        (state == "star_drop" || state == "daily_wins" || state == "trophies_screen")) {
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
        cups = streak = {};
        trophyBaseline = -1;
        pendingTrophies = pendingStreak = false;
    }
    const int target = item.value("push_until", 0);
    const bool trackTrophies = item.value("type", "wins") == "trophies" && target > 0;
    if (state == "match") {
        lastBattle = t;
        defeatAt = -1;
        if (!inMatch) {
            review = {};
            matchStart = t;
            inMatch = true;
            lastResult.clear();
        }
        if (s.mode.ends_with("showdown"))
            review.observe(s, t, data.at("history"), name);
        return {};
    }
    if (state == "showdown_exit" && inMatch && defeatAt < 0 && !review.mode.empty())
        defeatAt = t;
    auto setStreak = [&](int value) {
        if (value == Scene::belowTwo) {
            if (item.value("win_streak", 0) < 2)
                return;
            item["win_streak_below_two"] = true;
            value = 0;
        } else
            item.erase("win_streak_below_two");
        item["win_streak"] = value;
    };
    if (resultScreen) {
        if (inMatch) {
            const bool readCups = cups.observe(s.resultTrophies, t) &&
                                  !(confirmedPlace == 1 && s.resultTrophies == trophyBaseline);
            const bool readStreak = streak.observe(s.winStreak, t);
            if (s.resultPanel && allowMenu) {
                if (resultSince < 0)
                    resultSince = t;
                const bool ready = readCups && (readStreak || s.winStreak < 0);
                const double timeout = confirmedPlace == 1 ? 10. : confirmedPlace || state == "showdown_result" ? 6. : 2.;
                if (t - resultSince < (ready ? .85 : timeout)) {
                    d.reason = "Reading match rewards";
                    return d;
                }
            }
            inMatch = false;
            lastResult = state;
            string result =
                state == "victory" || state == "defeat" || state == "draw" ? state : "unconfirmed";
            if (result == "unconfirmed" &&
                (confirmedPlace == 1 || (readStreak && s.winStreak >= 2 &&
                                         (s.streakBonus > 0 || s.winStreak > item.value("win_streak", 0)))))
                result = "victory";
            if (result == "defeat")
                setStreak(0);
            else if (readStreak)
                setStreak(s.winStreak);
            if (result == "victory")
                creditWin(item, readStreak);
            J before = nullptr, after = nullptr, delta = nullptr;
            pendingTrophies = pendingStreak = true;
            if (readCups) {
                if (trophyBaseline >= 0) {
                    before = trophyBaseline;
                    delta = s.resultTrophies - trophyBaseline;
                }
                after = s.resultTrophies;
                item["trophies"] = s.resultTrophies;
            } else if (!trackTrophies && cfg["native"].value("estimate_trophies", false) &&
                       item.contains("trophies") && !item.value("win_streak_below_two", false)) {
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
                               {"trophy_source", readCups ? "result" : after.is_null() ? "unknown" : "estimated"},
                               {"playstyle_name", cfg["bot"]["current_playstyle"]},
                               {"duration_s", t - matchStart}});
            if (item.value("win_streak_below_two", false))
                history.back()["win_streak_below_two"] = true;
            if (readStreak)
                history.back()["streak_source"] = "result";
            if (result == "victory" && !item.value("win_streak_below_two", false))
                history.back()["streak_bonus"] = std::clamp(item.value("win_streak", 0) - 1, 0, 10);
            review.record(history.back(), defeatAt >= matchStart ? defeatAt : t);
            if (confirmedPlace)
                history.back()["place"] = confirmedPlace;
            if (history.size() > 5000)
                history.erase(history.begin());
            const bool completed = winGoalReached(item);
            bool again = !trackTrophies && cfg["bot"].value("play_again_on_win", false) &&
                         result == "victory" && !completed;
            if (completed)
                advance();
            else if (again)
                trophyBaseline = readCups ? s.resultTrophies : -1;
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
            return d;
        }
        const bool stableStreak = streak.observe(s.winStreak, t);
        if (stableStreak) {
            const auto prior = item.value("win_streak", 0);
            const bool wasLow = item.value("win_streak_below_two", false);
            setStreak(s.winStreak);
            bool low = item.value("win_streak_below_two", false);
            streakUpdated = prior != item.value("win_streak", 0) || low != wasLow;
            if (pendingStreak && !data.at("history").empty()) {
                auto &row = data["history"].back();
                if (row.at("brawler") == name && (s.winStreak >= 0 || streakUpdated)) {
                    row["win_streak"] = item.at("win_streak");
                    row["streak_source"] = "lobby";
                    if (low)
                        row["win_streak_below_two"] = true;
                    else
                        row.erase("win_streak_below_two");
                    if (low || row.at("result") != "victory")
                        row.erase("streak_bonus");
                    else
                        row["streak_bonus"] = std::clamp(item.value("win_streak", 0) - 1, 0, 10);
                    streakUpdated = true;
                }
            }
            pendingStreak = false;
        }
        const int value = s.lobbyTrophies;
        const bool stable = cups.observe(value, t);
        if (trackTrophies && !stable) {
            d.reason = "Waiting for a stable brawler trophy count";
            return d;
        }
        if (stable) {
            trophiesUpdated = trophyBaseline != value || pendingTrophies;
            item["trophies"] = value;
            if (pendingTrophies && !data.at("history").empty()) {
                auto &row = data["history"].back();
                if (row.at("brawler") == name) {
                    if (trophyBaseline >= 0) {
                        row["trophy_before"] = trophyBaseline;
                        row["trophy_delta"] = value - trophyBaseline;
                    }
                    row["trophy_after"] = value;
                    row["trophy_source"] = "lobby";
                }
            }
            pendingTrophies = false;
            trophyBaseline = value;
            if (trackTrophies && value >= target) {
                trophyGoal = true;
                d.reason = "Trophy target reached";
                advance();
                return d;
            }
        }
        if (t - lastClick > 4 && (s.winStreak == -1 || stableStreak))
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
        else if (pick == 5 && state == "brawler_search_results" && t - lastClick >= 1.8 &&
                 tap("first_brawler_icon"))
            pick = 6;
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
    } else if (state == "powerpoint" && (pick == 5 || pick == 6)) {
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
Decision Flow::expire(Brain &brain, const Scene &scene, double t) const {
    const bool visible = inMatch && scene.state == "match" && scene.battleHud && scene.get("player");
    if (!visible || t - brain.lastActive > .35)
        brain.suspend(t, inMatch);
    Decision d;
    d.input = visible ? InputIntent::discard : InputIntent::release;
    d.reason = visible ? "stale frame" : "stale screen";
    return d;
}

static bool canBridgeMovement(const Brain &brain, const Scene &scene, double t) {
    if (len(brain.lastDirection) <= .5 ||
        (!brain.map.mapId.empty() && !scene.mapId.empty() && brain.map.mapId != scene.mapId))
        return false;
    const V step = brain.lastDirection * 62;
    const auto *player = scene.get("player");
    const V from = player ? player->p : brain.lastPosition;
    if (scene.blocked(from, from + step))
        return false;
    // Missing HUD can skip terrain inference. The last visible segment can veto
    // a blind continuation, but cannot override a new observation or extend the lease.
    Scene prior;
    if (scene.terrain.empty())
        prior.terrain = brain.map.previous;
    for (const auto &zone : brain.map.active)
        if (t - zone.seen < zone.lifetime)
            prior.hazards.push_back(zone);
    if (prior.blocked(brain.lastPosition, brain.lastPosition + step))
        return false;
    const bool carrying = scene.carryingBall || t < brain.ballHeldUntil;
    return !carrying || (!scene.headsToGoal(from, step) && !brain.crossesOwnGoal(from, step));
}

void Flow::interrupt(Brain &brain, const Scene &scene, double t, Decision &d) const {
    const bool lostPlayer = inMatch && scene.battleHud && !scene.get("player") &&
                            (scene.state == "match" || scene.state == "unknown");
    const bool weakHud = inMatch &&
                         (scene.state == "unknown" || (scene.state == "match" && !scene.battleHud)) &&
                         scene.movementHud && scene.get("player") && scene.playerHealth.has_value();
    const bool recentlySeen = brain.lastActive >= 0 && t >= brain.lastActive && t - brain.lastActive <= .15;
    const bool safe = (lostPlayer || weakHud) && recentlySeen && canBridgeMovement(brain, scene, t);
    brain.suspend(t, lostPlayer || (inMatch && state == "unknown"));
    if (safe) {
        d.input = InputIntent::bridge;
        d.reason = weakHud ? "brief control occlusion" : "brief player occlusion";
    } else if (d.actions.empty() && !d.menuTap &&
               !(state == "daily_gift" && d.input == InputIntent::apply && t - giftSwipe < .22)) {
        d.input = InputIntent::release;
        d.reason =
            (lostPlayer || weakHud) && recentlySeen && !safe ? "unsafe movement during occlusion" : "release";
    }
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
            {"provider_selection", v.selection},
            {"replay_provider_selection", trace.at("provider_selection")},
            {"detections", counts},
            {"timing_ms", s.timing},
            {"replay_actions", trace["touches"].size()},
            {"decode", decodeTest("tests/720.h264p", false)}};
}
