#include "core.hpp"
#include "spawn_health.hpp"
#include <onnxruntime_cxx_api.h>

cv::Mat picture(fs::path p) {
    auto bytes = read(p, 32 << 20);
    cv::Mat rgb;
    auto bgr = cv::imdecode(cv::Mat(1, int(bytes.size()), CV_8U, bytes.data()), cv::IMREAD_COLOR);
    check(!bgr.empty(), "Invalid image: " + utf(p));
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    return rgb;
}
namespace {
struct Input {
    int w = 0, h = 0, x = 0, y = 0, rw = 0, rh = 0;
    cv::Mat padded;
    cv::Mat channels[3];
    vector<float> data;
    void prepare(const cv::Mat &img, int width, int height) {
        w = width;
        h = height;
        double scale = std::min(double(w) / img.cols, double(h) / img.rows);
        rw = int(std::round(img.cols * scale));
        rh = int(std::round(img.rows * scale));
        x = (w - rw) / 2;
        y = (h - rh) / 2;
        padded.create(h, w, CV_8UC3);
        padded.setTo(cv::Scalar::all(114));
        cv::resize(img, padded(cv::Rect(x, y, rw, rh)), {rw, rh});
        int n = w * h;
        data.resize(3 * n);
        cv::split(padded, channels);
        for (int c = 0; c < 3; c++) {
            cv::Mat plane(h, w, CV_32FC1, data.data() + c * n);
            channels[c].convertTo(plane, CV_32F, 1.f / 255.f);
        }
    }
    V game(double a, double b) const { return {(a - x) * 1920 / rw, (b - y) * 1080 / rh}; }
};
struct Net {
    Ort::Session session{nullptr};
    J meta;
    string provider, warning;
    vector<int64_t> shape;
    std::mutex mutex;
    std::condition_variable cv;
    size_t ticket = 0, current = 0;
    Net(const J &m, string ep, fs::path overrideFile = {}) : meta(m) {
        fs::path file = fs::path("models") / path8(m.at("file"));
        check(leaf(m.at("file")), "Model filename");
        if (!overrideFile.empty())
            file = overrideFile;
        auto bytes = read(file, 128 << 20);
        check(hash256(bytes) == m.at("sha256").get<string>(), "SHA256 mismatch: " + utf(file));
        static Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "CPyla");
        auto create = [&](string p) {
            Ort::SessionOptions opt;
            opt.SetIntraOpNumThreads(p == "cpu" ? 4 : 1);
            opt.SetInterOpNumThreads(1);
            opt.AddConfigEntry("session.intra_op.allow_spinning", "0");
            opt.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
            if (p == "DirectML") {
                opt.DisableMemPattern();
                opt.SetExecutionMode(ORT_SEQUENTIAL);
                using Add = OrtStatus *(ORT_API_CALL *)(OrtSessionOptions *, int);
                auto add = (Add)GetProcAddress(GetModuleHandleW(L"onnxruntime.dll"),
                                               "OrtSessionOptionsAppendExecutionProvider_DML");
                check(add != nullptr, "DirectML not installed");
                Ort::ThrowOnError(add(opt, 0));
            } else if (p == "cuda" || p == "tensorrt") {
                auto available = Ort::GetAvailableProviders();
                auto need = p == "cuda" ? "CUDAExecutionProvider" : "TensorrtExecutionProvider";
                check(std::find(available.begin(), available.end(), need) != available.end(),
                      string(need) + " not installed");
                if (p == "tensorrt") {
                    OrtTensorRTProviderOptions trt{};
                    trt.trt_max_workspace_size = 1ULL << 30;
                    trt.trt_max_partition_iterations = 1000;
                    trt.trt_min_subgraph_size = 1;
                    opt.AppendExecutionProvider_TensorRT(trt);
                }
                opt.AppendExecutionProvider_CUDA(OrtCUDAProviderOptions{});
            } else
                check(p == "cpu", "Unknown provider");
            session = Ort::Session(env, bytes.data(), bytes.size(), opt);
            provider = p;
        };
        if (ep == "auto" || ep == "gpu")
            ep = "DirectML";
        try {
            create(ep);
        } catch (const std::exception &e) {
            if (ep == "cpu")
                throw;
            warning = ep + " -> CPU: " + e.what();
            create("cpu");
        }
        check(session.GetInputCount() == 1 && session.GetOutputCount() == m["outputs"].size(),
              "Tensor count: " + utf(file));
        Ort::AllocatorWithDefaultOptions a;
        for (int i = -1; i < int(session.GetOutputCount()); i++) {
            auto info = i < 0 ? session.GetInputTypeInfo(0) : session.GetOutputTypeInfo(i);
            auto spec = info.GetTensorTypeAndShapeInfo();
            auto name = i < 0 ? session.GetInputNameAllocated(0, a) : session.GetOutputNameAllocated(i, a);
            auto &ref = i < 0 ? m["inputs"][0] : m["outputs"][i];
            auto type = spec.GetElementType();
            check(ref[0] == name.get() && ref[2] == spec.GetShape() &&
                      ((ref[1] == "tensor(float)" && type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) ||
                       (ref[1] == "tensor(uint8)" && type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8)),
                  "Tensor signature: " + utf(file));
            if (i < 0)
                shape = spec.GetShape();
        }
        check(shape == vector<int64_t>{1, 3, 384, 640} || shape == vector<int64_t>{1, 3, 480, 832},
              "Invalid input size");
    }
    vector<Ort::Value> run(Input &i) {
        auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        auto t =
            Ort::Value::CreateTensor<float>(mem, i.data.data(), i.data.size(), shape.data(), shape.size());
        const char *input = "images";
        const char *output[] = {"class_ids", "confidence"};
        if (meta["handler"] == "pose")
            output[0] = "output0";
        std::unique_lock lock(mutex);
        auto id = ticket++;
        cv.wait(lock, [&] { return current == id; });
        lock.unlock();
        auto advance = [&] {
            lock.lock();
            ++current;
            lock.unlock();
            cv.notify_all();
        };
        try {
            auto r = session.Run(Ort::RunOptions{nullptr}, &input, &t, 1, output, session.GetOutputCount());
            advance();
            return r;
        } catch (...) {
            advance();
            throw;
        }
    }
};
fs::path overridePath(const string &hash) {
    check(hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == string::npos, "Invalid digest");
    return local() / "models" / (hash + ".onnx");
}
std::shared_ptr<Net> sharedNet(J m, string ep) {
    fs::path file;
    auto overrides = local() / "models" / "active.json";
    if (fs::exists(overrides)) {
        auto active = load(overrides);
        auto id = m.at("id").get<string>();
        if (active.contains(id)) {
            auto hash = active.at(id).get<string>();
            file = overridePath(hash);
            m["sha256"] = hash;
        }
    }
    static std::mutex guard;
    static std::map<string, std::weak_ptr<Net>> pool;
    lock_guard lock(guard);
    auto &weak = pool[m.at("sha256").get<string>() + ep];
    auto p = weak.lock();
    if (!p) {
        p = std::make_shared<Net>(m, ep, file);
        weak = p;
    }
    return p;
}
void pose(Scene &out, const J &m, const Input &i, Ort::Value &value, double threshold, double t) {
    int nc = int(m.at("classes").size());
    auto shape = value.GetTensorTypeAndShapeInfo().GetShape();
    check(shape.size() == 3 && shape[1] == nc + 7 && shape[2] > 0 && shape[2] <= 20000,
          "Invalid pose layout");
    auto data = value.GetTensorData<float>();
    int n = int(shape[2]);
    vector<Object> rows;
    for (int k = 0; k < n; k++) {
        auto at = [&](int c) { return double(data[n * c + k]); };
        int id = 0;
        for (int j = 1; j < nc; j++)
            if (at(4 + j) > at(4 + id))
                id = j;
        double score = at(4 + id);
        if (!(score >= threshold && score <= 1))
            continue;
        auto lo = i.game(at(0) - at(2) / 2, at(1) - at(3) / 2),
             hi = i.game(at(0) + at(2) / 2, at(1) + at(3) / 2);
        if (!(hi.x > lo.x && hi.y > lo.y && lo.x > -1920 && hi.x < 3840 && lo.y > -1080 && hi.y < 2160))
            continue;
        cv::Rect2d box(lo, hi);
        auto p = i.game(at(nc + 4), at(nc + 5));
        double vis = at(nc + 6);
        if (!(vis >= .45 && box.contains(p))) {
            p = {(lo.x + hi.x) / 2, hi.y - std::min(box.width * .4, box.height * .25)};
            vis = 0;
        }
        rows.push_back({m["classes"].at(std::to_string(id)), p, box, score, vis, 0, {}, t});
    }
    std::stable_sort(rows.begin(), rows.end(), [](auto &a, auto &b) { return a.confidence > b.confidence; });
    for (auto &o : rows) {
        bool keep = true;
        for (auto &u : out.units)
            if (o.kind == u.kind) {
                auto is = (o.box & u.box).area();
                if (is > .6 * (o.box.area() + u.box.area() - is)) {
                    keep = false;
                    break;
                }
            }
        if (keep)
            out.units.push_back(o);
    }
}
void resolveOpposingSpawnables(Scene &scene, const cv::Mat &rgb) {
    const auto readSide = [&](const cv::Rect2d &box) {
        return spawn_health::read(rgb.ptr<std::uint8_t>(), rgb.step, rgb.cols, rgb.rows, box.x / 1920,
                                  box.y / 1080, box.width / 1920, box.height / 1080);
    };
    auto &units = scene.units;
    for (size_t allyIndex = 0; allyIndex < units.size();) {
        if (units[allyIndex].kind != "teammate_spawnable") {
            ++allyIndex;
            continue;
        }
        const auto &ally = units[allyIndex];
        const auto enemy = std::ranges::find_if(units, [&](const Object &other) {
            if (other.kind != "enemy_spawnable" ||
                len(other.p - ally.p) > std::min(ally.box.width, other.box.width) * .15)
                return false;
            const auto intersection = (ally.box & other.box).area();
            return intersection >= .9 * (ally.box.area() + other.box.area() - intersection);
        });
        if (enemy != units.end()) {
            const auto side = readSide(ally.box);
            if (side != spawn_health::Side::unknown && side == readSide(enemy->box)) {
                if (side == spawn_health::Side::enemy) {
                    units.erase(units.begin() + allyIndex);
                    continue;
                }
                if (enemy < units.begin() + allyIndex)
                    --allyIndex;
                units.erase(enemy);
            }
        }
        ++allyIndex;
    }
}
bool joystickRing(const cv::Mat &rgb, V center, bool attack) {
    for (int radius = 90; radius <= 122; ++radius) {
        int matches = 0;
        for (int sample = 0; sample < 32; ++sample) {
            double angle = sample * (2 * CV_PI / 32);
            V direction(std::cos(angle), std::sin(angle));
            const auto chroma = [&](int delta) {
                V p = center + direction * (radius + delta);
                int x = cvRound(p.x), y = cvRound(p.y);
                if (x < 0 || y < 0 || x >= rgb.cols || y >= rgb.rows)
                    return 0.;
                auto color = rgb.at<cv::Vec3b>(y, x);
                double red = color[0] - .5 * (color[1] + color[2]);
                return attack ? red : -red;
            };
            if (chroma(0) > std::max(chroma(-7), chroma(7)) + 8)
                ++matches;
        }
        if (matches >= (attack ? 10 : 8))
            return true;
    }
    return false;
}
bool superControl(const cv::Mat &rgb, V center) {
    const auto sample = [&](V direction, int radius) {
        const auto point = center + direction * radius;
        const int x = cvRound(point.x), y = cvRound(point.y);
        return x >= 0 && y >= 0 && x < rgb.cols && y < rgb.rows ? rgb.at<cv::Vec3b>(y, x) : cv::Vec3b{};
    };
    int blueRim = 0, goldRim = 0, blueSkull = 0, whiteSkull = 0;
    for (int i = 0; i < 32; ++i) {
        const double angle = 2 * CV_PI * i / 32;
        const V direction(std::cos(angle), std::sin(angle));
        const auto inner = sample(direction, 30), outer = sample(direction, 51);
        const int r = inner[0], g = inner[1], b = inner[2];
        blueRim += b >= r + 53 && g >= r + 24 && b >= g + 28 && b >= outer[2] + 25;
        goldRim += r >= 204 && g >= 125 && g >= b + 75;
        for (const int radius : {4, 8, 12}) {
            const auto ink = sample(direction, radius);
            blueSkull += ink[2] >= 167 && ink[1] >= 131 && ink[0] >= 80 && ink[2] >= ink[0] + 40;
            whiteSkull += ink[0] >= 216 && ink[1] >= 201 && ink[2] >= 180;
        }
    }
    return (blueRim >= 16 && blueSkull >= 18) || (goldRim >= 17 && whiteSkull >= 12);
}
std::optional<V> lobbyPlayButton(const cv::Mat &rgb) {
    cv::Mat resized, hsv, mask, labels, stats, centers;
    cv::resize(rgb, resized, {960, 540}, 0, 0, cv::INTER_AREA);
    const cv::Rect region(645, 410, 310, 124);
    cv::cvtColor(resized(region), hsv, cv::COLOR_RGB2HSV);
    cv::inRange(hsv, cv::Scalar(19, 145, 165), cv::Scalar(36, 255, 255), mask);
    cv::connectedComponentsWithStats(mask, labels, stats, centers);
    int largest = 0;
    std::optional<V> button;
    for (int i = 1; i < stats.rows; ++i) {
        const auto *part = stats.ptr<int>(i);
        const int x = part[cv::CC_STAT_LEFT], y = part[cv::CC_STAT_TOP], width = part[cv::CC_STAT_WIDTH],
                  height = part[cv::CC_STAT_HEIGHT], area = part[cv::CC_STAT_AREA];
        if (width < 90 || height < 27 || width < 2.2 * height || width > 5.2 * height ||
            x + width < region.width * .78 || area < .55 * width * height || area <= largest)
            continue;
        largest = area;
        button = V(2 * (region.x + x) + width, 2 * (region.y + y) + height);
    }
    return button;
}
struct Pattern {
    string name;
    cv::Rect roi;
    cv::Mat img;
};
} // namespace
struct Vision::Impl {
    vector<std::shared_ptr<Net>> nets;
    Input small, large;
    vector<Pattern> patterns;
    J cfg;
    std::array<bool, 3> previousAbilities{};
    double previousBattleFrame = -1;
};
Vision::Vision(const J &cfg) : impl(std::make_shared<Impl>()) {
    impl->cfg = cfg;
    auto ep = cfg["general"].value("cpu_or_gpu", "auto");
    bool player = false, terrain = false;
    auto reg = load("models/registry.json");
    for (auto &m : reg) {
        string id = m.at("id");
        if (m.at("handler") == "unused")
            continue;
        bool optional = id == "PylaGamemodeElementsDetectorV1";
        if (optional && !cfg["native"].value("game_objects", true))
            continue;
        try {
            auto net = sharedNet(m, ep);
            impl->nets.push_back(net);
            providers[id] = {
                {"provider", net->provider}, {"reason", net->warning}, {"sha256", net->meta["sha256"]}};
            player |= id == "mainInGameModel";
            terrain |= id == "tileDetector";
        } catch (const std::exception &e) {
            if (!optional)
                throw runtime_error("models/" + id + ".onnx: " + e.what());
            providers[id] = {{"provider", "off"}, {"reason", e.what()}};
        }
    }
    check(player && terrain, "Missing mandatory registry entry");
    auto first = std::ranges::find_if(impl->nets,
                                      [](const auto &net) { return net->meta["id"] == "mainInGameModel"; });
    std::rotate(impl->nets.begin(), first, std::next(first));
    auto add = [&](string key, string file, string label) {
        auto &c = cfg["lobby"]["template_matching"].at(key);
        cv::Rect roi(c[0], c[1], c[2], c[3]);
        if (key == "lobby_menu")
            roi |= cv::Rect(1690, 0, 230, 156);
        const auto image = picture("images/" + file + ".png");
        cv::Mat scaled;
        cv::resize(image, scaled, {}, .5, .5, cv::INTER_AREA);
        cv::cvtColor(scaled, scaled, cv::COLOR_RGB2GRAY);
        const cv::Rect reduced(roi.x / 2, roi.y / 2, roi.width / 2, roi.height / 2);
        if (key == "lobby_menu") {
            cv::Mat larger;
            cv::resize(scaled, larger, {}, 1.1, 1.1, cv::INTER_LINEAR);
            impl->patterns.push_back({label, reduced, std::move(larger)});
        }
        impl->patterns.push_back({label, reduced, std::move(scaled)});
    };
    for (string n : {"victory", "defeat", "draw", "1st", "2nd", "3rd", "3rd_alt", "4th"})
        add("match_result", "end_results/" + n, n);
    for (string n : {"lobby_menu", "brawler_menu_search", "brawler_menu_heart", "loading_logo",
                     "exit_match_making", "trophies_screen", "showdown_exit", "daily_wins", "powerpoint",
                     "close_popup", "friend_menu_icon", "prestige_continue", "present_tree_star",
                     "buffie_machine", "buffie", "brawl_pass_house", "go_back_arrow"})
        add(n,
            "states/" + (n == "showdown_exit"    ? "exit_outline"
                         : n == "buffie_machine" ? "buffie_lever"
                                                 : n),
            n);
    for (string n : {"angelic_star_drop", "demonic_star_drop", "star_drop", "starr_nova_star_drop"})
        add("star_drop", "star_drop_types/" + n, "star_drop");
}
Scene Vision::run(const cv::Mat &rgb, double t, bool ui) {
    auto &v = *impl;
    auto &b = v.cfg.at("bot");
    Scene s;
    double start = now();
    cv::Mat screen;
    const auto detectUi = [&](bool beforeInference) -> string {
        if (screen.empty()) {
            cv::resize(rgb, screen, {960, 540}, 0, 0, cv::INTER_AREA);
            cv::cvtColor(screen, screen, cv::COLOR_RGB2GRAY);
        }
        string best;
        std::optional<V> playButton;
        bool lookedForPlay = false;
        double threshold = std::max(beforeInference ? .88 : .82, b.value("state_detection_confidence", .75));
        for (const auto &pat : v.patterns) {
            if (beforeInference && pat.name != "lobby_menu" && pat.name != "brawl_pass_house" &&
                pat.name != "brawler_menu_search" && pat.name != "brawler_menu_heart" &&
                pat.name != "loading_logo" && pat.name != "exit_match_making")
                continue;
            const auto rect = pat.roi & cv::Rect(0, 0, screen.cols, screen.rows);
            if (rect.width < pat.img.cols || rect.height < pat.img.rows)
                continue;
            cv::Mat result;
            cv::matchTemplate(screen(rect), pat.img, result, cv::TM_CCOEFF_NORMED);
            double score = 0;
            cv::Point match;
            cv::minMaxLoc(result, nullptr, &score, nullptr, &match);
            if (score > threshold) {
                if (pat.name == "lobby_menu") {
                    if (!lookedForPlay) {
                        playButton = lobbyPlayButton(rgb);
                        lookedForPlay = true;
                    }
                    if (!playButton)
                        continue;
                }
                best = pat.name;
                threshold = score;
                s.menuPoint = pat.name == "lobby_menu"
                                  ? playButton
                                  : V(2 * (rect.x + match.x) + pat.img.cols, 2 * (rect.y + match.y) + pat.img.rows);
            }
        }
        return best;
    };
    const auto clearAbilities = [&] {
        v.previousAbilities = {};
        v.previousBattleFrame = -1;
    };
    if (ui) {
        const auto menu = detectUi(true);
        s.timing["screen_ms"] = (now() - start) * 1000;
        if (!menu.empty()) {
            s.state = menu;
            clearAbilities();
            s.timing["total_ms"] = s.timing["screen_ms"];
            return s;
        }
    }
    double prepStart = now();
    v.small.prepare(rgb, 640, 384);
    s.timing["prepare_ms"] = (now() - prepStart) * 1000;
    double post = 0;
    for (auto &n : v.nets) {
        bool terrain = n->meta["handler"] == "terrain";
        if (ui && n->meta["id"] != "mainInGameModel" && !s.get("player"))
            continue;
        if (terrain) {
            double prepare = now();
            v.large.prepare(rgb, 832, 480);
            s.timing["prepare_ms"] = s.timing.at("prepare_ms").get<double>() + (now() - prepare) * 1000;
        }
        auto &i = terrain ? v.large : v.small;
        double before = now();
        auto r = n->run(i);
        double after = now();
        s.timing[n->meta["id"].get<string>()] = (after - before) * 1000;
        if (!terrain) {
            pose(s, n->meta, i, r.at(0), b.value("entity_detection_confidence", .55), t);
            if (n->meta["id"] == "mainInGameModel")
                resolveOpposingSpawnables(s, rgb);
        } else {
            check(r.size() == 2 && r[0].GetTensorTypeAndShapeInfo().GetElementCount() == size_t(i.w * i.h) &&
                      r[1].GetTensorTypeAndShapeInfo().GetElementCount() == size_t(i.w * i.h),
                  "Invalid terrain size");
            auto ids = r[0].GetTensorData<uint8_t>();
            auto conf = r[1].GetTensorData<float>();
            float cutoff = b.value("wall_detection_confidence", .6f);
            s.terrain.create(i.rh, i.rw);
            cv::Mat1b uncertain = cv::Mat1b::zeros(i.rh, i.rw);
            for (int y = 0; y < i.rh; y++) {
                auto dst = s.terrain.ptr<uint8_t>(y);
                auto boundary = uncertain.ptr<uint8_t>(y);
                int offset = (y + i.y) * i.w + i.x;
                for (int x = 0; x < i.rw; x++) {
                    int k = offset + x;
                    auto id = ids[k];
                    dst[x] = id == int(Tile::outOfBounds) || conf[k] >= cutoff ? id : 0;
                    if (!dst[x] && conf[k] >= std::max(.35f, cutoff - .15f) &&
                        (id == int(Tile::water) || id == int(Tile::bush) || id == int(Tile::gas)))
                        boundary[x] = id;
                }
            }
            for (const auto tile : {Tile::water, Tile::bush, Tile::gas}) {
                cv::Mat1b neighbors = s.terrain == int(tile);
                neighbors /= 255;
                cv::boxFilter(neighbors, neighbors, CV_8U, {3, 3}, {-1, -1}, false, cv::BORDER_CONSTANT);
                s.terrain.setTo(int(tile), (neighbors >= 3) & (uncertain == int(tile)));
            }
        }
        post += now() - after;
    }
    s.timing["post_ms"] = post * 1000;
    if (auto p = s.get("player")) {
        s.state = "match";
        if (ui) {
            const auto &buttons = v.cfg.at("buttons");
            cv::Mat full;
            cv::resize(rgb, full, {1920, 1080});
            s.battleHud = joystickRing(full, vec(buttons.at("movement_joystick")), false) &&
                          (joystickRing(full, vec(buttons.at("attack")), true) ||
                           superControl(full, vec(buttons.at("super"))));
            if (!s.battleHud) {
                const auto menu = detectUi(false);
                s.state = menu.empty() ? "unknown" : menu;
                clearAbilities();
                s.timing["total_ms"] = (now() - start) * 1000;
                return s;
            }
        }
        auto ready = [&](string key, cv::Scalar lo, cv::Scalar hi) {
            const auto &c = v.cfg["lobby"]["pixel_counter_crop_area"].at(key);
            const V center = vec(v.cfg["buttons"].at(key));
            double x = rgb.cols / 1920., y = rgb.rows / 1080.;
            double halfWidth = (c[2].get<int>() - c[0].get<int>()) * .5;
            double halfHeight = (c[3].get<int>() - c[1].get<int>()) * .5;
            cv::Rect area(
                cv::Point(cvRound((center.x - halfWidth) * x), cvRound((center.y - halfHeight) * y)),
                cv::Point(cvRound((center.x + halfWidth) * x), cvRound((center.y + halfHeight) * y)));
            auto crop = area & cv::Rect(0, 0, rgb.cols, rgb.rows);
            if (crop.empty())
                return false;
            cv::Mat hsv, mask;
            cv::cvtColor(rgb(crop), hsv, cv::COLOR_RGB2HSV);
            cv::inRange(hsv, lo, hi, mask);
            cv::Mat1b button = cv::Mat1b::zeros(crop.size());
            cv::ellipse(button, cv::Point(cvRound(center.x * x) - crop.x, cvRound(center.y * y) - crop.y),
                        cv::Size(std::max(1, cvRound(46 * x)), std::max(1, cvRound(46 * y))), 0, 0, 360, 255,
                        cv::FILLED);
            cv::bitwise_and(mask, button, mask);
            return cv::countNonZero(mask) > x * y * b.at(key + "_pixels_minimum").get<double>();
        };
        const std::array raw{ready("hypercharge", {137, 158, 159}, {179, 255, 255}),
                             ready("super", {17, 170, 200}, {27, 255, 255}),
                             ready("gadget", {57, 219, 165}, {62, 255, 255})};
        const bool recent =
            v.previousBattleFrame >= 0 && t > v.previousBattleFrame && t - v.previousBattleFrame <= .6;
        s.hyper = recent && v.previousAbilities[0] && raw[0];
        s.super = recent && v.previousAbilities[1] && raw[1];
        s.gadget = recent && v.previousAbilities[2] && raw[2];
        v.previousAbilities = raw;
        v.previousBattleFrame = t;
        for (int y = -120; y <= 120; y += 8)
            for (int x = -120; x <= 120; x += 8) {
                int u = int((p->p.x + x) * s.terrain.cols / 1920),
                    w = int((p->p.y + y) * s.terrain.rows / 1080);
                if (u >= 0 && u < s.terrain.cols && w >= 0 && w < s.terrain.rows &&
                    s.terrain(w, u) == int(Tile::gas))
                    s.gas -= V(x, y);
            }
    } else {
        clearAbilities();
        if (ui) {
            const auto menu = detectUi(false);
            if (!menu.empty())
                s.state = menu;
        }
    }
    s.timing["total_ms"] = (now() - start) * 1000;
    return s;
}

// Robust translation from textured background patches in 320x180 grayscale images.
V estimateCamera(const cv::Mat &before, const cv::Mat &after, const Scene &scene) {
    if (before.empty() || before.size() != after.size())
        return {};
    vector<double> dx, dy;
    for (int y = 40; y <= 132; y += 23)
        for (int x = 40; x <= 280; x += 30) {
            V p(x * 6, y * 6);
            bool dynamic = false;
            for (auto &u : scene.units)
                if (len(p - u.p) < 135)
                    dynamic = true;
            if (dynamic)
                continue;
            cv::Rect tile(x - 7, y - 7, 14, 14), search(x - 17, y - 17, 34, 34);
            cv::Scalar mean, sd;
            cv::meanStdDev(before(tile), mean, sd);
            if (sd[0] < 14)
                continue;
            cv::Mat match;
            cv::matchTemplate(after(search), before(tile), match, cv::TM_CCOEFF_NORMED);
            double best = 0;
            cv::Point at;
            cv::minMaxLoc(match, nullptr, &best, nullptr, &at);
            if (best < .85)
                continue;
            cv::rectangle(match, at - cv::Point(2, 2), at + cv::Point(2, 2), cv::Scalar(-1), cv::FILLED);
            double second = 0;
            cv::minMaxLoc(match, nullptr, &second);
            if (second > best - .04)
                continue;
            dx.push_back(at.x - 10);
            dy.push_back(at.y - 10);
        }
    if (dx.size() < 6)
        return {};
    auto median = [](vector<double> v) {
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    };
    V shift(median(dx), median(dy));
    int agree = 0;
    for (size_t i = 0; i < dx.size(); i++)
        agree += len(V(dx[i], dy[i]) - shift) < 1.6;
    return agree >= .65 * dx.size() ? shift * 6 : V{};
}

J chooseModel(string id, fs::path candidate, bool rollback) {
    auto reg = load("models/registry.json");
    auto file = local() / "models" / "active.json";
    auto active = fs::exists(file) ? load(file) : J::object();
    for (auto m : reg)
        if (m.at("id") == id && m.at("handler") != "unused") {
            string digest = m.at("sha256");
            if (!rollback) {
                auto bytes = read(candidate, 128 << 20);
                digest = hash256(bytes);
                m["sha256"] = digest;
            }
            Net net(m, "cpu", rollback ? fs::path{} : candidate);
            Input input;
            input.prepare(picture("docs/debug_view.png"), int(net.shape[3]), int(net.shape[2]));
            auto values = net.run(input);
            for (auto &v : values) {
                auto info = v.GetTensorTypeAndShapeInfo();
                if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
                    continue;
                auto p = v.GetTensorData<float>();
                for (size_t n = 0; n < info.GetElementCount(); n++)
                    check(std::isfinite(p[n]), "Non-finite model output");
            }
            if (rollback)
                active.erase(id);
            else {
                auto bytes = read(candidate, 128 << 20);
                check(hash256(bytes) == digest, "File changed during verification");
                writeFile(overridePath(digest), bytes);
                active[id] = digest;
            }
            if (fs::exists(file))
                writeFile(file.parent_path() / "previous.json", read(file));
            writeFile(file, active.dump(2));
            return {{"ok", true}, {"id", id}, {"sha256", digest}, {"stock", rollback}, {"trial", "cpu"}};
        }
    throw runtime_error("Use an active id from models/registry.json");
}
