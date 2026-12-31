#pragma once
#include "core.hpp"

struct BattleClip {
    struct Frame {
        double time;
        J state;
        vector<uchar> jpg;
    };
    std::deque<Frame> frames;
    fs::path lastReview;
    void revise(const J &result) {
        if (lastReview.empty() || !frames.empty() || !fs::exists(lastReview))
            return;
        auto review = load(lastReview);
        review["match"] = result;
        writeFile(lastReview, review.dump());
    }
    void sample(const cv::Mat &rgb, const Scene &scene, const Decision &d, double t) {
        if (!scene.mode.ends_with("showdown") || !scene.battleHud || !scene.get("player"))
            return;
        if (!frames.empty() && t - frames.back().time < .24)
            return;
        while (!frames.empty() && t - frames.front().time > 10)
            frames.pop_front();
        cv::Mat scaled;
        cv::resize(rgb, scaled, {800, 450}, 0, 0, cv::INTER_LINEAR);
        cv::cvtColor(scaled, scaled, cv::COLOR_RGB2BGR);
        Frame frame{t, {{"decision", d.json()}, {"mode", scene.mode}, {"remaining", scene.remaining},
                        {"hp", scene.playerHealth ? J(*scene.playerHealth) : J(nullptr)},
                        {"ammo_empty", scene.ammoEmpty}, {"gas", xy(scene.gas)},
                        {"missiles", scene.projectiles.size()}, {"hazards", scene.activeHazards.size()}}};
        if (cv::imencode(".jpg", scaled, frame.jpg, {cv::IMWRITE_JPEG_QUALITY, 78})) {
            lastReview.clear();
            frames.push_back(std::move(frame));
        }
    }
    void save(const fs::path &root, const J &result) {
        if (frames.empty())
            return;
        const auto dir = root / "training" / std::to_string(int64_t(epoch() * 1000));
        fs::create_directories(dir);
        J timeline = J::array();
        for (auto &frame : frames) {
            const string file = std::to_string(timeline.size()) + ".jpg";
            frame.state["t"] = frame.time - frames.back().time;
            frame.state["image"] = file;
            std::ofstream out(dir / file, std::ios::binary);
            out.exceptions(std::ios::failbit | std::ios::badbit);
            out.write(reinterpret_cast<const char *>(frame.jpg.data()), frame.jpg.size());
            timeline.push_back(std::move(frame.state));
        }
        const auto file = dir / "review.json";
        writeFile(file, J{{"match", result}, {"frames", timeline}}.dump());
        lastReview = file;
        frames.clear();
    }
};
