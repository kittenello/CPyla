#pragma once
#include "common.hpp"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>
#include <random>
#include <queue>
#include <span>
using V = cv::Point2d;
inline double len(V p) {
    return std::hypot(p.x, p.y);
}
inline V norm(V p, double radius = 100) {
    return len(p) > 1e-8 ? p * (radius / len(p)) : V();
}
inline V vec(const J &j) {
    return {j.at(0).get<double>(), j.at(1).get<double>()};
}
inline J xy(V v) {
    return J::array({v.x, v.y});
}
struct Transform {
    int width, height, left = 0, top = 0, rotation = 0;
    V screen(V p) const;
    V game(V p) const;
};
struct Object {
    string kind;
    V p;
    cv::Rect2d box;
    double confidence = 1, visibility = 1;
    int id = 0;
    V velocity{};
    double seen = 0;
    std::optional<double> health;
    bool gemCarrier = false;
    std::optional<double> rememberedHealth;
    double healthSeen = -1;
    bool ambiguousHealth = false;
    string identity;
    double danger = 0;
    bool predictable = true;
    int cubes = -1;
    double cubeAt = -1;
    double reach = 0, lastVolley = -1, ammoEstimate = 3, refillAt = -1;
    bool reloading = false;
    string appearance;
    std::optional<V> healthBar;
    int matches = 0;
    bool shielded = false, bubble = false, invulnerable = false;
    double lastVisibleConfidence = 0;
};
enum class Tile : uint8_t {
    ground = 0,
    wall = 1,
    bush = 2,
    ropeFence = 3,
    water = 4,
    outOfBounds = 5,
    indestructibleWall = 6,
    jumpPad = 7,
    teleport = 8,
    healPad = 9,
    speed = 10,
    slow = 11,
    damage = 12,
    fragile = 13,
    gas = 14,
    unknown = 255
};
struct Hazard {
    V point;
    double radius, confidence, lifetime, seen = 0;
    string kind;
};
enum class Ownership { neutral, ally, enemy };
struct Objective {
    V point;
    Ownership owner = Ownership::neutral;
    double confidence = 0, radius = 0;
    bool confirmed = false;
    bool reliable() const { return confirmed && confidence >= .75; }
};
enum class ProjectileSide { unknown, enemy, ally };
struct ProjectileObservation {
    V point{}, axis{};
    ProjectileSide side = ProjectileSide::unknown;
};
int readLobbyTrophies(const cv::Mat &rgb);
struct Scene {
    static constexpr int belowTwo = -2;
    int lobbyTrophies = -1, resultTrophies = -1, winStreak = -1, streakBonus = -1;
    bool resultPanel = false;
    vector<Object> units;
    vector<ProjectileObservation> projectiles;
    vector<Hazard> hazards, activeHazards;
    vector<Objective> safes, zones;
    bool cameraReliable = true, partialTerrain = false;
    string mapId;
    int rememberedTiles = 0;
    std::map<string, int> planBias;
    cv::Mat1b terrain;
    cv::Mat preview;
    bool gadget = false, super = false, hyper = false;
    bool battleHud = true;
    int lineup = 0, identified = 0;
    bool centeredMovement = false;
    bool movementHud = false;
    bool ammoEmpty = false;
    bool ammoUncertain = false;
    string gadgetType, hyperType;
    std::optional<double> playerHealth;
    double healthConfidence = 1;
    bool ballGame = false, carryingBall = false;
    int fallen = 0, remaining = -1, resultPlace = 0;
    int caution = 0;
    double aimScale = 1, measuredSpeed = 0;
    bool gemGame = false, gemLead = false;
    string gemSource;
    std::optional<std::array<int, 2>> gems;
    V gas{};
    string state = "unknown";
    string mode;
    std::optional<V> menuPoint, ownGoal, enemyGoal;
    J timing = J::object();
    bool nearTile(V point, Tile tile, double radius = 18) const;
    Tile tileAt(V point) const;
    string terrainDigest() const;
    bool hazardous(V a, V b, double radius = 22) const;
    bool headsToGoal(V from, V step) const;
    V gasDirection(V player) const;
    bool blocked(V a, V b, bool shot = false, double radius = 22, bool avoidGas = true) const;
    const Object *get(string kind) const {
        for (auto &u : units)
            if (u.kind == kind)
                return &u;
        return nullptr;
    }
};
struct ObjectivePlan {
    const Object *defendAgainst = nullptr;
    std::optional<V> aim;
    V move{};
    string reason;
};
ObjectivePlan planObjective(const Scene &scene, V from, double range, bool indirect);
struct Lineup {
    vector<cv::Mat> names;
    vector<string> roster;
    double last = -1;
    int reads = 0;
    bool inspect(const cv::Mat &rgb, Scene &scene, double t);
    void identify(const cv::Mat &rgb, Scene &scene) const;
};
struct Vision {
    struct Impl;
    std::shared_ptr<Impl> impl;
    J providers = J::object(), selection = J::object();
    explicit Vision(const J &settings);
    Scene run(const cv::Mat &rgb, double t, bool ui = true);
  private:
    Scene runFrame(const cv::Mat &rgb, double t, bool ui);
};
cv::Mat picture(fs::path path);
void readPlayerHud(const cv::Mat &rgb, V player, Scene &scene);
void readThreats(const cv::Mat &rgb, Scene &scene, V player);
bool hasBrawlerResult(const cv::Mat &screen);
void readShowdownHud(const cv::Mat &rgb, Scene &scene);
void readTeamHealth(const cv::Mat &rgb, Scene &scene, V player);
void readBallHud(const cv::Mat &rgb, Scene &scene);
void readGemHud(const cv::Mat &rgb, Scene &scene, V player);
void associateGemMarkers(Scene &scene, const vector<V> &markers);
V estimateCamera(const cv::Mat &before, const cv::Mat &after, const Scene &scene, bool *reliable = nullptr);
V updateCamera(cv::Mat &background, const cv::Mat &rgb, Scene &scene);
struct LocalMap {
    vector<Hazard> active;
    cv::Mat1b previous;
    double seen = -1;
    string mapId;
    void update(Scene &scene, V camera, double t);
};
struct Tracker {
    vector<Object> last;
    int next = 1;
    double seenAt = -1;
    void update(Scene &, double, bool smooth, V shift = {},
                std::span<const ProjectileObservation *> inferred = {});
};
std::optional<V> intercept(V pos, V velocity, double speed, double latency, double range);
V route(const Scene &, V from, V desired);
struct Script {
    string name;
    J metadata;
    vector<string> commands;
};
Script parseStyle(string filename, string content);
enum class InputIntent { apply, release, bridge, discard };
struct Decision {
    V move{}, aim{}, superAim{};
    int target = 0;
    vector<string> actions;
    string reason;
    bool waitedForAmmo = false;
    bool limitedByReload = false;
    bool healing = false;
    bool protectAttack = false;
    bool cancelKick = false;
    bool regrabMovement = false;
    bool stationary = false;
    double chargeLimit = 0;
    InputIntent input = InputIntent::apply;
    std::optional<V> menuTap;
    int estimatedAttacks = 0;
    int predictedAttackers = 0, pathsEvaluated = 0;
    double survivalSeconds = -1, killSeconds = -1, aimCorrection = 0;
    string enemyStyle, strategy, role, matchup;
    int escapeRoutes = -1;
    double localDanger = 0;
    double damageFraction = 0, flight = 0;
    bool bushShot = false;
    bool groundTargeted = false;
    J json() const {
        return J{{"move", xy(move)},
                 {"aim", xy(aim)},
                 {"super_aim", xy(superAim)},
                 {"target", target},
                 {"strategy", strategy},
                 {"role", role},
                 {"matchup", matchup},
                 {"escape_routes", escapeRoutes},
                 {"local_danger", localDanger},
                 {"predicted_attackers", predictedAttackers},
                 {"paths_evaluated", pathsEvaluated},
                 {"survival_s", survivalSeconds >= 0 ? J(survivalSeconds) : J(nullptr)},
                 {"kill_s", killSeconds >= 0 ? J(killSeconds) : J(nullptr)},
                 {"enemy_style", enemyStyle.empty() ? J(nullptr) : J(enemyStyle)},
                 {"aim_correction_px", aimCorrection},
                 {"estimated_attacks", estimatedAttacks ? J(estimatedAttacks) : J(nullptr)},
                 {"damage_fraction", damageFraction > 0 ? J(damageFraction) : J(nullptr)},
                 {"actions", actions},
                 {"reason", reason},
                 {"menu_tap", menuTap ? xy(*menuTap) : J(nullptr)}};
    }
};
struct CombatForecast {
    struct Opponent {
        double first = -1, seen = -1, pressure = 0, volley = -1, shot = -1, response = 0, lateral = 0;
        int reactions = 0;
    };
    std::map<int, Opponent> opponents;
    double health = -1, healthAt = -1, hurtAt = -1, damageRate = 0;
    double baitAt = -10;
    int baitTarget = 0;
    V baitStep{}, evasion{};
    double evasionUntil = -1;
    void observe(const Scene &, const Object &, double, Decision &);
    void fired(const Object &, V, double);
    double correction(const Object &, double) const;
    void choose(const Scene &, const Object &, const Object &, double, double, Decision &);
};
struct BattleStrategy {
    struct Contact {
        V position{}, velocity{};
        double seen = -1, reach = 0;
        string identity;
    };
    std::map<int, Contact> contacts;
    std::array<float, 32 * 18> danger{};
    V shift{}, plannedMove{};
    double heatAt = -1, plannedAt = -1, maneuverAt = -10, hiddenAt = -1, lastSeen = -1;
    int focus = 0, maneuverTarget = 0, flank = 1, focusedAllyTarget = 0, routes = -1;
    string plan, maneuver;
    void observe(const Scene &, const Object &, V, double, double, Decision &);
    double risk(V) const;
    void evaluate(const Scene &, const Object &, const Object &, double, double, bool, const CombatForecast &,
                  Decision &);
    void move(const Scene &, const Object &, const Object *, const Object *, double, double, Decision &,
              V priorCourse = {});
    bool rescue(const Scene &, const Object &, const Object &, const Object &, double, Decision &) const;
};
struct Brain {
    BattleStrategy strategy;
    CombatForecast forecast;
    enum class CombatMotion { strafe, approach, retreat };
    struct ProjectileTrack {
        ProjectileObservation sample;
        V velocity{};
        int observations = 1;
        bool fromEnemy = false;
        bool fromAlly = false;
    };
    struct DamageHistory {
        int target = 0, samples = 0, ownCubes = -1, enemyCubes = -1;
        double fired = -1, before = 0, distance = 0, lastHit = -1, damage = 0, interval = 0;
        string fighter;
    } damageHistory;
    Tracker tracks;
    LocalMap map;
    vector<ProjectileTrack> projectileTracks;
    double projectileAt = -1, evadeUntil = 0;
    V evadeDirection{};
    bool healing = false;
    double healthSeen = -1, recoveryAt = -1, weakLowAt = -1;
    V retreatDirection{};
    double retreatAt = -1;
    double ballHeldUntil = -1, kickAt = -1, superAt = -1;
    double goalSeen = -1, ballModeUntil = -1, pickupUntil = -1;
    std::optional<V> ballGoal;
    std::optional<V> scoringGoal;
    double scoringGoalSeen = -1;
    double gemAt = -1, leadAt = -1;
    V kickAim{};
    double kickRange = 0;
    bool goalShot = false;
    double hold = -1, attackAt = -1, gadgetAt = -1, hyperAt = -1, watchSince = -1, escapeUntil = 0;
    V watchOrigin{}, travel{}, escape{}, detour{}, detourIntent{};
    double detourUntil = 0;
    V exploration{}, patrolDirection{};
    double patrolUntil = -1, coverSince = -1;
    double exploreUntil = 0, lastActive = -1;
    double protectUntil = -1;
    int bannerFrames = 0;
    double firstActive = -1, nextMovementRetry = -1;
    double motionSince = -1, centeredSince = -1;
    V motionOrigin{}, lastPosition{}, lastDirection{};
    bool motionAccepted = false;
    V heading{};
    double headingAt = -1;
    CombatMotion combatMotion = CombatMotion::strafe;
    int strafeSide = 1;
    int target = 0;
    std::mt19937 rng{41};
    void syncCharge(double interrupted) {
        if (hold >= 0 && hold == interrupted)
            hold = -1;
    }
    void suspend(double t, bool inMatch);
    void recoverMovement(const Scene &, Decision &, double t, V camera = {});
    V evadeProjectiles(const Scene &, const Object &player, V preferred, double t, V camera, double frameAge);
    Decision playBall(const Scene &, const Object &player, double t);
    bool crossesOwnGoal(V from, V direction) const;
    bool unsafeKick(const Scene &scene, V from, double t) const;
    Decision decide(Scene &s, double t, const Script &, const string &name, const J &info, const J &opts,
                    V camera = {}, double frameAge = 0);
};
struct InputCalibration {
    double centeredAt = -1, sampled = -1, milliseconds = 0;
    int count = 0;
    void observe(double sent, double received, bool battle, bool centered) {
        if (!battle) {
            centeredAt = -1;
            return;
        }
        if (centered) {
            centeredAt = received;
            return;
        }
        if (sent <= sampled || centeredAt < 0 || centeredAt > sent || sent - centeredAt > .35)
            return;
        double delay = (received - sent) * 1000;
        if (delay < 12 || delay > 260)
            return;
        sampled = sent;
        milliseconds = count ? .75 * milliseconds + .25 * delay : delay;
        ++count;
    }
};
struct Frame {
    uint64_t id = 0, generation = 0;
    double received = 0, decoded = 0;
    int64_t pts = 0;
    cv::Mat rgb;
    string serial;
    double interruptedCharge = -1;
    double dragSent = -1;
};
struct Event {
    int pointer, action;
    V point;
    double due;
    string text;
    int keycode = 0;
    bool kick = false;
    bool clearance = false;
    bool bushShot = false;
};
struct Controls {
    enum class Attack { none, shot, charging, cancelling, kick };
    J buttons;
    std::map<int, V> active;
    vector<Event> pending;
    Attack attack = Attack::none;
    double chargeDeadline = -1;
    void cancelAttack(double t, bool immediate);
    void guard(const Decision &d, double t);
    void apply(const Decision &, double);
    void release(double, bool keepMovement = false);
    void flush(double, const std::function<void(const Event &)> &);
};
using EventSink = std::function<void(const Event &)>;
int inputAgeLimitMs(const J &options, const J &providers);
struct InputTimeline {
    Controls controls;
    const double maxAge;
    uint64_t generation;
    double deadline = -1;
    double lastMove = -1, cadence = 0;
    double chargeSource = -1, interruptedCharge = -1;
    int timeouts = 0, rejected = 0;
    explicit InputTimeline(const J &buttons, double maxAge, uint64_t generation = 0);
    void clear(double t, const EventSink &send);
    double nextWake() const;
    void tick(double t, uint64_t current, const EventSink &send);
    bool submit(const Decision &d, double received, uint64_t source, double t, uint64_t current,
                const EventSink &send);
};
vector<uint8_t> packet(const Event &, Transform);
J devices(int port = 0);
struct GameRecovery {
    double probeAt = 0, deadline = 0, stableSince = -1;
    int misses = 0, attempts = 0;
    bool pending = false;
    bool observe(double t, bool running, bool stalled) {
        probeAt = t + 2;
        misses = running ? 0 : misses + 1;
        if ((running && !stalled) || (!running && misses < 2) || t < deadline)
            return false;
        if (attempts >= 3)
            throw std::logic_error("Game recovery exhausted");
        deadline = t + 12 * (1 << attempts++);
        misses = 0;
        pending = true;
        return true;
    }
    void healthy(double t) {
        misses = 0;
        pending = false;
        if (stableSince < 0)
            stableSince = t;
        if (t - stableSince >= 60)
            attempts = 0;
    }
};
bool gameRunning(const string &serial, const string &package);
void openGame(const string &serial, const string &package, bool restart);
struct Device {
    string serial;
    std::atomic<uint64_t> &generation;
    void run(std::stop_token, const J &, std::function<Decision(Frame &, uint64_t)>,
             std::function<void(const J &)>);
};
J decodeTest(fs::path path, bool gpu);
J chooseModel(string id, fs::path candidate, bool rollback);
J benchmark(const J &, int loops = 100);
J replay(fs::path, const J &, bool step = false);
J replayTrace(const J &content, const J &cfg, bool step = false);
J compareReplay(const J &reference, const J &actual);
J settings(fs::path cfg);
J selfTest(const J &);
struct MatchReview {
    string mode, mapId;
    int caution = 0;
    int hits = 0, misses = 0, shortLeads = 0, longLeads = 0, escapes = 0;
    double aimScale = 1, measuredSpeed = 0, nextEscape = 0;
    double farthestHit = 0;
    vector<double> speeds;
    struct Attempt {
        int target = 0;
        double time = -1, eta = 0, health = 0, distance = 0;
        V origin{}, direction{}, velocity{};
        bool measured = false;
    } shot;
    void measure(const Scene &, const Decision &, double, V, std::span<const Brain::ProjectileTrack>);
    void apply(Scene &) const;
    struct Sample {
        double time;
        bool low, empty, surrounded, gas, close, trapped, hazard, lastTeam;
    };
    vector<Sample> samples;
    struct Outcome {
        string key;
        double time = -1, health = 0, enemyHealth = 0;
        int target = 0;
    } pending;
    std::map<string, int> bias;
    J outcomes = J::object();
    void assess(const Scene &, const Decision &, double);
    void observe(const Scene &, double, const J &, const string &);
    void record(J &, double) const;
};
struct ScoreSample {
    int value = -1, frames = 0;
    double since = 0;
    bool observe(int reading, double t) {
        if (reading == -1 || !frames || reading != value) {
            value = reading;
            since = t;
            frames = 0;
        }
        return reading != -1 && ++frames >= 3 && t - since >= .5;
    }
};
struct Flow {
    MatchReview review;
    string state = "unknown", candidate, lastResult, picked, selecting, resultAction;
    int count = 0, pick = 0, priorPlace = 0;
    double lastClick = -10, matchStart = 0, restUntil = 0;
    double lastBattle = -1, defeatAt = -1;
    bool inMatch = false;
    bool placementUpdated = false, trophiesUpdated = false, trophyGoal = false;
    ScoreSample cups, streak;
    int trophyBaseline = -1;
    double resultSince = -1;
    bool pendingTrophies = false, pendingStreak = false, streakUpdated = false;
    double cardTap = -100, giftSwipe = -100;
    int selectionAttempts = 0;
    Decision process(const Scene &, double, J &, const J &, bool allowMenu);
    Decision expire(Brain &brain, const Scene &scene, double t) const;
    void interrupt(Brain &brain, const Scene &scene, double t, Decision &d) const;
};
struct Service {
    struct Impl;
    std::shared_ptr<Impl> impl;
    explicit Service(fs::path cfg);
    J dispatch(const J &);
    void shutdown();
};
