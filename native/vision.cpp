#include "core.hpp"
#include "spawn_health.hpp"
#include "terrain.hpp"
#include "providers.hpp"
#include <future>
#include <onnxruntime_cxx_api.h>

cv::Mat picture(fs::path p) {
    auto bytes = read(p, 32 << 20);
    cv::Mat rgb;
    auto bgr = cv::imdecode(cv::Mat(1, int(bytes.size()), CV_8U, bytes.data()), cv::IMREAD_COLOR);
    check(!bgr.empty(), "Invalid image: " + utf(p));
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    return rgb;
}
static int trophyDigit(const cv::Mat &ink) {
    constexpr unsigned char masks[10][12] = {
        {0x3c, 0x7e, 0xff, 0xe7, 0xe7, 0xe7, 0xe7, 0xe7, 0xe7, 0xff, 0x7e, 0x3c},
        {0xff, 0xff, 0xff, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f},
        {0x7c, 0xfe, 0xfe, 0x0e, 0x0e, 0x1e, 0x1c, 0x3c, 0x78, 0xff, 0xff, 0xfe},
        {0x7e, 0xfe, 0x7e, 0x0e, 0x0e, 0x3c, 0x3e, 0x07, 0x0f, 0xff, 0xfe, 0x3c},
        {0x1e, 0x3e, 0x3e, 0x3e, 0x7e, 0xee, 0xee, 0xff, 0xff, 0x0e, 0x0e, 0x0c},
        {0xfe, 0xfe, 0xfe, 0xe0, 0xf8, 0xfe, 0x7e, 0x0f, 0x0f, 0xfe, 0xfe, 0x78},
        {0x1e, 0x3e, 0x7e, 0xf0, 0xe0, 0xfe, 0xff, 0xe7, 0xe7, 0xff, 0x7e, 0x3c},
        {0xfe, 0xff, 0xff, 0x0e, 0x0e, 0x1e, 0x1e, 0x1c, 0x3c, 0x3c, 0x38, 0x38},
        {0x3c, 0x7e, 0x7e, 0xe6, 0x7e, 0x7e, 0x7e, 0xe7, 0xe7, 0xff, 0x7e, 0x3c},
        {0x3c, 0x7e, 0xfe, 0xe7, 0xe7, 0xef, 0x7f, 0x0f, 0x06, 0x7e, 0x7e, 0x78}};
    cv::Mat glyph;
    cv::resize(ink, glyph, {8, 12}, 0, 0, cv::INTER_AREA);
    int best = 255 * 96, second = best, digit = -1;
    for (int i = 0; i < 10; ++i) {
        int error = 0;
        for (int y = 0; y < 12; ++y)
            for (int x = 0; x < 8; ++x) {
                int pixel = glyph.at<uchar>(y, x);
                error += masks[i][y] & (128 >> x) ? 255 - pixel : pixel;
            }
        if (error < best) {
            second = best;
            best = error;
            digit = i;
        } else
            second = std::min(second, error);
    }
    const bool clear = best <= 255 * 17 && second - best >= 255 * 2;
    const bool distinct = best <= 255 * 19 && second - best >= 255 * 6;
    return clear || distinct ? digit : -1;
}

int readLobbyTrophies(const cv::Mat &rgb) {
    if (rgb.cols < 800 || rgb.rows < 450)
        return -1;
    const double sx = rgb.cols / 1600., sy = rgb.rows / 900.;
    cv::Mat badge, gold, ink;
    cv::resize(rgb(cv::Rect(cv::Point(cvRound(640 * sx), cvRound(120 * sy)),
                            cv::Point(cvRound(960 * sx), cvRound(180 * sy)))), badge, {320, 60});
    vector<vector<cv::Point>> contours;
    cv::Rect cup;
    for (int green : {85, 108}) {
        cv::inRange(badge, cv::Scalar(184, green, 0), cv::Scalar(255, 220, 105), gold);
        cv::findContours(gold, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
        for (const auto &shape : contours) {
            const auto box = cv::boundingRect(shape);
            if (box.width < 34 || box.width > 45 || box.height < 24 || box.height > 34 ||
                box.x < 36 || box.x > 165 || std::abs(box.y + box.height / 2 - 30) > 5 ||
                cv::countNonZero(gold(box)) < 470)
                continue;
            if (!cup.empty())
                return -1;
            cup = box;
        }
        if (!cup.empty())
            break;
    }
    if (cup.empty())
        return -1;
    cv::inRange(badge, cv::Scalar(160, 160, 160), cv::Scalar::all(255), ink);
    const int top = cup.y + cup.height / 2 - 14;
    int x = cup.br().x, value = 0, digits = 0;
    while (x + 10 < ink.cols) {
        const int start = x;
        auto visible = [&](int col) { return cv::countNonZero(ink({col, top, 1, 30})) != 0; };
        while (x < start + 10 && !visible(x))
            ++x;
        if (x == start + 10)
            return digits ? value : -1;
        const int left = x;
        while (x < ink.cols && visible(x))
            ++x;
        const auto strip = ink({left, top, x - left, 30});
        const auto r = cv::boundingRect(strip);
        if (++digits > 5 || (digits > 1 && !value) || r.width < 7 || r.width > 20 ||
            r.height < 18 || r.height > 26 || std::abs(r.y + r.height / 2 - 16) > 3)
            return -1;
        const int digit = trophyDigit(strip(r));
        if (digit < 0)
            return -1;
        value = value * 10 + digit;
    }
    return -1;
}

namespace {
cv::Mat scoreRegion(const cv::Mat &rgb, cv::Rect area) {
    auto point = [&](cv::Point p) {
        return cv::Point(cvRound(p.x * rgb.cols / 1600.), cvRound(p.y * rgb.rows / 900.));
    };
    cv::Mat scaled;
    cv::resize(rgb(cv::Rect(point(area.tl()), point(area.br()))), scaled, area.size());
    return scaled;
}

vector<cv::Rect> scoreShapes(const cv::Mat &mask, int minArea) {
    vector<vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    vector<cv::Rect> boxes;
    for (const auto &shape : contours)
        if (cv::contourArea(shape) >= minArea)
            boxes.push_back(cv::boundingRect(shape));
    std::ranges::sort(boxes, {}, &cv::Rect::x);
    return boxes;
}

int flameNumber(const cv::Mat &panel, bool lobby) {
    cv::Mat red, yellow;
    cv::inRange(panel, cv::Scalar(200, 36, 20), cv::Scalar(255, 125, 120), red);
    cv::inRange(panel, cv::Scalar(175, 193, 15), cv::Scalar(255, 255, 160), yellow);
    bool possible = false;
    for (const auto &box : scoreShapes(red, 600)) {
        if (box.height < 65 || box.width < 42)
            continue;
        possible = true;
        if (box.height > 135 || box.width > 185 || box.y == 0 || box.br().y == red.rows)
            continue;
        cv::Mat mask = yellow(box);
        bool bright = false;
        if (lobby) {
            cv::Mat white;
            const auto expanded = cv::Rect(box.x, box.y, std::min(box.width + 12, panel.cols - box.x), box.height);
            cv::inRange(panel(expanded), cv::Scalar::all(200), cv::Scalar::all(255), white);
            if (cv::countNonZero(white) >= 300) {
                mask = white;
                bright = true;
            }
        }
        cv::Mat labels, stats, centers;
        const int count = cv::connectedComponentsWithStats(mask, labels, stats, centers);
        vector<int> digits;
        for (int i = 1; i < count; ++i)
            if (stats.at<int>(i, cv::CC_STAT_AREA) >= 110)
                digits.push_back(i);
        if (digits.empty() || digits.size() > 5)
            continue;
        std::ranges::sort(digits, {}, [&](int i) { return stats.at<int>(i, cv::CC_STAT_LEFT); });
        int value = 0;
        for (int i : digits) {
            const cv::Rect r(stats.at<int>(i, cv::CC_STAT_LEFT), stats.at<int>(i, cv::CC_STAT_TOP),
                             stats.at<int>(i, cv::CC_STAT_WIDTH), stats.at<int>(i, cv::CC_STAT_HEIGHT));
            if (r.height < .25 * box.height || r.height > .58 * box.height ||
                r.y < .21 * box.height || r.br().y > .95 * box.height || r.x == 0 || r.br().x == mask.cols)
                return -1;
            cv::Mat upright;
            const cv::Matx23f skew(1, .12f, 0, 0, 1, 0);
            cv::warpAffine(labels(r) == i, upright, skew, {r.width + 10, r.height});
            int digit = trophyDigit(upright(cv::boundingRect(upright)));
            if (digit < 0 || (!value && !digit))
                return -1;
            value = value * 10 + digit;
        }
        return value >= (bright ? 6 : 2) ? value : -1;
    }
    if (lobby && !possible) {
        const cv::Rect center(115, 50, 65, 77);
        cv::Mat dark;
        cv::inRange(panel(center), cv::Scalar::all(0), cv::Scalar::all(105), dark);
        if (cv::countNonZero(dark) > .84 * center.area() && cv::countNonZero(red(center)) < 100)
            return Scene::belowTwo;
    }
    return -1;
}

int resultMeter(const cv::Mat &panel) {
    cv::Mat gold, white;
    cv::inRange(panel, cv::Scalar(184, 108, 0), cv::Scalar(255, 220, 105), gold);
    cv::inRange(panel, cv::Scalar::all(160), cv::Scalar::all(255), white);
    for (const auto &cup : scoreShapes(gold, 360)) {
        if (cup.width < 32 || cup.width > 44 || cup.height < 23 || cup.height > 35)
            continue;
        int x = cup.br().x;
        const int y = cup.y + cup.height / 2 - 17;
        if (y < 0 || y + 34 > white.rows || x + 150 > white.cols)
            continue;
        const auto digits = white(cv::Rect(x, y, 150, 34));
        int value = 0, count = 0, end = 0;
        for (auto r : scoreShapes(digits, 50)) {
            if (r.x - end > (count ? 7 : 18) || r.height < 18 || r.height > 31)
                break;
            auto glyph = digits(r);
            if (r.height >= 25 && r.width >= 11 && r.width <= 23 &&
                cv::countNonZero(glyph) < .48 * r.area() &&
                cv::countNonZero(glyph({0, 0, r.width / 2, r.height / 3})) <= 3 &&
                cv::countNonZero(glyph({0, 2 * r.height / 3, r.width / 2, r.height / 3})) >= 12)
                return count ? value : -1;
            if (r.width < 7 || r.width > 21 || ++count > 5 || (count > 1 && !value))
                break;
            const int digit = trophyDigit(glyph);
            if (digit < 0)
                break;
            value = value * 10 + digit;
            end = r.br().x;
        }
    }
    return -1;
}

int resultBonus(const cv::Mat &panel) {
    cv::Mat white, gold;
    cv::inRange(panel, cv::Scalar::all(160), cv::Scalar::all(255), white);
    cv::inRange(panel, cv::Scalar(184, 85, 0), cv::Scalar(255, 220, 105), gold);
    for (const auto &cup : scoreShapes(gold, 620)) {
        if (cup.width < 40 || cup.width > 62 || cup.height < 30 || cup.height > 55)
            continue;
        const int x = cup.br().x, y = cup.y - 6;
        if (y < 0 || y + 40 > white.rows || x + 70 > white.cols)
            continue;
        const cv::Mat field = white(cv::Rect(x, y, 70, 40));
        auto boxes = scoreShapes(field, 65);
        if (boxes.size() < 2 || boxes.size() > 3 || boxes[0].x > 12 ||
            boxes[0].width < 13 || boxes[0].width > 23 || boxes[0].height > 22)
            continue;
        int value = 0;
        for (size_t i = 1; i < boxes.size(); ++i) {
            int digit = trophyDigit(field(boxes[i]));
            if (digit < 0)
                return -1;
            value = 10 * value + digit;
        }
        if (value >= 1 && value <= 10)
            return value;
    }
    return -1;
}

void readScore(const cv::Mat &rgb, Scene &s) {
    if (s.state == "lobby_menu") {
        s.lobbyTrophies = readLobbyTrophies(rgb);
        s.winStreak = flameNumber(scoreRegion(rgb, {410, 735, 210, 155}), true);
        if (s.winStreak == Scene::belowTwo && s.lobbyTrophies < 0)
            s.winStreak = -1;
    } else if (s.state == "showdown_result" || s.state == "victory" || s.state == "defeat" ||
               s.state == "draw" || s.state == "1st" || s.state == "2nd" || s.state == "3rd" ||
               s.state == "3rd_alt" || s.state == "4th") {
        s.resultPanel = true;
        s.resultTrophies = resultMeter(scoreRegion(rgb, {30, 190, 450, 155}));
        s.winStreak = flameNumber(scoreRegion(rgb, {120, 85, 270, 156}), false);
        s.streakBonus = resultBonus(scoreRegion(rgb, {400, 90, 370, 150}));
        if (s.streakBonus > 0) {
            if (s.winStreak >= 2 && std::min(s.winStreak - 1, 10) != s.streakBonus)
                s.winStreak = -1;
            else if (s.winStreak < 0 && s.streakBonus < 10)
                s.winStreak = s.streakBonus + 1;
        }
    }
}

struct Input {
    int w = 0, h = 0, x = 0, y = 0, rw = 0, rh = 0;
    cv::Mat padded;
    cv::Rect content;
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
        if (padded.size() != cv::Size(w, h) || content != cv::Rect(x, y, rw, rh)) {
            padded.create(h, w, CV_8UC3);
            padded.setTo(cv::Scalar::all(114));
            content = cv::Rect(x, y, rw, rh);
        }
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
            const auto cores = std::thread::hardware_concurrency();
            const int cpuThreads = cores > 0 ? std::clamp(int(cores) / 3, 1, 4) : 2;
            opt.SetIntraOpNumThreads(p == "cpu" ? cpuThreads : 1);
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
        if (ep == "gpu")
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
cv::Vec3b hudPixel(const cv::Mat &rgb, int x, int y) {
    if (x < 0 || y < 0 || x >= 1920 || y >= 1080)
        return {};
    if (rgb.cols == 1920 && rgb.rows == 1080)
        return rgb.at<cv::Vec3b>(y, x);
    const double u = std::clamp((x + .5) * rgb.cols / 1920. - .5, 0., rgb.cols - 1.);
    const double v = std::clamp((y + .5) * rgb.rows / 1080. - .5, 0., rgb.rows - 1.);
    const int left = int(u), right = std::min(left + 1, rgb.cols - 1);
    const auto *a = rgb.ptr<cv::Vec3b>(int(v));
    const auto *b = rgb.ptr<cv::Vec3b>(std::min(int(v) + 1, rgb.rows - 1));
    cv::Vec3b color;
    for (int i = 0; i < 3; ++i)
        color[i] = cv::saturate_cast<uchar>(std::lerp(std::lerp(double(a[left][i]), double(a[right][i]), u - left),
                                                     std::lerp(double(b[left][i]), double(b[right][i]), u - left),
                                                     v - int(v)));
    return color;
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
                auto color = hudPixel(rgb, x, y);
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
        return hudPixel(rgb, x, y);
    };
    int blueRim = 0, goldRim = 0, blueSkull = 0, whiteSkull = 0;
    for (int i = 0; i < 32; ++i) {
        const double angle = 2 * CV_PI * i / 32;
        const V direction(std::cos(angle), std::sin(angle));
        const auto inner = sample(direction, 30), outer = sample(direction, 51);
        const int r = inner[0], g = inner[1], b = inner[2];
        blueRim += b >= r + 53 && g >= r + 24 && b >= g + 28 && b >= outer[2] + 25;
        const auto gold = [](const cv::Vec3b &color) {
            return color[0] >= 204 && color[1] >= 125 && color[1] >= color[2] + 75;
        };
        goldRim += gold(inner) || gold(sample(direction, 34));
        for (const int radius : {4, 8, 12}) {
            const auto ink = sample(direction, radius);
            blueSkull += ink[2] >= 167 && ink[1] >= 131 && ink[0] >= 80 && ink[2] >= ink[0] + 40;
            whiteSkull += ink[0] >= 216 && ink[1] >= 201 && ink[2] >= 180;
        }
    }
    return (blueRim >= 16 && blueSkull >= 18) || (goldRim >= 17 && whiteSkull >= 12);
}
bool centeredMovementKnob(const cv::Mat &rgb, V center) {
    int ink = 0;
    for (int y : {-13, 0, 13})
        for (int x : {-13, 0, 13}) {
            const auto pixel = hudPixel(rgb, cvRound(center.x + x), cvRound(center.y + y));
            const int r = pixel[0], g = pixel[1], b = pixel[2];
            ink += b >= 154 && b >= g + 43 && g >= r + 28 && r <= 85;
        }
    return ink >= 8;
}
static int readRank(const cv::Mat &mask, bool red) {
    constexpr std::array<std::string_view, 10> glyphs{
        "000111000111110111011011001111000111100110111111011111000111000",
        "011111111111110011110001111000111100011100011110001111000111000",
        "001111101111110000111000011100011100011100011100011111101111100",
        "000111100111110010111000011000111100000110000111011111101111000",
        "000011100011110011110001011001101101111111111111100011000001100",
        "", "",
        "001111101111110001110000111000011000011100011100001100001110000",
        "000111000111110011011001111001111101110110110011011111000111000",
        "000111000111110111011011001101111110011110000111011111001111000"};
    constexpr std::string_view tens = "011111101111100011110001111000111000111101011100101110011110000";
    cv::Mat labels, stats, centers;
    cv::connectedComponentsWithStats(mask, labels, stats, centers);
    int place = 0;
    bool ten = false, zero = false;
    for (int i = 1; i < stats.rows; ++i) {
        const auto *a = stats.ptr<int>(i);
        const cv::Rect r(a[0], a[1], a[2], a[3]);
        if (r.x < 154 || r.x > 187 || std::abs(r.y - 14) > 4 || std::abs(r.height - 39) > 4 ||
            r.width < 16 || r.width > 36)
            continue;
        cv::Mat glyph;
        cv::resize(mask(r), glyph, {7, 9}, 0, 0, cv::INTER_AREA);
        auto matches = [&](std::string_view pattern) {
            if (pattern.size() != glyph.total())
                return false;
            int diff = 0;
            for (size_t j = 0; j < pattern.size(); ++j)
                diff += (glyph.data[j] > 127) != (pattern[j] == '1');
            return diff <= 3;
        };
        if (red && std::abs(r.x - 163) <= 4 && matches(tens))
            ten = true;
        else if (red && std::abs(r.x - 182) <= 4 && matches(glyphs[0]))
            zero = true;
        else if (std::abs(r.x - (red ? 160 : 169)) <= 6) {
            for (int k = red ? 7 : 1; k <= (red ? 9 : 4); ++k) {
                if (!matches(glyphs[k]))
                    continue;
                if (place)
                    return 0;
                place = k;
            }
        }
    }
    return ten || zero ? (ten && zero && !place ? 10 : 0) : place;
}

bool showdownResult(const cv::Mat &rgb, int &place) {
    cv::Mat scaled, title, button, mask, redWrap;
    cv::resize(rgb, scaled, {960, 540}, 0, 0, cv::INTER_AREA);
    cv::cvtColor(scaled(cv::Rect(5, 6, 235, 66)), title, cv::COLOR_RGB2HSV);
    const auto banner = title(cv::Rect(0, 0, 220, 8));
    cv::inRange(banner, cv::Scalar(0, 215, 120), cv::Scalar(8, 255, 205), mask);
    cv::inRange(banner, cv::Scalar(174, 215, 120), cv::Scalar(179, 255, 205), redWrap);
    cv::bitwise_or(mask, redWrap, mask);
    const bool red = cv::countNonZero(mask) >= .78 * banner.total();
    bool purple = false;
    if (!red) {
        cv::inRange(banner, cv::Scalar(106, 220, 220), cv::Scalar(119, 255, 255), mask);
        if (cv::countNonZero(mask) < .78 * banner.total()) {
            cv::inRange(banner, cv::Scalar(139, 195, 145), cv::Scalar(150, 255, 222), mask);
            if (cv::countNonZero(mask) < .78 * banner.total())
                return false;
            purple = true;
        }
    }
    if (red)
        cv::inRange(title, cv::Scalar(8, 175, 219), cv::Scalar(27, 255, 255), mask);
    else if (purple)
        cv::inRange(title, cv::Scalar(0, 0, 180), cv::Scalar(179, 70, 255), mask);
    else
        cv::inRange(title, cv::Scalar(18, 30, 222), cv::Scalar(40, 155, 255), mask);
    for (const int x : {12, 47, 81, 115, 145}) {
        const auto letters = mask(cv::Rect(x, 6, 24, 53));
        if (cv::countNonZero(letters) >= (x == 145 ? .09 : .12) * letters.total())
            continue;
        if (!red || x != 145 || cv::countNonZero(mask(cv::Rect(138, 19, 16, 16))) < 60 ||
            cv::countNonZero(mask(cv::Rect(132, 38, 15, 15))) < 60)
            return false;
    }
    if (purple && (cv::countNonZero(mask(cv::Rect(169, 38, 23, 8))) < 78 ||
                   cv::countNonZero(mask(cv::Rect(200, 15, 24, 44))) < 270))
        return false;
    cv::cvtColor(scaled(cv::Rect(770, 477, 155, 42)), button, cv::COLOR_RGB2HSV);
    cv::inRange(button, cv::Scalar(99, 193, 244), cv::Scalar(119, 255, 255), button);
    if (cv::countNonZero(button) < .69 * button.total())
        return false;
    place = purple ? 0 : readRank(mask, red);
    return true;
}
bool defeatBanner(const cv::Mat &rgb) {
    cv::Mat resized, hsv, ink, labels, stats, centers;
    cv::resize(rgb, resized, {960, 540}, 0, 0, cv::INTER_AREA);
    cv::cvtColor(resized(cv::Rect(370, 105, 220, 48)), hsv, cv::COLOR_RGB2HSV);
    cv::inRange(hsv, cv::Scalar(0, 0, 144), cv::Scalar(179, 105, 234), ink);
    cv::connectedComponentsWithStats(ink, labels, stats, centers, 8);
    constexpr std::array positions{5, 37, 63, 83, 110, 138, 159, 186};
    constexpr std::array tops{6, 17, 6, 17, 17, 12, 17, 6};
    std::array<bool, positions.size()> glyphs{};
    for (int i = 1; i < stats.rows; ++i) {
        const auto *glyph = stats.ptr<int>(i);
        if (glyph[cv::CC_STAT_WIDTH] < 6 || glyph[cv::CC_STAT_WIDTH] > 42 || glyph[cv::CC_STAT_HEIGHT] < 19 ||
            glyph[cv::CC_STAT_TOP] + glyph[cv::CC_STAT_HEIGHT] < 37 || glyph[cv::CC_STAT_AREA] < 110)
            continue;
        for (size_t j = 0; j < positions.size(); ++j)
            glyphs[j] |= std::abs(glyph[cv::CC_STAT_LEFT] - positions[j]) <= 6 &&
                         std::abs(glyph[cv::CC_STAT_TOP] - tops[j]) <= 5;
    }
    return glyphs.front() && glyphs.back() && std::ranges::count(glyphs, true) >= 6;
}
struct ProjectileMask {
    cv::Rect region;
    cv::Mat labels, stats, centers, blue;
    double elapsed = 0;
};

ProjectileMask scanProjectiles(const cv::Mat &rgb, V player) {
    const double begin = now();
    const cv::Rect arena(58, 34, 844, 463);
    const auto region = cv::Rect(cvRound(player.x * .5) - 205, cvRound(player.y * .5) - 205, 411, 411) & arena;
    if (region.empty())
        return {};
    const double sx = rgb.cols / 960., sy = rgb.rows / 540.;
    const cv::Point from(cvFloor(region.x * sx), cvFloor(region.y * sy));
    const cv::Point to(cvCeil((region.x + region.width) * sx), cvCeil((region.y + region.height) * sy));
    cv::Mat frame, hsv, ink, warm, labels, stats, centers;
    cv::resize(rgb(cv::Rect(from, to)), frame, region.size(), 0, 0, cv::INTER_AREA);
    cv::cvtColor(frame, hsv, cv::COLOR_RGB2HSV);
    cv::inRange(hsv, cv::Scalar(145, 24, 225), cv::Scalar(179, 164, 255), ink);
    cv::inRange(hsv, cv::Scalar(0, 95, 217), cv::Scalar(10, 255, 255), warm);
    cv::bitwise_or(ink, warm, ink);
    cv::inRange(hsv, cv::Scalar(11, 120, 239), cv::Scalar(23, 255, 255), warm);
    cv::bitwise_or(ink, warm, ink);
    cv::Mat blue;
    cv::inRange(hsv, cv::Scalar(88, 98, 222), cv::Scalar(107, 255, 255), blue);
    cv::bitwise_or(ink, blue, ink);
    cv::connectedComponentsWithStats(ink, labels, stats, centers, 8);
    return {region, std::move(labels), std::move(stats), std::move(centers), std::move(blue), now() - begin};
}

vector<ProjectileObservation> filterProjectiles(const ProjectileMask &mask, const Scene &scene, V player) {
    const auto &region = mask.region;
    const auto &labels = mask.labels;
    const auto &stats = mask.stats;
    const auto &centers = mask.centers;
    vector<ProjectileObservation> shots;
    for (int i = 1; i < stats.rows; ++i) {
        const auto *c = stats.ptr<int>(i);
        const cv::Rect part(c[0], c[1], c[2], c[3]);
        const int area = c[cv::CC_STAT_AREA];
        if (area < 9 || area > 310 || std::max(part.width, part.height) > 51 || part.x == 0 || part.y == 0 ||
            part.br().x == region.width || part.br().y == region.height)
            continue;
        const V p = V(region.x + centers.at<double>(i, 0), region.y + centers.at<double>(i, 1)) * 2;
        if (len(p - player) < 38 || scene.blocked(p, p, true) ||
            std::ranges::any_of(scene.units, [&](const Object &u) {
                return u.box.contains(p) && len(u.p - p) < 78;
            }))
            continue;
        const auto moments = cv::moments(labels(part) == i, true);
        const double spread = moments.mu20 + moments.mu02;
        const double elongation = std::hypot(moments.mu20 - moments.mu02, 2 * moments.mu11);
        if (spread + elongation < 7 * moments.m00 || elongation < .39 * spread ||
            spread - elongation > 65 * moments.m00)
            continue;
        const double angle = .5 * std::atan2(2 * moments.mu11, moments.mu20 - moments.mu02);
        const V axis(std::cos(angle), std::sin(angle));
        if (std::abs(axis.y) < .15 && std::abs(p.x - player.x) < 54 &&
            std::abs(p.y - player.y + 118) < 14 && part.width >= 8 && part.height <= 9)
            continue;
        const bool allied = cv::countNonZero(mask.blue(part) & (labels(part) == i)) >= .75 * area;
        if (allied && (len(p - player) < 90 || (p.x > 1290 && p.y > 785) ||
                       (p.x < 520 && p.y > 750) || area < 18))
            continue;
        shots.push_back({p, axis, allied ? ProjectileSide::ally : ProjectileSide::unknown});
    }
    if (shots.size() > 28) {
        std::ranges::sort(shots, {}, [&](const auto &shot) {
            return len(shot.point - player) + (shot.side == ProjectileSide::ally ? 1000 : 0);
        });
        shots.resize(28);
    }
    return shots;
}
} // namespace
void readBallHud(const cv::Mat &rgb, Scene &scene) {
    scene.ballGame = scene.carryingBall = false;
    scene.enemyGoal.reset();
    scene.ownGoal.reset();
    auto &scaled = scene.preview;
    if (scaled.empty())
        cv::resize(rgb, scaled, {320, 180}, 0, 0, cv::INTER_AREA);
    if (scene.gemGame || (!scene.mode.empty() && scene.mode != "brawlball"))
        return;
    const auto flag = [&](cv::Rect area, bool blue) {
        int solid = 0;
        for (int y = area.y; y < area.br().y; ++y) {
            const auto *pixels = scaled.ptr<cv::Vec3b>(y);
            for (int x = area.x; x < area.br().x; ++x) {
                const int r = pixels[x][0], g = pixels[x][1], b = pixels[x][2];
                solid += blue ? b > 75 && b < 183 && b > r + 50 && b > g + 31
                              : r > 65 && r < 171 && r > g + 49 && r > b + 33;
            }
        }
        return solid > .57 * area.area();
    };
    scene.ballGame = scene.get("ball") || (flag({21, 5, 19, 9}, true) && flag({275, 4, 17, 9}, false));
    if (!scene.ballGame)
        return;
    const auto bright = [&](int start, int width) {
        int hits = 0;
        for (int y = 18; y < 170; ++y) {
            const auto *pixels = scaled.ptr<cv::Vec3b>(y);
            for (int x = start; x < start + width; ++x) {
                const int r = pixels[x][0], g = pixels[x][1], b = pixels[x][2];
                hits += b >= 220 && g >= 108 && b >= r + 17 && b >= g - 8;
            }
        }
        return hits / (152. * width);
    };
    const double left = bright(0, 5), right = bright(315, 5);
    scene.carryingBall = std::min(left, right) > .40 && left - bright(14, 10) > .15 &&
                         right - bright(296, 10) > .15;
    if (scene.carryingBall) {
        const cv::Rect upper(60, 16, 200, 101);
        cv::Mat color, red, redHigh, beam, ids, props, centers;
        cv::cvtColor(scaled(upper), color, cv::COLOR_RGB2HSV);
        cv::inRange(color, cv::Scalar(0, 130, 105), cv::Scalar(16, 255, 255), red);
        cv::inRange(color, cv::Scalar(171, 130, 105), cv::Scalar(179, 255, 255), redHigh);
        cv::bitwise_or(red, redHigh, red);
        cv::morphologyEx(red, beam, cv::MORPH_OPEN, cv::Mat1b::ones(1, 74));
        cv::connectedComponentsWithStats(beam, ids, props, centers);
        for (int i = 1; i < props.rows; ++i) {
            const auto *p = props.ptr<int>(i);
            const int x = p[cv::CC_STAT_LEFT], y = p[cv::CC_STAT_TOP], w = p[cv::CC_STAT_WIDTH],
                      h = p[cv::CC_STAT_HEIGHT];
            if (w > 136 || h < 2 || h > 10 || std::abs(x + w / 2 + upper.x - 160) > 27 ||
                x < 5 || x + w + 5 >= red.cols || y + h + 18 >= red.rows)
                continue;
            const cv::Rect leftPost(x - 5, y + h, 14, 17), rightPost(x + w - 9, y + h, 14, 17);
            if (cv::countNonZero(red(leftPost)) >= 29 && cv::countNonZero(red(rightPost)) >= 29) {
                scene.enemyGoal = V((upper.x + x + w * .5) * 6, (upper.y + y + h + 10) * 6);
                break;
            }
        }
    }
    const cv::Rect arena(32, 52, 256, 118);
    cv::Mat hsv, bars, labels, stats, centers;
    cv::cvtColor(scaled(arena), hsv, cv::COLOR_RGB2HSV);
    cv::inRange(hsv, cv::Scalar(99, 124, 111), cv::Scalar(124, 255, 255), bars);
    cv::morphologyEx(bars, bars, cv::MORPH_OPEN, cv::Mat1b::ones(1, 74));
    cv::connectedComponentsWithStats(bars, labels, stats, centers, 8);
    int widest = 0;
    for (int i = 1; i < stats.rows; ++i) {
        const auto *part = stats.ptr<int>(i);
        const auto width = part[cv::CC_STAT_WIDTH], height = part[cv::CC_STAT_HEIGHT];
        const auto x = centers.at<double>(i, 0) + arena.x;
        if (width > widest && height >= 2 && height <= 12 && std::abs(x - 160) <= 38) {
            widest = width;
            scene.ownGoal = V(x * 6, (centers.at<double>(i, 1) + arena.y) * 6);
        }
    }
}
namespace {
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
static bool emptyAmmoBar(const cv::Mat &hud, int cx) {
    const auto empty = [](cv::Vec3b top, cv::Vec3b bottom) {
        return top[0] >= 76 && top[1] >= 83 && top[1] <= 125 && top[2] >= 98 && top[2] <= 144 &&
               bottom[1] >= 20 && bottom[1] <= 65 && bottom[2] >= 40 && bottom[2] <= 89 &&
               top[1] - bottom[1] >= 40 && top[2] - bottom[2] >= 34;
    };
    for (int y = 44; y + 6 < hud.rows; ++y) {
        const auto *top = hud.ptr<cv::Vec3b>(y);
        const auto *bottom = hud.ptr<cv::Vec3b>(y + 6);
        int previous = -1, end = -1;
        for (int x = 0; x < hud.cols;) {
            if (!empty(top[x], bottom[x])) {
                ++x;
                continue;
            }
            const int start = x;
            while (x < hud.cols && empty(top[x], bottom[x]))
                ++x;
            const int width = x - start;
            if (width < 21 || width > 36)
                continue;
            const int pitch = start - previous, gap = start - end, middle = previous;
            previous = start;
            end = x;
            if (pitch < 27 || pitch > 38 || gap < 1 || gap > 7 || middle < pitch ||
                std::abs(middle + pitch / 2 - cx) > 25)
                continue;
            int depleted = 0;
            for (int i = middle - pitch + 3; i < middle - 4; ++i) {
                const auto a = top[i], b = bottom[i];
                const bool refilling = a[1] >= 117 && a[2] >= 150 && b[1] >= 109 && b[2] >= 138;
                depleted += refilling || empty(a, b);
            }
            if (depleted < .85 * (pitch - 7))
                continue;
            cv::Mat green;
            cv::inRange(hud(cv::Rect(middle - pitch, y - 44, x - middle + pitch, 41)),
                        cv::Scalar(0, 165, 0), cv::Scalar(125, 255, 142), green);
            if (cv::countNonZero(green) >= 55)
                return true;
        }
    }
    return false;
}

namespace {
enum class BarPixel : uint8_t { other, health, empty, trail, shield };
BarPixel barPixel(cv::Vec3b color) {
    const auto [r, g, b] = std::array<int, 3>{color[0], color[1], color[2]};
    if ((g >= 157 && r >= 45 && b <= 88 && g > b + 105) || (r >= 234 && g < 58 && b < 26))
        return BarPixel::health;
    if (r >= 27 && r <= 108 && g >= 24 && g <= 96 && b >= 71 && b <= 149 && b > g + 25 && b > r + 19)
        return BarPixel::empty;
    if (r > 170 && g < 67 && b < 95 && b >= 18)
        return BarPixel::trail;
    if (b >= 155 && g >= 125 && b >= r + 60 && g > r + 45)
        return BarPixel::shield;
    return BarPixel::other;
}

bool healthLabel(const cv::Mat &hud, int x, int end, int y, std::string_view side) {
    const int mid = (x + end) / 2;
    int digits = 0, lines = 0, flares = 0;
    for (int j = y - 21; j < y; ++j) {
        const auto *pixels = hud.ptr<cv::Vec3b>(j);
        int white = 0, run = 0, gaps = 0;
        for (int i = mid - 22; i < mid + 22; ++i) {
            const auto c = pixels[i];
            if (c[0] >= 205 && c[1] >= 205 && c[2] >= 205) {
                ++white;
                gaps += run == 0;
                if (++run == 31 && ++flares > 2)
                    return false;
            } else
                run = 0;
        }
        digits += white;
        lines += gaps >= 2;
    }
    if (digits < 29 || lines < 3)
        return false;
    int green = 0, cyan = 0, red = 0;
    for (int j = y - 47; j < y - 20; ++j) {
        const auto *pixels = hud.ptr<cv::Vec3b>(j);
        for (int i = x; i < end; ++i) {
            const auto c = pixels[i];
            green += c[0] <= 109 && c[1] >= 155 && c[2] <= 123 && c[1] > c[2] + 65;
            cyan += c[2] >= 150 && c[1] >= 135 && c[2] > c[0] + 75 && c[2] + 15 > c[1];
            red += c[0] >= 145 && c[0] >= c[1] + 38 && c[0] >= c[2] + 30 && c[1] >= 63 && c[2] >= 56 &&
                   std::abs(int(c[1]) - int(c[2])) < 38;
        }
    }
    if (side == "teammate")
        return cyan >= 55 && cyan > green && cyan > red;
    if (side == "enemy")
        return red >= 39 && red > green && red > cyan;
    return green >= 70 && green > cyan;
}

std::optional<double> healthFraction(const cv::Mat &hud, int cx, std::string_view side, V *anchor = nullptr,
                                     double *confidence = nullptr, bool saturated = false,
                                     bool *shielded = nullptr) {
    const auto classify = [side, saturated](cv::Vec3b color) {
        const auto c = barPixel(color);
        if (saturated && color[0] < 45 && color[1] >= 220 && color[2] <= 55)
            return BarPixel::health;
        if (side == "teammate") {
            if (color[2] >= 157 && color[1] >= 102 && color[2] >= color[0] + 75 && color[1] >= color[0] + 64)
                return BarPixel::health;
            if (c == BarPixel::health)
                return BarPixel::other;
        } else if (side == "enemy") {
            if (color[0] >= 160 && color[1] >= 15 && color[1] <= 130 && color[2] >= 25 &&
                color[0] >= color[1] + 72 && color[0] >= color[2] + 57)
                return BarPixel::health;
            if (c == BarPixel::health)
                return BarPixel::other;
        }
        return c;
    };
    vector<double> samples;
    samples.reserve(18);
    int last = -4, first = -1, shieldRows = 0;
    double center = 0;
    for (int y = 47; y + 3 < hud.rows; ++y) {
        const auto *row = hud.ptr<cv::Vec3b>(y);
        for (int x = 0; x + 76 < hud.cols; ++x) {
            if (classify(row[x]) != BarPixel::health)
                continue;
            const int start = x;
            int edge = x, end = x, bright = 0, dark = 0, trail = 0, shield = 0, firstEmpty = -1;
            for (; x < hud.cols && x - start < 116 && x - end <= 22; ++x) {
                auto c = classify(row[x]);
                if (c == BarPixel::other)
                    continue;
                if (c == BarPixel::health) {
                    if (dark > 5 || shield > 6 || trail > 6)
                        break;
                    ++bright;
                    edge = x + 1;
                } else if (c == BarPixel::empty) {
                    if (firstEmpty < 0)
                        firstEmpty = x;
                    ++dark;
                } else if (c == BarPixel::trail)
                    ++trail;
                else
                    ++shield;
                end = x + 1;
            }
            int width = end - start;
            if ((start == 0 && cx < 65) || (end == hud.cols && hud.cols - cx < 65) || width < 77 || width > 114 ||
                std::abs((start + end) / 2 - cx) > 20 || bright < 4 || bright + dark < .43 * width ||
                bright + dark + trail + shield < .68 * width ||
                (firstEmpty >= 0 && firstEmpty - edge > 10 && trail + shield < firstEmpty - edge - 4) ||
                !healthLabel(hud, start, end, y, side))
                continue;
            double fill = double(edge - start) / width;
            if (y - last > 3 ||
                (!samples.empty() && (std::abs(fill - samples.back()) > .09 ||
                                      std::abs(.5 * (start + end) - center) > 12 || y - first > 17))) {
                if (samples.size() >= 3)
                    break;
                samples.clear();
                shieldRows = 0;
            }
            if (samples.empty()) {
                center = .5 * (start + end);
                first = y;
            }
            shieldRows += shield >= 8;
            samples.push_back(fill);
            last = y;
            break;
        }
        if (y - last > 2 && samples.size() >= 3)
            break;
    }
    if (samples.size() < 3)
        return {};
    std::ranges::sort(samples);
    const auto median = samples[samples.size() / 2];
    if (std::ranges::count_if(samples, [&](double v) { return std::abs(v - median) < .07; }) < 3)
        return {};
    if (shielded)
        *shielded = shieldRows >= 3;
    if (anchor)
        *anchor = {center, .5 * (first + last)};
    if (confidence)
        *confidence = samples.size() >= 5 ? 1. : .65;
    return median;
}
static std::optional<double> compressedBar(const cv::Mat &hud, int cx, bool enemy, V &anchor,
                                           double &confidence) {
    const int half = enemy ? 37 : 41;
    if (cx < half + 4 || cx + half + 4 >= hud.cols)
        return {};
    const auto fill = [enemy](cv::Vec3b color) {
        const int r = color[0], g = color[1], b = color[2];
        if (!enemy)
            return (g >= 155 && g > r + 28 && g > b + 69 && b < 148) ||
                   (r >= 163 && g >= 160 && std::abs(r - g) < 70 && b < 92) ||
                   (r >= 160 && g <= 48 && b <= 59 && r > b + 114);
        return (r >= 150 && r > g + 61 && r > b + 52 && b < 110) ||
               (r > 156 && g > 126 && std::abs(r - g) < 70 && std::min(r, g) > b + 62);
    };
    const int start = std::max(47, hud.rows - 101);
    const int stop = hud.rows - (enemy ? 28 : 53);
    for (int y = start; y < stop; ++y) {
        const auto *pixels = hud.ptr<cv::Vec3b>(y);
        int x = cx - half - 9;
        while (x <= cx - half + 12 && (x < 0 || !fill(pixels[x])))
            ++x;
        if (x > cx - half + 12 || x + half * 2 > hud.cols)
            continue;
        const int mid = x + half;
        int label = 0, digits = 0, lines = 0;
        for (int row = y - 45; row < y - 17; ++row) {
            const auto *line = hud.ptr<cv::Vec3b>(row);
            for (int i = mid - 32; i < mid + 32; ++i) {
                const auto c = line[i];
                label += enemy ? (c[0] > 145 && c[0] > c[2] + 25 && c[0] > c[1] + 12 && c[1] > 55)
                               : (c[1] > 141 && c[1] > c[0] + 49 && c[1] > c[2] + 48);
            }
        }
        if (label < (enemy ? 42 : 75))
            continue;
        for (int row = y - 21; row < y; ++row) {
            const auto *line = hud.ptr<cv::Vec3b>(row);
            int runs = 0, white = 0;
            bool prior = false;
            for (int i = mid - 22; i < mid + 22; ++i) {
                const auto c = line[i];
                const bool ink = std::min({c[0], c[1], c[2]}) >= 188;
                runs += ink && !prior;
                white += ink;
                prior = ink;
            }
            digits += white;
            lines += runs >= 2 && white < 37;
        }
        if (lines < 3 || digits < 35 || digits > 530)
            continue;
        vector<int> widths;
        for (int row = y; row < y + 6; ++row) {
            const auto *line = hud.ptr<cv::Vec3b>(row);
            int edge = 0, colored = 0, dark = 0, shield = 0, red = 0, yellow = 0;
            for (int i = 0; i < 2 * half; ++i) {
                const auto c = line[x + i];
                if (fill(c)) {
                    edge = i + 1;
                    ++colored;
                    red += c[1] < 55;
                    yellow += c[1] > 137;
                } else if (c[0] < 102 && c[1] < 94 && c[2] < 146 && c[2] > c[1] + 14)
                    ++dark;
                else if (barPixel(c) == BarPixel::shield)
                    ++shield;
            }
            const bool mixed = (enemy && red >= 6 && yellow >= 9) || (!enemy && red >= 4 && edge > 18);
            if (!mixed && edge >= (enemy ? 7 : 4) && colored >= .83 * edge &&
                colored + dark >= 1.72 * half && shield < 5)
                widths.push_back(edge);
        }
        if (widths.size() < 3)
            continue;
        std::ranges::sort(widths);
        const int width = widths[widths.size() / 2];
        if (widths.back() - widths.front() > 8)
            continue;
        anchor = {double(mid), y + 2.5};
        confidence = widths.size() >= 4 && width >= 10 ? .86 : .65;
        return double(width) / (2 * half);
    }
    return {};
}

std::optional<double> fullHealthBar(const cv::Mat &hud, int cx) {
    const auto green = [](cv::Vec3b c) {
        return c[1] >= 205 && c[1] >= c[0] + 85 && c[1] >= c[2] + 100 && c[2] <= 110;
    };
    const auto edge = [](cv::Vec3b c) {
        return c[0] >= 31 && c[0] <= 90 && c[1] <= 83 && c[2] >= 79 && c[2] >= c[1] + 27;
    };
    for (int y = 47; y + 6 < hud.rows; ++y) {
        for (int x = std::max(5, cx - 62); x <= cx - 26 && x + 89 < hud.cols; ++x) {
            if (!green(hud.at<cv::Vec3b>(y, x + 5)) || !green(hud.at<cv::Vec3b>(y, x + 40)) ||
                !green(hud.at<cv::Vec3b>(y, x + 75)))
                continue;
            int strongRows = 0, border = 0;
            for (int dy = 0; dy < 4; ++dy) {
                int hits = 0;
                for (int dx = 0; dx < 81; ++dx)
                    hits += green(hud.at<cv::Vec3b>(y + dy, x + dx));
                strongRows += hits >= 75;
            }
            if (strongRows < 3)
                continue;
            for (int dx = 0; dx < 81; ++dx)
                border += edge(hud.at<cv::Vec3b>(y + 4, x + dx)) || edge(hud.at<cv::Vec3b>(y + 5, x + dx)) ||
                          edge(hud.at<cv::Vec3b>(y + 6, x + dx));
            if (border >= 69 && healthLabel(hud, x - 5, x + 86, y, "player"))
                return .9;
        }
    }
    return {};
}

cv::Mat healthCrop(const cv::Mat &rgb, V player, int &center) {
    const double sx = rgb.cols / 1600., sy = rgb.rows / 900.;
    const int cx = cvRound(player.x / 1.2), cy = cvRound(player.y / 1.2);
    const cv::Rect area = cv::Rect(cx - 86, cy - 215, 173, 180) & cv::Rect(0, 0, 1600, 900);
    if (area.width < 84 || area.height < 50)
        return {};
    const cv::Rect src(cv::Point(cvRound(area.x * sx), cvRound(area.y * sy)),
                       cv::Point(cvRound(area.br().x * sx), cvRound(area.br().y * sy)));
    if (src.empty())
        return {};
    center = cx - area.x;
    if (src.size() == area.size())
        return rgb(src);
    cv::Mat hud;
    cv::resize(rgb(src), hud, area.size());
    return hud;
}
} // namespace
static string enemyAppearance(const cv::Mat &rgb, V point) {
    const double x = point.x / 1920., y = point.y / 1080.;
    const cv::Rect roi(cv::Point(cvRound((x - 38. / 1600) * rgb.cols), cvRound((y - 80. / 900) * rgb.rows)),
                       cv::Point(cvRound((x + 38. / 1600) * rgb.cols), cvRound((y + 4. / 900) * rgb.rows)));
    if (roi.empty() || (roi & cv::Rect(0, 0, rgb.cols, rgb.rows)) != roi)
        return {};
    cv::Mat hsv;
    cv::cvtColor(rgb(roi), hsv, cv::COLOR_RGB2HSV);
    std::array<int, 26> histogram{};
    for (int row = 0; row < hsv.rows; ++row) {
        const auto *pixels = hsv.ptr<cv::Vec3b>(row);
        for (int col = 0; col < hsv.cols; ++col) {
            const auto v = pixels[col];
            ++histogram[v[2] < 60 ? 24 : v[1] < 75 ? 25 : v[0] / 15 + 12 * (v[2] > 155)];
        }
    }
    static constexpr int reference[][26] = {
        {1, 4, 0, 0, 0, 0, 0, 11, 50, 278, 24, 63, 118, 61, 2, 0, 0, 0, 1, 139, 98, 1, 4, 65, 58, 23},
        {1, 1, 0, 0, 0, 37, 3, 40, 48, 57, 0, 14, 78, 99, 5, 0, 0, 58, 0, 78, 74, 50, 0, 248, 58, 51}};
    for (int i = 0; i < 2; ++i) {
        double error = 0;
        for (int j = 0; j < 26; ++j)
            error += std::abs(histogram[j] * 1000. / roi.area() - reference[i][j]);
        if (error < 360)
            return i == 0 ? "stu" : "pam";
    }
    return {};
}
void readThreats(const cv::Mat &rgb, Scene &s, V player) {
    for (auto &u : s.units)
        if (u.kind == "enemy" && u.confidence >= .7 && u.identity.empty())
            u.appearance = enemyAppearance(rgb, u.p);
    cv::Rect region = cv::Rect(cvRound(player.x / 2) - 220, cvRound(player.y / 2) - 200, 440, 400) &
                      cv::Rect(65, 55, 830, 395);
    if (region.empty())
        return;
    const auto scale = [&](cv::Point a) { return cv::Point(a.x * rgb.cols / 960, a.y * rgb.rows / 540); };
    cv::Mat local, hsv, red, warm;
    cv::resize(rgb(cv::Rect(scale(region.tl()), scale(region.br()))), local, region.size());
    cv::cvtColor(local, hsv, cv::COLOR_RGB2HSV);
    cv::inRange(hsv, cv::Scalar(170, 165, 190), cv::Scalar(179, 255, 255), red);
    cv::inRange(hsv, cv::Scalar(0, 165, 190), cv::Scalar(6, 255, 255), warm);
    cv::bitwise_or(red, warm, red);
    vector<vector<cv::Point>> contours;
    cv::findContours(red, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    for (auto &c : contours) {
        auto r = cv::boundingRect(c);
        if (r.width < 14 || r.width > 164 || r.height < .85 * r.width || r.height > 1.15 * r.width ||
            cv::contourArea(c) < .65 * r.area() || r.x <= 0 || r.y <= 0 || r.br().x >= local.cols ||
            r.br().y >= local.rows)
            continue;
        const V at = V(region.tl() + r.tl()) * 2 + V(r.width, r.height);
        const bool mine = r.width <= 31;
        if ((!mine && r.width < 65) || std::ranges::any_of(s.units, [&](const auto &u) {
                return u.kind != "player" && len(u.p - at) < (mine ? 65 : 36);
            }))
            continue;
        const int radius = r.width / 2;
        const cv::Point center = r.tl() + cv::Point(radius, r.height / 2);
        int rim = 0;
        for (int k = 0; k < 24; ++k) {
            double a = k * CV_PI / 12;
            for (double f : {.80, .88, .95}) {
                auto p = center + cv::Point(cvRound(radius * f * std::cos(a)),
                                            cvRound(r.height * .5 * f * std::sin(a)));
                if (r.contains(p) && red.at<uchar>(p)) {
                    ++rim;
                    break;
                }
            }
        }
        const int q = radius / 2;
        const cv::Rect inside(center.x - q, center.y - q, 2 * q, 2 * q);
        if (rim < (mine ? 17 : 20) || cv::countNonZero(red(inside)) > .25 * inside.area())
            continue;
        if (mine) {
            cv::Mat core;
            cv::inRange(hsv(inside), cv::Scalar(12, 120, 225), cv::Scalar(38, 255, 255), core);
            if (cv::countNonZero(core) < .14 * inside.area())
                continue;
        }
        s.hazards.push_back(
            {at, mine ? 52. : double(r.width), .76, mine ? .65 : .26, 0, mine ? "mine" : "area"});
        if (s.hazards.size() >= 12)
            break;
    }
}

static int hudDigit(const cv::Mat &ink, cv::Rect r) {
    constexpr std::array<std::string_view, 10> digits{
        "01110111111101111011110111111101110", "11111111110011100111001110011100111",
        "11110111110011100110011001111111111", "11110111110011001110000111111111110",
        "00110011100111011010111111111100010", "11111111111100011110000111111111110",
        "01110111111100011110110111111101110", "11111111110001100110011000110001100",
        "01110111111101101111110111111101110", "01110111111101111111001110111101110"};
    cv::Mat glyph;
    cv::resize(ink(r), glyph, {5, 7}, 0, 0, cv::INTER_AREA);
    int best = 5, value = -1;
    for (int k = 0; k < 10; ++k) {
        int diff = 0;
        for (int j = 0; j < 35; ++j)
            diff += (glyph.data[j] > 110) != (digits[k][j] == '1');
        if (diff < best) {
            best = diff;
            value = k;
        } else if (diff == best)
            value = -1;
    }
    return value;
}
static int remainingCount(const cv::Mat &rgb, bool solo) {
    const double sx = rgb.cols / 1600., sy = rgb.rows / 900.;
    const int x = solo ? 295 : 240;
    cv::Mat crop, mask;
    cv::resize(rgb(cv::Rect(cvRound(x * sx), cvRound(20 * sy), cvRound(74 * sx), cvRound(56 * sy))), crop,
               {74, 56});
    cv::inRange(crop, cv::Scalar::all(200), cv::Scalar::all(255), mask);
    if (cv::countNonZero(mask.colRange(0, 14)) < 35)
        return -1;
    cv::Mat labels, stats, centers;
    cv::connectedComponentsWithStats(mask, labels, stats, centers);
    int first = -1;
    bool zero = false;
    for (int i = 1; i < stats.rows; ++i) {
        auto a = stats.ptr<int>(i);
        cv::Rect r(a[0], a[1], a[2], a[3]);
        if (std::abs(r.y - 11) > 3 || std::abs(r.height - 33) > 3 || r.width < 12 || r.width > 29)
            continue;
        if (std::abs(r.x - 20) <= 4)
            first = hudDigit(mask, r);
        else if (solo && std::abs(r.x - 39) <= 3)
            zero = hudDigit(mask, r) == 0;
    }
    if (first == 1 && zero)
        return 10;
    return first >= (solo ? 2 : 1) && first <= (solo ? 9 : 5) ? first : -1;
}
static int cubeCount(const cv::Mat &hud, int center) {
    if (hud.empty())
        return -1;
    cv::Mat ink, labels, stats, centers;
    cv::inRange(hud, cv::Scalar(0, 185, 0), cv::Scalar(140, 255, 95), ink);
    cv::connectedComponentsWithStats(ink, labels, stats, centers);
    vector<std::pair<cv::Rect, int>> found;
    for (int i = 1; i < stats.rows; ++i) {
        auto a = stats.ptr<int>(i);
        cv::Rect r(a[0], a[1], a[2], a[3]);
        if (r.height < 17 || r.height > 24 || r.width < 6 || r.width > 20 || a[4] < 55 ||
            std::abs(r.x - center) > 36 || r.y > 105)
            continue;
        const int value = hudDigit(ink, r);
        found.emplace_back(r, value);
    }
    std::ranges::sort(found, {}, [](const auto &v) { return v.first.x; });
    for (auto [r, value] : found) {
        if (value <= 0 || r.x < 40 || r.y < 3 || r.y + 23 > hud.rows)
            continue;
        cv::Mat bolt;
        cv::inRange(hud(cv::Rect(r.x - 40, r.y - 3, 34, 26)), cv::Scalar(155, 150, 0),
                    cv::Scalar(255, 255, 155), bolt);
        if (cv::countNonZero(bolt) < 140)
            continue;
        for (auto [other, next] : found)
            if (other.x >= r.br().x && other.x <= r.br().x + 6 && std::abs(other.y - r.y) <= 3)
                return next < 0 || value > 3 ? -1 : value * 10 + next;
        return value;
    }
    return -1;
}
static bool dailyReward(const cv::Mat &rgb) {
    cv::Mat hsv, mask;
    cv::resize(rgb, hsv, {480, 270}, 0, 0, cv::INTER_AREA);
    cv::cvtColor(hsv, hsv, cv::COLOR_RGB2HSV);
    auto pixels = [&](cv::Rect area, cv::Scalar low, cv::Scalar high) {
        cv::inRange(hsv(area), low, high, mask);
        return cv::countNonZero(mask);
    };
    bool blue = true, purple = true;
    for (int x : {12, 380}) {
        const cv::Rect top(x, 6, 88, 75), bottom(x, 180, 88, 78);
        blue = blue && pixels(top, {110, 75, 218}, {147, 205, 255}) >= .88 * top.area() &&
               pixels(bottom, {91, 85, 208}, {122, 220, 255}) >= .88 * bottom.area();
        purple = purple && pixels(top, {122, 150, 155}, {137, 235, 230}) >= .9 * top.area() &&
                 pixels(bottom, {122, 150, 155}, {137, 235, 230}) >= .9 * bottom.area();
        if (!blue && !purple)
            return false;
    }
    if (purple) {
        const cv::Scalar white(0, 0, 222), light(179, 52, 255);
        const cv::Scalar pink(139, 100, 152), bright(173, 255, 255);
        return pixels({115, 24, 250, 51}, white, light) >= 300 &&
               pixels({204, 97, 72, 64}, pink, bright) >= 280 &&
               pixels({205, 164, 70, 23}, white, light) >= 100 &&
               pixels({185, 196, 105, 34}, pink, bright) >= 80 &&
               pixels({185, 196, 105, 34}, {160, 160, 50}, {178, 255, 175}) >= 260;
    }
    cv::inRange(hsv, cv::Scalar(0, 0, 222), cv::Scalar(179, 52, 255), mask);
    if (cv::countNonZero(mask(cv::Rect(85, 24, 310, 45))) < 240 ||
        cv::countNonZero(mask(cv::Rect(134, 184, 212, 56))) < 160)
        return false;
    cv::inRange(hsv, cv::Scalar::all(0), cv::Scalar(179, 255, 104), mask);
    return cv::countNonZero(mask(cv::Rect(158, 74, 164, 110))) > 210 &&
           cv::countNonZero(mask(cv::Rect(134, 184, 212, 56))) > 100;
}

static bool dailyGift(const cv::Mat &rgb) {
    cv::Mat hsv, mask;
    cv::resize(rgb, hsv, {480, 270}, 0, 0, cv::INTER_AREA);
    cv::cvtColor(hsv, hsv, cv::COLOR_RGB2HSV);
    auto fraction = [&](cv::Rect area, cv::Scalar low, cv::Scalar high) {
        cv::inRange(hsv(area), low, high, mask);
        return double(cv::countNonZero(mask)) / area.area();
    };
    return fraction({58, 125, 100, 115}, {34, 120, 70}, {86, 255, 255}) > .40 &&
           fraction({350, 55, 120, 190}, {90, 85, 40}, {145, 255, 225}) > .54 &&
           fraction({186, 136, 45, 46}, {8, 110, 142}, {36, 255, 255}) > .24 &&
           fraction({180, 79, 120, 95}, {0, 112, 112}, {180, 255, 255}) > .42;
}

bool hasBrawlerResult(const cv::Mat &screen) {
    const auto top = screen(cv::Rect(174, 89, 150, 6));
    if (cv::countNonZero(top <= 43) >= .25 * top.total())
        return true;
    const auto base = screen(cv::Rect(214, 205, 121, 13));
    const auto name = screen(cv::Rect(292, 181, 47, 21));
    const auto rim = screen(cv::Rect(177, 86, 145, 10));
    return cv::countNonZero(base < 62) >= .70 * base.total() &&
           cv::countNonZero(name > 205) >= .045 * name.total() &&
           cv::countNonZero(rim > 210) >= .10 * rim.total();
}

void readShowdownHud(const cv::Mat &rgb, Scene &s) {
    if (!s.mode.ends_with("showdown"))
        return;
    for (auto &u : s.units) {
        if (u.kind != "player" && u.kind != "enemy" && u.kind != "teammate")
            continue;
        int center = 0;
        auto hud = healthCrop(rgb, u.p, center);
        u.cubes = cubeCount(hud, center);
    }
    s.remaining = remainingCount(rgb, s.mode == "solo_showdown");
    if (s.mode == "solo_showdown")
        return;
    cv::Mat strip, mask;
    cv::resize(
        rgb(cv::Rect(rgb.cols * 51 / 160, rgb.rows * 88 / 900, rgb.cols * 58 / 160, rgb.rows * 48 / 900)),
        strip, {580, 48});
    if (s.mode == "duo_showdown") {
        cv::inRange(strip, cv::Scalar(218, 218, 218), cv::Scalar::all(255), mask);
        const auto bounds = cv::boundingRect(mask);
        if (bounds.width >= 380 && bounds.width <= 460 && bounds.height >= 25 && bounds.height <= 39 &&
            std::abs(bounds.x + bounds.width / 2 - 290) < 20 && cv::countNonZero(mask) >= 4300) {
            cv::Mat labels, stats, centers;
            cv::connectedComponentsWithStats(mask, labels, stats, centers);
            int letters = 0;
            for (int i = 1; i < stats.rows; ++i)
                letters += stats.at<int>(i, 3) > 15 && stats.at<int>(i, 2) >= 4 && stats.at<int>(i, 2) <= 43;
            if (letters >= 12 && letters <= 21)
                s.fallen = 1;
        }
    }
    for (int color : {2, 1}) {
        cv::inRange(strip, cv::Scalar(180, color == 2 ? 0 : 160, 0),
                    cv::Scalar(255, color == 2 ? 90 : 255, 100), mask);
        const auto bounds = cv::boundingRect(mask);
        const int area = cv::countNonZero(mask);
        if (area > (color == 2 ? 6500 : 4700) && area < 12000 && bounds.height >= 28 &&
            bounds.width >= (color == 2 ? 450 : 355) && std::abs(bounds.x + bounds.width / 2 - 290) < 35) {
            s.fallen = color;
            break;
        }
    }
}

void readPlayerHud(const cv::Mat &rgb, V player, Scene &scene) {
    int center = 0;
    const auto hud = healthCrop(rgb, player, center);
    scene.ammoEmpty = !hud.empty() && emptyAmmoBar(hud, center);
    scene.ammoUncertain = !scene.ammoEmpty;
    scene.healthConfidence = 1;
    scene.playerHealth =
        hud.empty() ? std::nullopt : healthFraction(hud, center, "player", nullptr, &scene.healthConfidence);
    if (!hud.empty() && !scene.playerHealth)
        scene.playerHealth = healthFraction(hud, center, "player", nullptr, &scene.healthConfidence, true);
    if (!hud.empty() && !scene.playerHealth)
        scene.playerHealth = fullHealthBar(hud, center);
    if (!hud.empty() && !scene.playerHealth) {
        V bar;
        scene.playerHealth = compressedBar(hud, center, false, bar, scene.healthConfidence);
    }
}

static bool spawnBubble(const cv::Mat &rgb, V point) {
    const double sx = rgb.cols / 1920., sy = rgb.rows / 1080.;
    const V center(point.x, point.y - 25);
    if (center.x < 110 || center.y < 110 || center.x > 1810 || center.y > 970)
        return false;
    static const auto rays = [] {
        std::array<V, 32> dirs;
        for (int i = 0; i < 32; ++i)
            dirs[i] = V(std::cos(i * CV_PI / 16), std::sin(i * CV_PI / 16));
        return dirs;
    }();
    const auto sample = [&](V p) { return rgb.at<cv::Vec3b>(cvRound(p.y * sy), cvRound(p.x * sx)); };
    int hits = 0, sectors = 0;
    for (int i = 0; i < 32; ++i) {
        for (int r = 72; r <= 92; r += 2) {
            const V at = center + rays[i] * r;
            const auto c = sample(at);
            const int low = std::min({c[0], c[1], c[2]});
            if (low < 165 || std::max({c[0], c[1], c[2]}) - low > 65)
                continue;
            const auto outside = sample(at + rays[i] * 8);
            if (c[0] + c[1] + c[2] - outside[0] - outside[1] - outside[2] > 135) {
                ++hits;
                sectors |= 1 << (i / 8);
                break;
            }
        }
        if (i + 1 - hits > 12)
            return false;
    }
    return hits >= 20 && sectors == 15;
}

void readTeamHealth(const cv::Mat &rgb, Scene &scene, V player) {
    for (auto &unit : scene.units) {
        if (unit.kind != "enemy" && unit.kind != "teammate")
            continue;
        unit.health.reset();
        unit.healthBar.reset();
        unit.shielded = unit.bubble = unit.invulnerable = false;
        unit.ambiguousHealth = false;
    }
    for (auto &unit : scene.units) {
        if ((unit.kind != "enemy" && unit.kind != "teammate") || unit.confidence < .65 ||
            unit.ambiguousHealth || len(unit.p - player) > 770)
            continue;
        int center = 0;
        const auto hud = healthCrop(rgb, unit.p, center);
        V bar;
        if (unit.kind == "enemy")
            unit.bubble = spawnBubble(rgb, unit.p);
        bool shielded = false;
        auto hp = hud.empty() ? std::nullopt
                              : healthFraction(hud, center, unit.kind, &bar, nullptr, false, &shielded);
        if (!hp && unit.kind == "enemy" && !hud.empty()) {
            if (std::ranges::any_of(scene.units, [&](const Object &other) {
                    return &unit != &other && other.kind == unit.kind &&
                           std::abs(other.p.x - unit.p.x) < 74 && std::abs(other.p.y - unit.p.y) < 34;
                })) {
                unit.ambiguousHealth = true;
                continue;
            }
            double confidence = 0;
            hp = compressedBar(hud, center, true, bar, confidence);
        }
        if (!hp)
            continue;
        bar.x += cvRound(unit.p.x / 1.2) - center;
        bar.y += std::max(0, cvRound(unit.p.y / 1.2) - 215);
        for (auto &other : scene.units) {
            if (&other == &unit || unit.kind != other.kind)
                continue;
            const V offset = other.p - bar * 1.2;
            if (std::abs(offset.x) <= 25 && offset.y >= 42 && offset.y <= 205) {
                unit.ambiguousHealth = other.ambiguousHealth = true;
                other.shielded = false;
                other.health.reset();
            }
        }
        if (!unit.ambiguousHealth)
            unit.health = hp;
        unit.shielded = unit.kind == "enemy" && !unit.ambiguousHealth && shielded;
        unit.healthBar = bar;
    }
}

void readGemHud(const cv::Mat &rgb, Scene &scene, V player) {
    scene.gemLead = false;
    scene.gemSource.clear();
    for (auto &unit : scene.units)
        unit.gemCarrier = false;
    cv::resize(rgb, scene.preview, {320, 180}, 0, 0, cv::INTER_AREA);
    const auto purple = [](cv::Vec3b c) {
        return c[2] >= 146 && c[0] >= 93 && c[0] >= c[1] + 30 && c[2] >= c[1] + 64;
    };
    const auto mark = [&](const cv::Rect &area) {
        int votes = 0;
        for (int y = area.y; y < area.br().y; ++y)
            for (int x = area.x; x < area.br().x; ++x)
                votes += purple(scene.preview.at<cv::Vec3b>(y, x));
        return votes >= .30 * area.area();
    };
    const bool icons = mark({6, 4, 12, 12}) && mark({300, 5, 12, 12});
    scene.gemGame = scene.mode == "gem_grab" || (scene.mode.empty() && icons);
    if (!scene.gemGame)
        return;
    scene.gemSource = icons ? "hud" : "lobby";
    int blue = 0, red = 0;
    for (int x = 20; x < 77; ++x) {
        const auto a = scene.preview.at<cv::Vec3b>(10, x);
        const auto b = scene.preview.at<cv::Vec3b>(10, 318 - x);
        blue += a[2] > 170 && a[1] > 112 && a[0] < 95;
        red += b[0] > 185 && b[1] < 155 && b[0] >= b[2] + 65;
    }
    scene.gemLead = icons && blue >= 52 && blue >= red + 6;
    vector<V> markers;
    for (auto &u : scene.units) {
        if ((u.kind != "player" && u.kind != "teammate" && u.kind != "enemy") || len(u.p - player) > 720)
            continue;
        const V p(u.p.x * rgb.cols / 1920., u.p.y * rgb.rows / 1080.);
        const double scale = rgb.rows / 900.;
        const cv::Rect crop(cvRound(p.x - 26 * scale), cvRound(p.y - 190 * scale),
                            std::max(1, cvRound(52 * scale)), std::max(1, cvRound(92 * scale)));
        if ((crop & cv::Rect(0, 0, rgb.cols, rgb.rows)) != crop)
            continue;
        cv::Mat hsv, mask, labels, stats, centers;
        cv::cvtColor(rgb(crop), hsv, cv::COLOR_RGB2HSV);
        cv::inRange(hsv, cv::Scalar(127, 97, 142), cv::Scalar(157, 255, 255), mask);
        cv::connectedComponentsWithStats(mask, labels, stats, centers);
        for (int i = 1; i < stats.rows; ++i) {
            const auto *c = stats.ptr<int>(i);
            const int w = c[cv::CC_STAT_WIDTH], h = c[cv::CC_STAT_HEIGHT];
            if (w < 20 * scale || w > 45 * scale || h < 21 * scale || h > 45 * scale || double(w) / h < .69 ||
                double(w) / h > 1.33 || std::abs(centers.at<double>(i, 0) - crop.width * .5) > 12 * scale)
                continue;
            const cv::Rect box(crop.x + c[cv::CC_STAT_LEFT], crop.y + c[cv::CC_STAT_TOP], w, h);
            cv::Mat white;
            cv::inRange(rgb(box), cv::Scalar(225, 225, 225), cv::Scalar(255, 255, 255), white);
            const int count = cv::countNonZero(white);
            if (count >= .025 * box.area() && count <= .30 * box.area()) {
                V at((box.x + box.width * .5) * 1920. / rgb.cols,
                     (box.y + box.height * .5) * 1080. / rgb.rows);
                if (std::ranges::none_of(markers, [&](V other) { return len(other - at) < 9; }))
                    markers.push_back(at);
                break;
            }
        }
    }
    associateGemMarkers(scene, markers);
}

struct Vision::Impl {
    struct ModeIcon {
        string name;
        cv::Mat color, alpha;
    };
    vector<std::shared_ptr<Net>> nets;
    Input small, large;
    vector<Pattern> patterns;
    vector<ModeIcon> modeIcons;
    string lobbyMode;
    Lineup lineup;
    string calibrationKey;
    J cfg;
    std::array<bool, 3> previousAbilities{};
    double previousBattleFrame = -1;
    bool parallelScan = false;
};
static ProviderSelector providerSelector;

Vision::Vision(const J &cfg) : impl(std::make_shared<Impl>()) {
    impl->cfg = cfg;
    auto ep = cfg["general"].value("cpu_or_gpu", "auto");
    bool player = false, terrain = false;
    auto reg = load("models/registry.json");
    vector<std::shared_ptr<Net>> warmed;
    if (ep == "auto") {
        const auto available = Ort::GetAvailableProviders();
        const auto active = local() / "models" / "active.json";
        DWORD_PTR mask = 0, systemMask = 0;
        GetProcessAffinityMask(GetCurrentProcess(), &mask, &systemMask);
        const J signature = J::array({reg, fs::exists(active) ? load(active) : J(nullptr), available, mask,
                                      cfg.at("native"), cfg.at("bot"), cfg.at("buttons"), cfg.at("lobby"),
                                      cfg.at("general").value("used_threads", J("auto"))});
        impl->calibrationKey = hash256(signature.dump());
        cv::Mat sample;
        selection = providerSelector.select(ep, impl->calibrationKey, available, [&](const string &name) {
            if (sample.empty())
                sample = picture("docs/debug_view.png");
            auto options = cfg;
            options["general"]["cpu_or_gpu"] = name;
            auto probe = std::make_shared<Vision>(options);
            warmed.insert(warmed.end(), probe->impl->nets.begin(), probe->impl->nets.end());
            return ProviderProbe{probe->providers, [probe, sample, i = 0]() mutable {
                                     const double start = now();
                                     auto scene = probe->runFrame(sample, ++i * .1, true);
                                     const double ms = (now() - start) * 1000;
                                     check(scene.battleHud && scene.get("player") && !scene.terrain.empty(),
                                           "incomplete match observation during calibration");
                                     return ms;
                                 }};
        });
        ep = selection.at("selected").get<string>();
    } else {
        check(ep == "cpu" || ep == "gpu" || ep == "DirectML" || ep == "cuda" || ep == "tensorrt",
              "unknown provider: " + ep);
        selection = providerSelector.select(ep, {}, {}, {});
    }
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
    const int cpuModels =
        std::ranges::count_if(impl->nets, [](const auto &net) { return net->provider == "cpu"; });
    selection["cpu_models"] = cpuModels;
    selection["mixed"] = cpuModels > 0 && cpuModels < impl->nets.size();
    impl->parallelScan = !cpuModels && std::thread::hardware_concurrency() >= 4 &&
                         cfg.at("native").value("pathfinding", false);
    if (ep != "cpu" && cpuModels == impl->nets.size()) {
        selection["fallback"] = "accelerator unavailable";
        selection["selected"] = "cpu";
        if (!impl->calibrationKey.empty())
            providerSelector.invalidate(impl->calibrationKey);
    }
    warmed.clear();
    auto first = std::ranges::find_if(impl->nets,
                                      [](const auto &net) { return net->meta["id"] == "mainInGameModel"; });
    std::rotate(impl->nets.begin(), first, std::next(first));
    auto add = [&](string key, string file, string label) {
        auto &c = cfg["lobby"]["template_matching"].at(key);
        cv::Rect roi(c[0], c[1], c[2], c[3]);
        if (key == "lobby_menu")
            roi |= cv::Rect(1690, 0, 230, 156);
        if (key == "powerpoint")
            roi |= cv::Rect(1300, 0, 120, 94);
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
    for (string name : {"brawlball", "gem_grab", "solo_showdown", "duo_showdown", "trio_showdown", "knockout",
                        "heist", "hot_zone", "bounty", "wipeout"}) {
        const auto path = fs::path("images/gamemodes_logos") / (name + ".webp");
        if (!fs::exists(path))
            continue;
        auto bytes = read(path, 1 << 20);
        const auto icon = cv::imdecode(cv::Mat(1, int(bytes.size()), CV_8U, bytes.data()), cv::IMREAD_UNCHANGED);
        if (icon.channels() != 4)
            continue;
        for (double size : {42., 46., 49.}) {
            const auto scale = size / std::max(icon.cols, icon.rows);
            cv::Mat resized, color, alpha;
            cv::resize(icon, resized, {}, scale, scale, cv::INTER_AREA);
            cv::cvtColor(resized, color, cv::COLOR_BGRA2RGB);
            cv::extractChannel(resized, alpha, 3);
            impl->modeIcons.push_back({name, std::move(color), std::move(alpha)});
        }
    }
}
Scene Vision::run(const cv::Mat &rgb, double t, bool ui) {
    try {
        return runFrame(rgb, t, ui);
    } catch (const Ort::Exception &error) {
        if (selection.at("selected") == "cpu")
            throw;
        if (!impl->calibrationKey.empty())
            providerSelector.invalidate(impl->calibrationKey);
        auto cpu = impl->cfg;
        cpu["general"]["cpu_or_gpu"] = "cpu";
        Vision fallback(cpu);
        fallback.impl->lobbyMode = impl->lobbyMode;
        fallback.selection["requested"] = selection.at("requested");
        fallback.selection["runtime_fallback"] = error.what();
        *this = std::move(fallback);
        return runFrame(rgb, t, ui);
    }
}

Scene Vision::runFrame(const cv::Mat &rgb, double t, bool ui) {
    auto &v = *impl;
    auto &b = v.cfg.at("bot");
    Scene s;
    double start = now();
    if (ui) {
        const auto &buttons = v.cfg.at("buttons");
        const auto movement = vec(buttons.at("movement_joystick"));
        s.battleHud = superControl(rgb, vec(buttons.at("super")));
        if (!s.battleHud) {
            s.movementHud = joystickRing(rgb, movement, false);
            s.battleHud = s.movementHud && joystickRing(rgb, vec(buttons.at("attack")), true);
        }
        s.centeredMovement = s.battleHud && centeredMovementKnob(rgb, movement);
        s.timing["hud_ms"] = (now() - start) * 1000;
    }
    if (ui && !s.battleHud && v.lineup.inspect(rgb, s, t)) {
        s.state = "lineup";
        s.timing["total_ms"] = (now() - start) * 1000;
        return s;
    }
    cv::Mat screen;
    const auto detectUi = [&](bool beforeInference) -> string {
        const bool battleCheck = beforeInference && s.battleHud;
        if (!battleCheck && screen.empty()) {
            cv::resize(rgb, screen, {960, 540}, 0, 0, cv::INTER_AREA);
            cv::cvtColor(screen, screen, cv::COLOR_RGB2GRAY);
        }
        string best, roster;
        std::optional<V> rosterPoint;
        std::optional<V> playButton;
        bool lookedForPlay = false;
        bool powerPoints = false;
        double threshold = std::max(beforeInference ? .88 : .82, b.value("state_detection_confidence", .75));
        for (const auto &pat : v.patterns) {
            if (beforeInference && s.battleHud && pat.name != "brawl_pass_house")
                continue;
            if (beforeInference && pat.name != "lobby_menu" && pat.name != "brawl_pass_house" &&
                pat.name != "brawler_menu_search" && pat.name != "brawler_menu_heart" &&
                pat.name != "loading_logo" && pat.name != "exit_match_making" && pat.name != "powerpoint")
                continue;
            const auto rect = pat.roi & cv::Rect(0, 0, 960, 540);
            if (rect.width < pat.img.cols || rect.height < pat.img.rows)
                continue;
            cv::Mat result, region;
            if (battleCheck) {
                const auto source = [&](cv::Point p) {
                    return cv::Point(cvRound(p.x * rgb.cols / 960.), cvRound(p.y * rgb.rows / 540.));
                };
                const cv::Rect crop(source(rect.tl()), source(rect.br()));
                if (crop.empty())
                    continue;
                cv::resize(rgb(crop), region, rect.size(), 0, 0, cv::INTER_AREA);
                cv::cvtColor(region, region, cv::COLOR_RGB2GRAY);
            } else
                region = screen(rect);
            cv::matchTemplate(region, pat.img, result, cv::TM_CCOEFF_NORMED);
            double score = 0;
            cv::Point match;
            cv::minMaxLoc(result, nullptr, &score, nullptr, &match);
            if (pat.name == "powerpoint") {
                powerPoints = score >= .84;
                continue;
            }
            if (score >= .88 && (pat.name == "brawler_menu_search" || pat.name == "brawler_menu_heart")) {
                if (roster.empty() || pat.name == "brawler_menu_search")
                    roster = pat.name;
                if (pat.name == "brawler_menu_search")
                    rosterPoint = V(2 * (rect.x + match.x) + pat.img.cols, 2 * (rect.y + match.y) + pat.img.rows);
            }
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
        if (powerPoints && roster.empty() && (best.empty() || best == "brawl_pass_house" || best == "go_back_arrow")) {
            const auto select = cv::Rect(73 * rgb.cols / 960, 475 * rgb.rows / 540,
                                         145 * rgb.cols / 960, 32 * rgb.rows / 540);
            cv::Mat hsv, yellow;
            cv::cvtColor(rgb(select), hsv, cv::COLOR_RGB2HSV);
            cv::inRange(hsv, cv::Scalar(18, 170, 190), cv::Scalar(37, 255, 255), yellow);
            if (cv::countNonZero(yellow) >= .64 * yellow.total())
                return "powerpoint";
        }
        if ((best == "daily_wins" || best == "present_tree_star") && dailyGift(rgb))
            return "daily_gift";
        if (roster.empty() || (best != "brawl_pass_house" && best != "brawler_menu_search" &&
                               best != "brawler_menu_heart"))
            return best;
        cv::Mat color, hsv, white, red, redWrap;
        cv::resize(rgb, color, {960, 540}, 0, 0, cv::INTER_AREA);
        cv::inRange(color(cv::Rect(4, 514, 550, 20)), cv::Scalar(237, 237, 237), cv::Scalar(255, 255, 255), white);
        if (cv::countNonZero(white) >= .9 * white.total())
            return "brawler_search_input";
        cv::cvtColor(color(cv::Rect(841, 5, 35, 38)), hsv, cv::COLOR_RGB2HSV);
        cv::inRange(hsv, cv::Scalar(0, 180, 160), cv::Scalar(12, 255, 255), red);
        cv::inRange(hsv, cv::Scalar(174, 180, 160), cv::Scalar(179, 255, 255), redWrap);
        cv::bitwise_or(red, redWrap, red);
        if (cv::countNonZero(red) >= .26 * red.total()) {
            s.menuPoint = V(1716, 48);
            return hasBrawlerResult(screen) ? "brawler_search_results" : "brawler_search_empty";
        }
        s.menuPoint = rosterPoint;
        return roster;
    };
    const auto clearAbilities = [&] {
        v.previousAbilities = {};
        v.previousBattleFrame = -1;
    };
    if (ui) {
        const double before = now();
        const auto menu = detectUi(true);
        s.timing["screen_ms"] = (now() - before) * 1000;
        if (!menu.empty()) {
            s.state = menu;
            v.lineup = {};
            if (menu == "lobby_menu") {
                readScore(rgb, s);
                const double sx = rgb.cols / 800., sy = rgb.rows / 450.;
                const cv::Rect crop(cv::Point(cvRound(305 * sx), cvRound(375 * sy)),
                                    cv::Point(cvRound(371 * sx), cvRound(443 * sy)));
                cv::Mat roi, scores;
                cv::resize(rgb(crop), roi, {66, 68}, 0, 0, cv::INTER_AREA);
                double best = .18;
                v.lobbyMode.clear();
                for (const auto &icon : v.modeIcons) {
                    cv::matchTemplate(roi, icon.color, scores, cv::TM_SQDIFF_NORMED, icon.alpha);
                    double error = 0;
                    cv::minMaxLoc(scores, &error);
                    if (std::isfinite(error) && error < best) {
                        best = error;
                        v.lobbyMode = icon.name;
                    }
                }
                s.mode = v.lobbyMode;
            }
            clearAbilities();
            s.timing["total_ms"] = (now() - start) * 1000;
            return s;
        }
    }
    double prepStart = now();
    v.small.prepare(rgb, 640, 384);
    s.timing["prepare_ms"] = (now() - prepStart) * 1000;
    struct Inference {
        vector<Ort::Value> outputs;
        double prepareMs, runMs;
    };
    const auto infer = [&](Net &net, bool terrain) -> Inference {
        const double before = now();
        if (terrain)
            v.large.prepare(rgb, 832, 480);
        const double prepared = now();
        auto output = net.run(terrain ? v.large : v.small);
        return {std::move(output), (prepared - before) * 1000, (now() - prepared) * 1000};
    };
    std::future<Inference> terrainInference;
    std::future<ProjectileMask> projectileMask;
    if (ui && s.battleHud && std::thread::hardware_concurrency() >= 12) {
        const auto terrain = std::ranges::find_if(v.nets, [](const auto &net) {
            return net->provider == "cpu" && net->meta["handler"] == "terrain";
        });
        if (terrain != v.nets.end())
            terrainInference = std::async(std::launch::async, [&infer, net = *terrain] { return infer(*net, true); });
    }
    double post = 0, terrainPost = 0;
    for (auto &n : v.nets) {
        bool terrain = n->meta["handler"] == "terrain";
        if (ui && n->meta["id"] != "mainInGameModel" && !s.get("player"))
            continue;
        auto [r, prepareMs, runMs] = terrain && terrainInference.valid() ? terrainInference.get() : infer(*n, terrain);
        if (terrain)
            s.timing["prepare_ms"] = s.timing.at("prepare_ms").get<double>() + prepareMs;
        auto &i = terrain ? v.large : v.small;
        double after = now();
        s.timing[n->meta["id"].get<string>()] = runMs;
        if (!terrain) {
            pose(s, n->meta, i, r.at(0), b.value("entity_detection_confidence", .55), t);
            if (n->meta["id"] == "mainInGameModel") {
                resolveOpposingSpawnables(s, rgb);
                if (const auto *player = s.get("player"); ui && s.battleHud && player && v.parallelScan) {
                    try {
                        projectileMask = std::async(std::launch::async, scanProjectiles, rgb, player->p);
                    } catch (const std::system_error &) {
                        v.parallelScan = false;
                    }
                }
                if (ui && !s.battleHud) {
                    const auto menu = detectUi(false);
                    const bool namedResult = menu == "victory" || menu == "defeat" || menu == "draw" ||
                                             menu == "1st" || menu == "2nd" || menu == "3rd" ||
                                             menu == "3rd_alt" || menu == "4th";
                    const bool safeExit = menu != "showdown_exit" || defeatBanner(rgb);
                    const bool ambiguous = menu == "showdown_exit" || menu.starts_with("brawler_");
                    if (!namedResult && showdownResult(rgb, s.resultPlace)) {
                        s.state = "showdown_result";
                        s.menuPoint.reset();
                    } else if (!menu.empty() && safeExit && (!s.get("player") || !ambiguous))
                        s.state = menu;
                    else
                        s.menuPoint.reset();
                    if (s.state == "unknown" && !s.movementHud && dailyReward(rgb))
                        s.state = "daily_reward";
                    readScore(rgb, s);
                    if (namedResult || s.state == "showdown_result")
                        v.lineup = {};
                    if (s.state == "unknown" && s.movementHud) {
                        if (const auto *player = s.get("player"); player && player->confidence >= .7)
                            readPlayerHud(rgb, player->p, s);
                    }
                    clearAbilities();
                    s.timing["post_ms"] = (now() - after) * 1000;
                    s.timing["total_ms"] = (now() - start) * 1000;
                    return s;
                }
            }
        } else {
            check(r.size() == 2 && r[0].GetTensorTypeAndShapeInfo().GetElementCount() == size_t(i.w * i.h) &&
                      r[1].GetTensorTypeAndShapeInfo().GetElementCount() == size_t(i.w * i.h),
                  "Invalid terrain size");
            auto ids = r[0].GetTensorData<uint8_t>();
            auto conf = r[1].GetTensorData<float>();
            float cutoff = b.value("wall_detection_confidence", .6f);
            const auto offset = i.y * i.w + i.x;
            s.terrain = terrainMask(ids + offset, conf + offset, i.rw, i.rh, i.w, cutoff);
        }
        const auto elapsed = now() - after;
        if (terrain)
            terrainPost = elapsed;
        post += elapsed;
    }
    s.timing["post_ms"] = post * 1000;
    s.timing["terrain_post_ms"] = terrainPost * 1000;
    s.timing["units_post_ms"] = (post - terrainPost) * 1000;
    if (auto p = s.get("player")) {
        const double abilityStart = now();
        s.state = "match";
        s.mode = v.lobbyMode;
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
        s.timing["abilities_ms"] = (now() - abilityStart) * 1000;
        if (ui) {
            const double before = now();
            readGemHud(rgb, s, p->p);
            readBallHud(rgb, s);
            const double ball = now();
            readPlayerHud(rgb, p->p, s);
            s.timing["player_hud_ms"] = (now() - ball) * 1000;
            s.timing["ball_hud_ms"] = (ball - before) * 1000;
            const double team = now();
            readTeamHealth(rgb, s, p->p);
            v.lineup.identify(rgb, s);
            readShowdownHud(rgb, s);
            s.timing["team_hud_ms"] = (now() - team) * 1000;
        }
        if (ui && v.cfg.at("native").value("pathfinding", false) && !s.terrain.empty()) {
            const double before = now();
            const auto mask = projectileMask.valid() ? projectileMask.get() : scanProjectiles(rgb, p->p);
            const double readyAt = now();
            s.projectiles = filterProjectiles(mask, s, p->p);
            readThreats(rgb, s, p->p);
            s.timing["projectiles_ms"] = (mask.elapsed + now() - readyAt) * 1000;
            s.timing["projectile_wait_ms"] = (readyAt - before) * 1000;
            s.timing["projectile_scan_ms"] = mask.elapsed * 1000;
        }
        const double gasStart = now();
        s.gas = s.gasDirection(p->p);
        s.timing["gas_ms"] = (now() - gasStart) * 1000;
    } else {
        clearAbilities();
        if (terrainInference.valid())
            terrainInference.wait();
    }
    s.timing["total_ms"] = (now() - start) * 1000;
    return s;
}

// Robust translation from textured background patches in 320x180 grayscale images.
V estimateCamera(const cv::Mat &before, const cv::Mat &after, const Scene &scene, bool *reliable) {
    if (reliable)
        *reliable = false;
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
    const bool matches = agree >= .65 * dx.size();
    if (reliable)
        *reliable = matches;
    return matches ? shift * 6 : V{};
}

V updateCamera(cv::Mat &background, const cv::Mat &rgb, Scene &scene) {
    scene.cameraReliable = false;
    if (scene.state != "match") {
        background.release();
        return {};
    }
    cv::Mat reduced = scene.preview, gray;
    if (reduced.empty())
        cv::resize(rgb, reduced, {320, 180}, 0, 0, cv::INTER_AREA);
    cv::cvtColor(reduced, gray, cv::COLOR_RGB2GRAY);
    const V shift = estimateCamera(background, gray, scene, &scene.cameraReliable);
    background = std::move(gray);
    return shift;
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
