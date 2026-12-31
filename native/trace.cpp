#include "core.hpp"
#include <set>

namespace {
void fields(const J &obj, std::initializer_list<std::string_view> names) {
    check(obj.is_object(), "expected an object");
    for (auto &[key, value] : obj.items())
        check(std::ranges::find(names, key) != names.end(), "unknown field '" + key + "'");
}
double number(const J &v, double low, double high, const string &key) {
    check(v.is_number(), key + " must be a number");
    double n = v.get<double>();
    check(std::isfinite(n) && low <= n && n <= high, key + " out of range");
    return n;
}
uint64_t counter(const J &v, const string &key) {
    check(v.is_number_integer(), key + " must be an integer");
    return uint64_t(number(v, 0, 9007199254740991., key));
}
bool flag(const J &v, const string &key, bool fallback = false) {
    if (!v.contains(key))
        return fallback;
    check(v.at(key).is_boolean(), key + " must be boolean");
    return v.at(key).get<bool>();
}
V point(const J &p, const string &key, bool direction = false) {
    check(p.is_array() && p.size() == 2, key + " must be [x, y]");
    return {number(p[0], direction ? -1920 : 0, 1920, key + ".x"),
            number(p[1], direction ? -1080 : 0, 1080, key + ".y")};
}
const J &arrayField(const J &obj, const string &key, size_t limit) {
    static const J empty = J::array();
    if (!obj.contains(key))
        return empty;
    const auto &a = obj.at(key);
    check(a.is_array() && a.size() <= limit, key + " must be an array of at most " + std::to_string(limit));
    return a;
}
void paintTerrain(Scene &s, const J &f) {
    if (!f.contains("tiles") && !f.contains("walls"))
        return;
    static const std::map<string, Tile> kinds{{"ground", Tile::ground},
                                              {"wall", Tile::wall},
                                              {"bush", Tile::bush},
                                              {"rope_fence", Tile::ropeFence},
                                              {"water", Tile::water},
                                              {"out_of_bounds", Tile::outOfBounds},
                                              {"indestructible_wall", Tile::indestructibleWall},
                                              {"jump_pad", Tile::jumpPad},
                                              {"teleport", Tile::teleport},
                                              {"heal_pad", Tile::healPad},
                                              {"speed", Tile::speed},
                                              {"slow", Tile::slow},
                                              {"damage", Tile::damage},
                                              {"fragile", Tile::fragile},
                                              {"unknown", Tile::unknown},
                                              {"gas", Tile::gas}};
    s.terrain = cv::Mat1b::zeros(360, 640);
    for (string field : {"walls", "tiles"}) {
        const int offset = field == "tiles" ? 1 : 0;
        for (auto &row : arrayField(f, field, 512)) {
            check(row.is_array() && row.size() == 4 + offset, field + " requires rectangle coordinates");
            check(!offset || row.at(0).is_string(), "tile type must be a string");
            const auto kind = offset ? row[0].get<string>() : "wall";
            check(kinds.contains(kind), "unknown tile '" + kind + "'");
            s.partialTerrain |= kind == "unknown";
            auto a = point(J::array({row[offset], row[offset + 1]}), field);
            auto b = point(J::array({row[offset + 2], row[offset + 3]}), field);
            check(a.x <= b.x && a.y <= b.y && a.x < 1920 && a.y < 1080,
                  field + " inverted or empty rectangle");
            cv::rectangle(s.terrain, {cvFloor(a.x / 3), cvFloor(a.y / 3)},
                          {cvFloor(b.x / 3), cvFloor(b.y / 3)}, cv::Scalar(int(kinds.at(kind))), cv::FILLED);
        }
    }
}
Scene observations(const J &f) {
    Scene s;
    check(!f.contains("state") || f.at("state").is_string(), "state must be a string");
    s.state = f.value("state", "unknown");
    s.mode = f.value("mode", "");
    s.fallen = f.contains("fallen") ? int(number(f.at("fallen"), 0, 2, "fallen")) : 0;
    check(!f.contains("fallen") || f.at("fallen").is_number_integer(), "invalid defeated teammate count");
    for (const string field : {"safes", "zones"}) {
        const bool heist = field == "safes";
        auto &objects = heist ? s.safes : s.zones;
        for (auto &obj : arrayField(f, field, heist ? 2 : 4)) {
            check(s.mode == (heist ? "heist" : "hot_zone"), field + " require the corresponding mode");
            if (heist)
                fields(obj, {"point", "team", "confidence", "confirmed"});
            else
                fields(obj, {"point", "owner", "radius", "confidence", "confirmed"});
            const auto owner = obj.value(heist ? "team" : "owner", "");
            check(owner == "ally" || owner == "enemy" || (!heist && owner == "neutral"),
                  "invalid objective owner");
            const auto side = owner == "ally"    ? Ownership::ally
                              : owner == "enemy" ? Ownership::enemy
                                                 : Ownership::neutral;
            check(!heist || objects.empty() || objects.front().owner != side, "duplicate safe for one team");
            objects.push_back(
                {point(obj.at("point"), field), side, number(obj.at("confidence"), 0, 1, "confidence"),
                 heist ? 0. : number(obj.at("radius"), 20, 960, "zone radius"), flag(obj, "confirmed")});
        }
    }
    s.cameraReliable = flag(f, "camera_reliable", true);
    s.mapId = f.value("map_id", "");
    check(s.mapId.size() <= 96, "map_id too long");
    static const std::set<string> states{"unknown",
                                         "match",
                                         "lobby_menu",
                                         "loading_logo",
                                         "exit_match_making",
                                         "victory",
                                         "defeat",
                                         "draw",
                                         "1st",
                                         "2nd",
                                         "3rd",
                                         "3rd_alt",
                                         "4th",
                                         "showdown_result",
                                         "star_drop",
                                         "daily_wins",
                                         "daily_gift",
                                         "daily_reward",
                                         "trophies_screen",
                                         "brawler_menu_search",
                                         "brawler_menu_heart",
                                         "brawler_search_results",
                                         "brawler_search_empty",
                                         "brawler_search_input",
                                         "powerpoint",
                                         "close_popup",
                                         "go_back_arrow",
                                         "brawl_pass_house",
                                         "friend_menu_icon",
                                         "showdown_exit",
                                         "prestige_continue",
                                         "present_tree_star",
                                         "buffie_machine",
                                         "buffie"};
    check(states.contains(s.state), "unknown screen '" + s.state + "'");
    s.battleHud = flag(f, "battle_hud", s.state == "match");
    s.movementHud = flag(f, "movement_hud");
    s.centeredMovement = flag(f, "centered_movement");
    s.ammoEmpty = flag(f, "ammo_empty");
    if (f.contains("ammo_state")) {
        const auto ammo = f.at("ammo_state");
        check(!f.contains("ammo_empty") && (ammo == "unknown" || ammo == "available" || ammo == "empty"),
              "ammo_state requires unknown, available or empty instead of ammo_empty");
        s.ammoEmpty = ammo == "empty";
        s.ammoUncertain = ammo == "unknown";
    }
    if (f.contains("ability_types")) {
        const auto &types = f.at("ability_types");
        fields(types, {"source", "gadget", "hypercharge"});
        check(types.contains("source") && types.at("source") == "confirmed",
              "ability_types require confirmation");
        const auto type = [&](const string &name) {
            string value = types.value(name, "");
            check(value.empty() || value == "offense" || value == "defense" || value == "healing" ||
                      value == "reload",
                  "unknown ability type");
            return value;
        };
        s.gadgetType = type("gadget");
        s.hyperType = type("hypercharge");
    }
    if (f.contains("player_health") && !f.at("player_health").is_null())
        s.playerHealth = number(f.at("player_health"), 0, 1, "player_health");
    if (f.contains("health_confidence")) {
        check(s.playerHealth.has_value(), "health_confidence requires player_health");
        s.healthConfidence = number(f.at("health_confidence"), 0, 1, "health_confidence");
    }
    s.super = flag(f, "super_ready");
    s.gadget = flag(f, "gadget_ready");
    s.hyper = flag(f, "hypercharge_ready");
    if (f.contains("menu_point"))
        s.menuPoint = point(f.at("menu_point"), "menu_point");
    static const std::set<string> kinds{"player",          "teammate",          "enemy", "teammate_spawnable",
                                        "enemy_spawnable", "ignored_spawnable", "ball",  "box",
                                        "power_cube",      "teammate_indicator"};
    for (auto &u : arrayField(f, "units", 128)) {
        check(u.is_array() && u.size() >= 3 && u.size() <= 5,
              "units must contain [kind,x,y,confidence?,health?]");
        check(u.at(0).is_string(), "unit kind must be a string");
        string kind = u.at(0);
        check(kinds.contains(kind), "unknown unit '" + kind + "'");
        check(kind != "player" || !s.get("player"), "duplicate player");
        check(kind != "ball" || !s.get("ball"), "duplicate ball");
        s.units.push_back({kind,
                           point(J::array({u[1], u[2]}), "units"),
                           {},
                           u.size() >= 4 ? number(u[3], 0, 1, "confidence") : 1});
        if (u.size() == 5 && !u[4].is_null())
            s.units.back().health = number(u[4], 0, 1, "unit health");
    }
    for (const auto &mark : arrayField(f, "cube_counts", 64)) {
        const auto n = counter(mark.at("unit"), "cube unit");
        const auto count = counter(mark.at("count"), "cube count");
        check(n < s.units.size() && count <= 99, "invalid cube count");
        s.units[n].cubes = int(count);
    }
    for (const auto &id : arrayField(f, "identities", 64)) {
        fields(id, {"unit", "brawler", "source"});
        const auto n = counter(id.at("unit"), "identity unit");
        check(n < s.units.size() && (s.units[n].kind == "teammate" || s.units[n].kind == "enemy"),
              "identity requires a teammate or enemy unit index");
        if (id.at("brawler").is_null())
            continue;
        static const auto catalog = load("cfg/brawlers_info.json");
        check(id.contains("source") && id.at("source") == "confirmed" && id.at("brawler").is_string() &&
                  catalog.contains(id.at("brawler").get<string>()) && s.units[n].identity.empty(),
              "identity requires a unique confirmed catalog brawler");
        s.units[n].identity = id.at("brawler");
    }
    s.gemGame = flag(f, "gem_game", s.mode == "gem_grab");
    s.gemSource = f.value("gem_source", s.gemGame ? "confirmed" : "unknown");
    check(s.gemSource == "hud" || s.gemSource == "confirmed" || s.gemSource == "unknown" ||
              s.gemSource == "lobby",
          "unsupported gem_source");
    if (f.contains("gem_score")) {
        const auto &score = f.at("gem_score");
        check(s.gemGame && score.is_array() && score.size() == 2,
              "gem_score requires [ally, enemy] in gem mode");
        const auto us = counter(score[0], "ally score"), them = counter(score[1], "enemy score");
        check(us <= 999 && them <= 999, "gem_score out of range");
        s.gems = std::array{int(us), int(them)};
        s.gemLead = us > them && (s.gemSource == "hud" || s.gemSource == "confirmed");
    }
    for (auto &id : arrayField(f, "gem_carriers", 6)) {
        auto index = counter(id, "gem_carrier");
        check(s.gemGame && index < s.units.size() &&
                  (s.units[index].kind == "player" || s.units[index].kind == "enemy" ||
                   s.units[index].kind == "teammate"),
              "invalid gem_carrier");
        s.units[index].gemCarrier = s.gemSource == "hud" || s.gemSource == "confirmed";
    }
    vector<V> markers;
    for (auto &value : arrayField(f, "gem_markers", 6)) {
        check(s.gemGame && !f.contains("gem_carriers"), "gem_markers need gem mode and no explicit carriers");
        markers.push_back(point(value, "gem_marker"));
    }
    if (!markers.empty() && (s.gemSource == "hud" || s.gemSource == "confirmed"))
        associateGemMarkers(s, markers);
    if (f.contains("ball")) {
        check(!s.get("ball"), "use either ball or units for the ball");
        s.units.push_back({"ball", point(f.at("ball"), "ball")});
    }
    if (f.contains("own_goal"))
        s.ownGoal = point(f.at("own_goal"), "own_goal");
    if (f.contains("enemy_goal"))
        s.enemyGoal = point(f.at("enemy_goal"), "enemy_goal");
    s.carryingBall = flag(f, "carrying_ball");
    s.ballGame = flag(f, "ball_game", s.carryingBall || s.get("ball") || s.ownGoal || s.enemyGoal);
    check(s.ballGame || (!s.carryingBall && !s.get("ball") && !s.ownGoal && !s.enemyGoal),
          "ball, goal and carrying_ball data require ball_game");
    if (f.contains("gas"))
        s.gas = point(f.at("gas"), "gas", true);
    for (const auto &zone : arrayField(f, "hazards", 32)) {
        fields(zone, {"kind", "point", "radius", "ttl_ms", "confidence"});
        const auto kind = zone.value("kind", "");
        check(kind == "mine" || kind == "area", "hazard kind must be mine or area");
        s.hazards.push_back({point(zone.at("point"), "hazard point"),
                             number(zone.at("radius"), 1, 960, "hazard radius"),
                             number(zone.at("confidence"), 0, 1, "hazard confidence"),
                             .001 * number(zone.at("ttl_ms"), 1, 60000, "hazard ttl_ms"), 0, kind});
    }
    for (auto &shot : arrayField(f, "projectiles", 64)) {
        fields(shot, {"point", "axis", "side"});
        check(shot.contains("point") && shot.contains("axis"), "projectile requires point and axis");
        check(!shot.contains("side") || shot.at("side").is_string(), "projectile side must be a string");
        auto axis = point(shot.at("axis"), "projectile axis", true);
        check(len(axis) > 1e-6, "projectile axis cannot be zero");
        string side = shot.value("side", "unknown");
        check(side == "ally" || side == "enemy" || side == "unknown", "invalid projectile side");
        s.projectiles.push_back({point(shot.at("point"), "projectile point"), norm(axis, 1),
                                 side == "ally"    ? ProjectileSide::ally
                                 : side == "enemy" ? ProjectileSide::enemy
                                                   : ProjectileSide::unknown});
    }
    paintTerrain(s, f);
    if (const auto *player = s.get("player"); player && !f.contains("gas"))
        s.gas = s.gasDirection(player->p);
    return s;
}
struct Sample {
    double time, delay, sendDelay;
    uint64_t generation;
    std::optional<uint64_t> frame;
    std::optional<V> destination, safeStep;
    V shift{};
    string event;
    fs::path image;
    Scene scene;
};
Sample parseSample(const J &f, uint64_t generation) {
    Sample sample{};
    check(f.is_object(), "expected frame object");
    check(f.contains("t"), "missing timestamp t");
    sample.time = number(f.at("t"), 0, 1e9, "t");
    sample.generation = f.contains("generation") ? counter(f.at("generation"), "generation") : generation;
    if (f.contains("event")) {
        fields(f, {"t", "generation", "event"});
        check(f.at("event").is_string(), "event must be a string");
        sample.event = f.at("event").get<string>();
        static const std::set<string> events{"drop", "pause",   "resume",     "disconnect", "freeze",
                                             "stop", "respawn", "generation", "goal",       "map_change"};
        check(events.contains(sample.event), "invalid event '" + sample.event + "'");
        return sample;
    }
    if (f.contains("frame_id"))
        sample.frame = counter(f.at("frame_id"), "frame_id");
    if (f.contains("destination"))
        sample.destination = point(f.at("destination"), "destination");
    if (f.contains("camera_shift"))
        sample.shift = point(f.at("camera_shift"), "camera_shift", true);
    if (f.contains("delay_ms"))
        sample.delay = number(f.at("delay_ms"), 0, 60000, "delay_ms") / 1000.;
    if (f.contains("send_delay_ms"))
        sample.sendDelay = number(f.at("send_delay_ms"), 0, 60000, "send_delay_ms") / 1000.;
    if (f.contains("image")) {
        fields(f, {"t", "frame_id", "generation", "delay_ms", "send_delay_ms", "image", "destination",
                   "camera_shift"});
        check(f.at("image").is_string(), "image must be a relative filename");
        sample.image = path8(f.at("image").get<string>());
        check(!sample.image.empty() && sample.image.is_relative() && !sample.image.has_root_name() &&
                  utf(sample.image).find("..") == string::npos && utf(sample.image).find(':') == string::npos,
              "invalid replay image path");
    } else {
        fields(f, {"t",
                   "frame_id",
                   "generation",
                   "delay_ms",
                   "send_delay_ms",
                   "state",
                   "mode",
                   "zones",
                   "gem_game",
                   "gem_score",
                   "gem_source",
                   "gem_carriers",
                   "gem_markers",
                   "safes",
                   "map_id",
                   "camera_reliable",
                   "hazards",
                   "battle_hud",
                   "centered_movement",
                   "movement_hud",
                   "safe_step",
                   "player_health",
                   "health_confidence",
                   "identities",
                   "fallen",
                   "cube_counts",
                   "ammo_empty",
                   "ammo_state",
                   "ability_types",
                   "super_ready",
                   "gadget_ready",
                   "hypercharge_ready",
                   "units",
                   "ball",
                   "ball_game",
                   "carrying_ball",
                   "own_goal",
                   "enemy_goal",
                   "projectiles",
                   "gas",
                   "tiles",
                   "walls",
                   "menu_point",
                   "camera_shift",
                   "destination"});
        sample.scene = observations(f);
        if (f.contains("safe_step")) {
            sample.safeStep = point(f.at("safe_step"), "safe_step", true);
            auto player = sample.scene.get("player");
            check(player && !sample.scene.terrain.empty() && len(*sample.safeStep) > 1 &&
                      !sample.scene.blocked(player->p, player->p + *sample.safeStep),
                  "safe_step requires a passable segment from a visible player");
        }
    }
    return sample;
}
struct MotionStats {
    int labelled = 0, avoidable = 0, unnecessary = 0, heldStill = 0, retries = 0;
    int turns = 0, reversals = 0, changes = 0, moves = 0;
    double seconds = 0, progress = 0;
    V last{};
    std::optional<double> distance;
    int target = 0;
    void reset() {
        last = {};
        target = 0;
        distance.reset();
    }
    void add(const Decision &d, const Scene &scene, const Sample &sample, double dt) {
        if (sample.safeStep) {
            ++labelled;
            avoidable += len(d.move) <= 1;
        }
        if (len(d.move) > 1) {
            auto next = norm(d.move, 1);
            ++moves;
            if (len(last) > 0) {
                const double cosine = next.dot(last);
                turns += cosine < .8660254;
                reversals += cosine < -.5;
                seconds += dt;
            }
            last = next;
        } else
            last = {};
        if (target && d.target && target != d.target)
            ++changes;
        target = d.target;
        if (auto player = scene.get("player"); player && sample.destination) {
            auto remaining = len(player->p - *sample.destination);
            if (distance)
                progress += *distance - remaining;
            distance = remaining;
        } else
            distance.reset();
    }
    J json() const {
        return {{"moving_frames", moves},
                {"safe_route_frames", labelled},
                {"avoidable_pauses", avoidable},
                {"stationary_held_frames", heldStill},
                {"movement_retries", retries},
                {"unnecessary_releases", unnecessary},
                {"turns_over_30_deg", turns},
                {"reversals_over_120_deg", reversals},
                {"turns_per_second", seconds > 0 ? turns / seconds : 0.},
                {"observed_progress_px", progress},
                {"target_changes", changes}};
    }
};
void diagnostic(J &detail, const Scene &s, const Decision &d, const J &info, V shift) {
    const auto *player = s.get("player");
    J units = J::array();
    for (auto &u : s.units) {
        J unit = {{"kind", u.kind}, {"point", xy(u.p)},           {"confidence", u.confidence},
                  {"track", u.id},  {"velocity", xy(u.velocity)}, {"near_bush", s.nearTile(u.p, Tile::bush)}};
        unit["health"] = u.health ? J(*u.health) : J(nullptr);
        unit["health_source"] = u.health             ? "observed"
                                : u.ambiguousHealth  ? "ambiguous"
                                : u.rememberedHealth ? "remembered"
                                                     : "unknown";
        unit["remembered_health"] = u.rememberedHealth ? J(*u.rememberedHealth) : J(nullptr);
        unit["health_seen_s"] = u.healthSeen >= 0 ? J(u.healthSeen) : J(nullptr);
        unit["shielded"] = u.shielded;
        unit["invulnerable"] = u.invulnerable;
        unit["identity"] = u.identity.empty() ? J(nullptr) : J(u.identity);
        unit["danger"] = u.danger;
        if (u.kind == "enemy") {
            unit["range_px"] = u.reach;
            unit["estimated_ammo"] = u.ammoEstimate;
            unit["reload_until"] = u.refillAt;
        }
        if (u.cubes >= 0)
            unit["cubes"] = u.cubes;
        unit["predictable"] = u.predictable;
        if (s.gemGame)
            unit["gem_carrier"] = u.gemCarrier;
        if (player && u.kind.starts_with("enemy")) {
            unit["distance_px"] = len(u.p - player->p);
            unit["shot_clear"] = !s.blocked(player->p, u.p, true);
        }
        units.push_back(std::move(unit));
    }
    const auto countTile = [&](Tile tile) {
        return s.terrain.empty() ? 0 : cv::countNonZero(s.terrain == int(tile));
    };
    J hazards = J::array();
    const auto objectives = [](const vector<Objective> &items) {
        J list = J::array();
        for (auto &o : items)
            list.push_back({{"point", xy(o.point)},
                            {"radius", o.radius},
                            {"confirmed", o.confirmed},
                            {"owner", o.owner == Ownership::ally    ? "ally"
                                      : o.owner == Ownership::enemy ? "enemy"
                                                                    : "neutral"},
                            {"confidence", o.confidence}});
        return list;
    };
    for (auto &zone : s.activeHazards)
        hazards.push_back({{"point", xy(zone.point)},
                           {"radius", zone.radius},
                           {"kind", zone.kind},
                           {"confidence", zone.confidence},
                           {"expires_s", zone.seen + zone.lifetime}});
    J shots = J::array();
    for (auto &shot : s.projectiles)
        shots.push_back({{"point", xy(shot.point)},
                         {"axis", xy(shot.axis)},
                         {"side", shot.side == ProjectileSide::ally    ? "ally"
                                  : shot.side == ProjectileSide::enemy ? "enemy"
                                                                       : "unknown"}});
    detail["perception"] = {{"screen", s.state},
                            {"lobby_trophies", s.lobbyTrophies},
                            {"result_trophies", s.resultTrophies},
                            {"win_streak", s.winStreak},
                            {"streak_bonus", s.streakBonus},
                            {"mode", s.mode},
                            {"fallen", s.fallen},
                            {"remaining", s.remaining},
                            {"result_place", s.resultPlace},
                            {"showdown_caution", s.caution},
                            {"lineup_size", s.lineup},
                            {"identified_brawlers", s.identified},
                            {"safes", objectives(s.safes)},
                            {"zones", objectives(s.zones)},
                            {"controls_observed", s.battleHud},
                            {"movement_hud", s.movementHud},
                            {"centered_movement", s.centeredMovement},
                            {"hud_confirmed", s.state == "match" && s.battleHud},
                            {"camera_reliable", s.cameraReliable},
                            {"map_id", s.mapId},
                            {"active_hazards", std::move(hazards)},
                            {"remembered_tiles", s.rememberedTiles},
                            {"unknown_pixels", countTile(Tile::unknown)},
                            {"units", std::move(units)},
                            {"projectiles", std::move(shots)},
                            {"ball_game", s.ballGame},
                            {"carrying_ball", s.carryingBall},
                            {"ammo_empty", s.ammoEmpty},
                            {"ammo_state", s.ammoEmpty       ? "empty"
                                           : s.ammoUncertain ? "unknown"
                                                             : "available"},
                            {"gadget_type", s.gadgetType},
                            {"hypercharge_type", s.hyperType},
                            {"player_health", s.playerHealth ? J(*s.playerHealth) : J(nullptr)},
                            {"health_confidence", s.playerHealth ? J(s.healthConfidence) : J(nullptr)},
                            {"gem_game", s.gemGame},
                            {"gem_lead", s.gemLead},
                            {"gem_source", s.gemSource},
                            {"gem_score", s.gems ? J(*s.gems) : J(nullptr)},
                            {"enemy_goal", s.enemyGoal ? xy(*s.enemyGoal) : J(nullptr)},
                            {"waited_for_ammo", d.waitedForAmmo},
                            {"own_goal", s.ownGoal ? xy(*s.ownGoal) : J(nullptr)},
                            {"terrain_size", {s.terrain.cols, s.terrain.rows}},
                            {"terrain_sha256", s.terrain.empty() ? J(nullptr) : J(s.terrainDigest())},
                            {"water_pixels", countTile(Tile::water)},
                            {"bush_pixels", countTile(Tile::bush)},
                            {"gas_pixels", countTile(Tile::gas)},
                            {"gas", xy(s.gas)},
                            {"attack_range_px", info.at("attack_range")},
                            {"super_range_px", info.at("super_range")},
                            {"super_ready", s.super},
                            {"gadget_ready", s.gadget},
                            {"hypercharge_ready", s.hyper},
                            {"camera_shift", xy(shift)},
                            {"timing_ms", s.timing}};
}
} // namespace

J replayTrace(const J &content, const J &cfg, bool step) {
    fields(content, {"frames", "diagnostics", "brawler", "style", "max_age_ms"});
    check(content.contains("frames"), "missing frames array");
    check(!content.contains("brawler") || content.at("brawler").is_string(), "brawler must be a string");
    check(!content.contains("style") || content.at("style").is_string(), "style must be a string");
    auto &frames = content.at("frames");
    check(frames.is_array() && !frames.empty() && frames.size() <= 50000,
          "frames must contain 1..50000 samples");
    const auto &opts = cfg.at("native");
    const bool diagnostics = flag(content, "diagnostics");
    const double maxAge =
        (content.contains("max_age_ms") ? number(content.at("max_age_ms"), 25, 500, "max_age_ms")
                                        : opts.value("max_age_ms", 180.)) /
        1000.;
    const string name = content.value("brawler", "shelly");
    const string style = content.value("style", cfg.at("bot").at("current_playstyle").get<string>());
    check(leaf(style) && style.ends_with(".pyla") &&
              fs::is_regular_file(fs::path("playstyles") / path8(style)),
          "Invalid playstyle '" + style + "'");
    const auto script = parseStyle(style, read(fs::path("playstyles") / path8(style)));
    const auto catalog = load("cfg/brawlers_info.json");
    check(catalog.contains(name), "unknown brawler '" + name + "'");
    const auto &info = catalog.at(name);
    J data = {{"queue", J::array({J{{"brawler", name}, {"wins", 0}, {"push_until", 3}, {"type", "wins"}}})},
              {"history", J::array()}};
    std::unique_ptr<Vision> vision;
    Brain brain;
    Flow flow;
    InputTimeline timeline(cfg.at("buttons"), maxAge);
    MotionStats stats;
    cv::Mat background;
    J result = J::array(), events = J::array();
    int kicks = 0, clearances = 0, downs = 0, ups = 0;
    EventSink record = [&](const Event &e) {
        J event = {
            {"id", e.pointer}, {"action", e.action}, {"pos", xy(e.point)}, {"time", e.due}, {"text", e.text}};
        if (e.keycode)
            event["keycode"] = e.keycode;
        if (e.kick && e.action == 1) {
            ++kicks;
            clearances += e.clearance;
            event["kick"] = true;
        }
        downs += e.pointer == 1 && e.action == 0;
        ups += e.pointer == 1 && e.action == 1;
        events.push_back(std::move(event));
    };
    double time = -1, lastReceived = -1;
    uint64_t generation = 0;
    std::optional<uint64_t> frame;
    int dropped = 0, stale = 0;
    bool paused = false, stopped = false;
    const auto advance = [&](double until) {
        while (timeline.nextWake() < until)
            timeline.tick(timeline.nextWake(), generation, record);
    };
    const auto reset = [&](double t) {
        timeline.clear(t, record);
        brain = {};
        flow = {};
        stats.reset();
        background.release();
        vision.reset();
        frame.reset();
        lastReceived = -1;
    };
    for (size_t index = 0; index < frames.size(); ++index)
        try {
            const auto &f = frames[index];
            auto sample = parseSample(f, generation);
            const double t = sample.time;
            check(t > time, "t must increase strictly");
            const auto dt = time < 0 ? 0 : t - time;
            time = t;
            const double age = sample.delay + sample.sendDelay;
            const double received = t - age;
            Decision d;
            auto &s = sample.scene;
            const auto touchesBefore = events.size();
            advance(t);
            brain.syncCharge(timeline.interruptedCharge);
            if (sample.generation > generation) {
                generation = sample.generation;
                reset(t);
            }
            const auto &event = sample.event;
            if (sample.generation < generation || (sample.frame && frame && *sample.frame <= *frame)) {
                d.reason = "old frame";
                ++stale;
            } else if (!event.empty()) {
                d.reason = event;
                if (event == "drop")
                    ++dropped;
                else {
                    if (event == "pause")
                        paused = true;
                    if (event == "resume")
                        paused = false;
                    if (event == "stop")
                        stopped = true;
                    if (!f.contains("generation") && event != "freeze")
                        ++generation;
                    reset(t);
                }
            } else if (paused || stopped) {
                d.reason = stopped ? "stopped" : "paused";
            } else if (age > maxAge + 1e-9 || received <= lastReceived) {
                ++stale;
                d.reason = "stale frame";
                if (received > lastReceived && sample.delay > maxAge + 1e-9 && sample.image.empty()) {
                    d = flow.expire(brain, s, received);
                    timeline.submit(d, received, generation, t, generation, record);
                    if (d.input == InputIntent::release)
                        stats.reset();
                }
            } else {
                check(received >= 0, "delay exceeds virtual timestamp");
                if (sample.frame)
                    frame = sample.frame;
                lastReceived = received;
                if (!sample.image.empty()) {
                    if (!vision)
                        vision = std::make_unique<Vision>(cfg);
                    const auto rgb = picture(sample.image);
                    s = vision->run(rgb, received);
                    if (!f.contains("camera_shift") && opts.value("camera_compensation", false))
                        sample.shift = updateCamera(background, rgb, s);
                } else
                    background.release();
                const auto prior = data.at("history").size();
                d = flow.process(s, received, data, cfg, true);
                flow.review.apply(s);
                if (data["history"].size() > prior) {
                    auto &entry = data["history"].back();
                    entry["date_time"] = nullptr;
                    entry["replay_s"] = received;
                    entry["playstyle_name"] = style;
                }
                if (flow.state == "match" && s.get("player")) {
                    d = brain.decide(s, received, script, name, info, opts, sample.shift, sample.delay);
                    brain.recoverMovement(s, d, received, sample.shift);
                    flow.review.measure(s, d, received, sample.shift, brain.projectileTracks);
                    flow.review.assess(s, d, received);
                    stats.add(d, s, sample, dt);
                } else {
                    flow.interrupt(brain, s, received, d);
                    stats.reset();
                }
                const int prevUps = ups;
                timeline.submit(d, received, generation, t, generation, record);
                if (len(d.move) > 1 && ups > prevUps) {
                    if (d.regrabMovement && d.stationary)
                        ++stats.retries;
                    else
                        ++stats.unnecessary;
                }
            }
            timeline.tick(t, generation, record);
            brain.syncCharge(timeline.interruptedCharge);
            auto detail = d.json();
            detail["t"] = t;
            detail["state"] = flow.state;
            detail["hits"] = s.units.size();
            detail["holding"] = brain.hold >= 0;
            detail["attack_guard"] = d.protectAttack;
            detail["cancel_kick"] = d.cancelKick;
            detail["regrab_movement"] = d.regrabMovement;
            const bool held = timeline.controls.active.contains(1);
            const bool pending =
                std::ranges::any_of(timeline.controls.pending, [](const Event &e) { return e.pointer == 1; });
            stats.heldStill += held && d.stationary;
            detail["joystick_held"] = held;
            detail["joystick_pending"] = pending;
            detail["touch_range"] = J::array({touchesBefore, events.size()});
            detail["movement_status"] = d.regrabMovement && pending      ? "reacquiring"
                                        : d.input == InputIntent::bridge ? "hud gap"
                                        : d.reason.starts_with("stale") || d.reason == "old frame" ? "expired"
                                        : d.reason == "no safe route"                              ? "blocked"
                                        : d.healing && len(d.move) <= 1 ? "healing pause"
                                        : held && d.stationary          ? "stationary with joystick"
                                        : held                          ? "joystick held"
                                        : pending                       ? "pending"
                                                                        : "released";
            detail["healing"] = d.healing;
            detail["generation"] = generation;
            detail["age_ms"] = age * 1000;
            detail["waited_for_ammo"] = d.waitedForAmmo;
            detail["reload_limited"] = d.limitedByReload;
            if (diagnostics)
                diagnostic(detail, s, d, info, sample.shift);
            if (step) {
                std::cout << detail.dump() << std::endl;
                std::cin.get();
            }
            result.push_back(std::move(detail));
        } catch (const std::exception &e) {
            throw runtime_error("frames[" + std::to_string(index) + "]: " + e.what());
        }
    advance(time + .1);
    timeline.clear(time + .1, record);
    auto metrics = stats.json();
    metrics["dropped"] = dropped;
    metrics["stale"] = stale;
    metrics["touches"] = events.size();
    metrics["movement_presses"] = downs;
    metrics["movement_releases"] = ups;
    metrics["unnecessary_release_fraction"] = ups ? double(stats.unnecessary) / ups : 0.;
    metrics["movement_timeouts"] = timeline.timeouts;
    metrics["ball_kicks"] = kicks;
    metrics["ball_clearances"] = clearances;
    J out = {{"frames", std::move(result)},   {"touches", std::move(events)}, {"metrics", metrics},
             {"history", data.at("history")}, {"queue", data.at("queue")},    {"live", false}};
    if (vision)
        out["provider_selection"] = vision->selection;
    return out;
}
J replay(fs::path file, const J &cfg, bool step) {
    try {
        return replayTrace(load(file), cfg, step);
    } catch (const std::exception &e) {
        throw runtime_error(utf(file) + ": " + e.what());
    }
}
namespace {
bool equivalent(const J &a, const J &b) {
    if (a.is_number() && b.is_number())
        return std::abs(a.get<double>() - b.get<double>()) <= 1e-6;
    if (a.type() != b.type() || a.size() != b.size())
        return false;
    if (a.is_array()) {
        for (size_t k = 0; k < a.size(); k++)
            if (!equivalent(a.at(k), b.at(k)))
                return false;
        return true;
    }
    if (a.is_object()) {
        for (const auto &[key, val] : a.items())
            if (!b.contains(key) || !equivalent(val, b.at(key)))
                return false;
        return true;
    }
    return a == b;
}
bool sameObservation(const J &expected, const J &actual) {
    if (expected.is_object() && actual.is_object()) {
        for (auto &[key, value] : expected.items()) {
            if (key == "timing_ms")
                continue;
            if (!actual.contains(key) || !sameObservation(value, actual.at(key)))
                return false;
        }
        return true;
    }
    if (expected.is_array() && actual.is_array()) {
        if (expected.size() != actual.size())
            return false;
        for (size_t i = 0; i < expected.size(); ++i)
            if (!sameObservation(expected[i], actual[i]))
                return false;
        return true;
    }
    return equivalent(expected, actual);
}
} // namespace
J compareReplay(const J &reference, const J &actual) {
    J result = {{"equal", true}};
    size_t observed = 0, changedObservations = 0;
    J firstObservation = nullptr;
    for (string field : {"frames", "touches"}) {
        const auto &left = reference.at(field);
        const auto &right = actual.at(field);
        check(left.is_array() && right.is_array(), "expected --replay output with frames and touches");
        J first = nullptr;
        size_t changed = 0;
        for (size_t i = 0; i < std::max(left.size(), right.size()); ++i) {
            bool mismatch = i >= left.size() || i >= right.size();
            if (!mismatch && field == "frames") {
                if (left[i].contains("perception")) {
                    ++observed;
                    if (!right[i].contains("perception") ||
                        !sameObservation(left[i].at("perception"), right[i].at("perception"))) {
                        if (!changedObservations)
                            firstObservation = i;
                        ++changedObservations;
                    }
                }
                for (auto key : {"t", "state", "target", "move", "aim", "super_aim", "actions", "reason",
                                 "holding", "healing", "menu_tap"})
                    if (!equivalent(left.at(i).at(key), right.at(i).at(key))) {
                        mismatch = true;
                        break;
                    }
                for (auto key : {"attack_guard", "cancel_kick", "waited_for_ammo", "reload_limited",
                                 "generation", "regrab_movement", "touch_range",
                                 "movement_status", "joystick_held", "joystick_pending"})
                    if (left[i].contains(key) && right[i].contains(key) &&
                        !equivalent(left[i].at(key), right[i].at(key)))
                        mismatch = true;
            } else if (!mismatch)
                mismatch = !equivalent(left.at(i), right.at(i));
            if (mismatch) {
                if (first.is_null())
                    first = i;
                ++changed;
            }
        }
        result[field] = {
            {"changed", changed}, {"first", first}, {"expected", left.size()}, {"actual", right.size()}};
        if (changed)
            result["equal"] = false;
    }
    result["observations"] = {
        {"compared", observed}, {"changed", changedObservations}, {"first", firstObservation}};
    if (changedObservations)
        result["equal"] = false;
    if (reference.contains("history") && actual.contains("history")) {
        const auto placements = [](const J &history) {
            J rows = J::array();
            for (const auto &row : history)
                rows.push_back(
                    {row.value("screen", ""), row.value("place", J(nullptr)), row.value("result", "")});
            return rows;
        };
        const bool same = placements(reference.at("history")) == placements(actual.at("history"));
        result["results_equal"] = same;
        if (!same)
            result["equal"] = false;
    }
    return result;
}
