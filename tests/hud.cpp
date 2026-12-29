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
}
