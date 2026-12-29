#include "core.hpp"
#include <psapi.h>

namespace {
double percentile(const vector<double> &sorted, int percent) {
    return sorted.at((sorted.size() * percent + 99) / 100 - 1);
}

J distribution(vector<double> &values) {
    std::ranges::sort(values);
    return J::array({percentile(values, 50), percentile(values, 95), percentile(values, 99)});
}

J fingerprint(const Scene &scene) {
    J units = J::array();
    for (auto &u : scene.units)
        units.push_back({u.kind, xy(u.p), u.confidence, u.visibility});
    auto mask = scene.terrain.isContinuous() ? scene.terrain : scene.terrain.clone();
    return {{"units", units},
            {"mask_size", {mask.cols, mask.rows}},
            {"mask_sha256", hash256(string(reinterpret_cast<const char *>(mask.data), mask.total()))},
            {"projectiles", scene.projectiles.size()},
            {"player_health", scene.playerHealth ? J(*scene.playerHealth) : J(nullptr)},
            {"ammo_empty", scene.ammoEmpty},
            {"ball_game", scene.ballGame},
            {"carrying_ball", scene.carryingBall}};
}
} // namespace

J benchmark(const J &cfg, int loops) {
    check(loops > 0 && loops <= 10000, "Invalid benchmark loop count");
    const auto rgb = picture("docs/debug_view.png");
    auto copy = cfg;
    copy["bot"]["entity_detection_confidence"] = .5;
    auto &options = copy.at("native");
    options["pathfinding"] = options["camera_compensation"] = true;
    const auto start = now();
    Vision vision(copy);
    auto first = vision.run(rgb, 0, true);
    const double cold = (now() - start) * 1000;
    check(first.get("player") && first.battleHud && !first.terrain.empty(),
          "Benchmark needs a visible match");
    J counts = J::object();
    for (auto &u : first.units)
        counts[u.kind] = counts.value(u.kind, 0) + 1;
    const auto observed = fingerprint(first);
    const auto maxAge = inputAgeLimitMs(options, vision.providers);
    const auto fighter = load("cfg/brawlers_info.json").at("shelly");
    const Script style{"universal_smart.pyla"};
    const Transform transform{rgb.cols, rgb.rows};
    Scene trap;
    trap.terrain = cv::Mat1b::zeros(360, 640);
    for (cv::Rect r : {cv::Rect(247, 135, 124, 11), {247, 215, 124, 11}, {360, 144, 11, 72}})
        trap.terrain(r).setTo(int(Tile::wall));

    J runs = J::array(), pipelines = J::array();
    std::map<string, vector<double>> stages;
    cv::Mat background;
    Brain brain;
    int eventFrames = 0, stale = 0, sequence = 0;
    size_t bytes = 0;
    const auto measure = [&](bool record) {
        const double t = ++sequence * .1;
        InputTimeline input(copy.at("buttons"), maxAge * .001);
        double firstPacket = 0;
        size_t sent = 0;
        const EventSink sink = [&](const Event &e) {
            sent += packet(e, transform).size();
            if (!firstPacket)
                firstPacket = now();
        };
        const double begin = now();
        auto s = vision.run(rgb, t, true);
        const double perceived = now();
        const auto shift = updateCamera(background, rgb, s);
        const double camera = now();
        auto decision = brain.decide(s, t, style, "shelly", fighter, options, shift, camera - begin);
        brain.recoverMovement(s, decision, t, shift);
        const double decided = now();
        input.submit(decision, begin, 0, decided, 0, sink);
        const double done = now();
        // Keep the synthetic blocked-path probe outside the captured-frame latency.
        const auto probe = route(trap, {960, 540}, {480, 0});
        const double planned = now();
        check(probe.x < 0 && s.get("player") && !s.terrain.empty(), "Missing benchmark stage");
        const double wall = (perceived - begin) * 1000, pipeline = (done - begin) * 1000;
        if (record) {
            for (auto &[key, ms] : s.timing.items())
                stages[key].push_back(ms.get<double>());
            stages["camera_ms"].push_back((camera - perceived) * 1000);
            stages["decision_ms"].push_back((decided - camera) * 1000);
            stages["input_ms"].push_back((done - decided) * 1000);
            stages["pipeline_ms"].push_back(pipeline);
            stages["route_probe_ms"].push_back((planned - done) * 1000);
            if (firstPacket) {
                ++eventFrames;
                stages["to_first_packet_ms"].push_back((firstPacket - begin) * 1000);
            }
            stale += input.rejected;
            bytes += sent;
        }
        input.clear(done, sink);
        return std::pair{wall, pipeline};
    };
    constexpr int warmup = 10;
    for (int k = 0; k < warmup; ++k)
        measure(false);
    for (int r = 0; r < 3; ++r) {
        vector<double> samples, full;
        for (int k = 0; k < loops; ++k) {
            const auto [wall, pipeline] = measure(true);
            samples.push_back(wall);
            full.push_back(pipeline);
        }
        runs.push_back(distribution(samples));
        pipelines.push_back(distribution(full));
    }
    J medians = J::object(), quantiles = J::object();
    for (auto &[key, values] : stages) {
        auto q = distribution(values);
        medians[key] = q[0];
        quantiles[key] = {{"p50", q[0]}, {"p95", q[1]}, {"samples", values.size()}};
    }
    for (auto key : {"prepare_ms", "post_ms", "player_hud_ms", "team_hud_ms", "ball_hud_ms", "projectiles_ms",
                     "projectile_scan_ms", "projectile_wait_ms", "camera_ms", "tileDetector",
                     "mainInGameModel", "route_probe_ms", "decision_ms", "input_ms"})
        check(stages[key].size() == 3 * loops, "Skipped benchmark stage: " + string(key));
    PROCESS_MEMORY_COUNTERS pm{};
    GetProcessMemoryInfo(GetCurrentProcess(), &pm, sizeof(pm));
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    return {{"source", "docs/debug_view.png"},
            {"provider", vision.providers},
            {"selection", vision.selection},
            {"ui", true},
            {"live", false},
            {"cold_ms", cold},
            {"counts", counts},
            {"observed", observed},
            {"warmup", warmup},
            {"loops", loops},
            {"runs", runs},
            {"pipeline_runs", pipelines},
            {"median_ms", medians},
            {"stages_ms", quantiles},
            {"input",
             {{"transport", "memory"},
              {"max_age_ms", maxAge},
              {"frames_with_packets", eventFrames},
              {"stale_frames", stale},
              {"packet_bytes", bytes}}},
            {"handles", handles},
            {"peak_mib", pm.PeakWorkingSetSize / 1048576.},
            {"rss_mib", pm.WorkingSetSize / 1048576.}};
}
