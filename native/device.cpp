#include "core.hpp"
#include <regex>
#include <ws2tcpip.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libswscale/swscale.h>
}
namespace {
void put(vector<uint8_t> &v, uint64_t n, int count) {
    for (int i = count - 1; i >= 0; i--)
        v.push_back(uint8_t(n >> (8 * i)));
}
uint64_t get(const uint8_t *p, int n) {
    uint64_t v = 0;
    while (n--)
        v = v * 256 + *p++;
    return v;
}
struct Decoder {
    AVCodecContext *ctx = nullptr;
    AVFrame *frame = av_frame_alloc(), *host = av_frame_alloc();
    AVPacket *pkt = av_packet_alloc();
    SwsContext *sws = nullptr;
    bool hw = false, used = false;
    Decoder() = default;
    Decoder(const Decoder &) = delete;
    void init(bool gpu) {
        auto codec = avcodec_find_decoder(AV_CODEC_ID_H264);
        check(codec, "H.264 unavailable");
        ctx = avcodec_alloc_context3(codec);
        check(ctx && frame && host && pkt, "Allocation failed");
        ctx->thread_count = 1;
        ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
        if (gpu &&
            av_hwdevice_ctx_create(&ctx->hw_device_ctx, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, 0) >= 0) {
            hw = true;
            ctx->get_format = [](AVCodecContext *, const AVPixelFormat *list) {
                auto first = *list;
                for (; *list != AV_PIX_FMT_NONE; list++)
                    if (*list == AV_PIX_FMT_CUDA)
                        return *list;
                return first;
            };
        }
        check(avcodec_open2(ctx, codec, nullptr) >= 0, "H.264 open failed");
    }
    ~Decoder() {
        sws_freeContext(sws);
        av_frame_free(&frame);
        av_frame_free(&host);
        av_packet_free(&pkt);
        avcodec_free_context(&ctx);
    }
    template <class F> void push(std::span<const uint8_t> data, F emit, bool convert = true) {
        av_packet_unref(pkt);
        if (!data.empty()) {
            check(data.size() <= 16 * 1024 * 1024 && av_new_packet(pkt, int(data.size())) >= 0,
                  "H.264 packet size");
            memcpy(pkt->data, data.data(), data.size());
        }
        check(avcodec_send_packet(ctx, data.empty() ? nullptr : pkt) >= 0, "H.264 send failed");
        while (true) {
            int r = avcodec_receive_frame(ctx, frame);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF)
                break;
            check(r >= 0, "Invalid bitstream");
            if (!convert)
                continue;
            auto f = frame;
            if (f->format == AV_PIX_FMT_CUDA) {
                av_frame_unref(host);
                check(av_hwframe_transfer_data(host, frame, 0) >= 0, "CUDA download failed");
                f = host;
                used = true;
            }
            check(f->width > 0 && f->width <= 8192 && f->height > 0 && f->height <= 4096, "Video size");
            sws =
                sws_getCachedContext(sws, f->width, f->height, AVPixelFormat(f->format), f->width, f->height,
                                     AV_PIX_FMT_RGB24, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
            check(sws, "sws_getCachedContext");
            cv::Mat rgb(f->height, f->width, CV_8UC3);
            uint8_t *dst[] = {rgb.data, nullptr, nullptr, nullptr};
            int stride[] = {int(rgb.step), 0, 0, 0};
            check(sws_scale(sws, f->data, f->linesize, 0, f->height, dst, stride) == f->height,
                  "RGB conversion");
            emit(std::move(rgb));
        }
    }
};
struct Sock {
    SOCKET s = INVALID_SOCKET;
    Sock() {
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        check(s != INVALID_SOCKET, "Socket creation failed");
    }
    Sock(const Sock &) = delete;
    ~Sock() { closesocket(s); }
    void connectLocal(int port, int timeout) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(u_short(port));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        check(connect(s, (sockaddr *)&a, sizeof a) == 0, "ADB forward unavailable");
        int flag = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&flag, sizeof flag);
        for (int opt : {SO_RCVTIMEO, SO_SNDTIMEO})
            setsockopt(s, SOL_SOCKET, opt, (char *)&timeout, sizeof timeout);
    }
    void receive(std::span<uint8_t> bytes) {
        while (!bytes.empty()) {
            int n = recv(s, (char *)bytes.data(), int(bytes.size()), 0);
            check(n > 0, "Video disconnected or timed out");
            bytes = bytes.subspan(n);
        }
    }
    void sendAll(std::span<const uint8_t> bytes) {
        while (!bytes.empty()) {
            int n = send(s, (const char *)bytes.data(), int(bytes.size()), 0);
            check(n > 0, "Control disconnected");
            bytes = bytes.subspan(n);
        }
    }
};
fs::path adbExe() {
    return fs::absolute("platform-tools/adb.exe");
}
string adb(string args, int timeout = 5000) {
    auto file = local() / ("adb-" + token() + ".tmp");
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Handle tmp(CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                           &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                           nullptr));
    check(tmp.h != INVALID_HANDLE_VALUE, "Temporary output unavailable");
    auto h = spawn(adbExe(), path8(args).wstring(), tmp.h);
    if (WaitForSingleObject(h.h, timeout) != WAIT_OBJECT_0) {
        TerminateProcess(h.h, 1);
        throw runtime_error("ADB timeout");
    }
    DWORD code = 0;
    GetExitCodeProcess(h.h, &code);
    SetFilePointer(tmp.h, 0, nullptr, FILE_BEGIN);
    char data[65536];
    DWORD n = 0;
    ReadFile(tmp.h, data, sizeof data, &n, nullptr);
    check(code == 0, "ADB failed: " + string(data, n).substr(0, 200));
    return string(data, n);
}
struct Forward {
    string prefix;
    int port;
    explicit Forward(string p) : prefix(p), port(std::stoi(adb(p + "forward tcp:0 localabstract:scrcpy"))) {
        check(port > 0 && port < 65536, "Invalid forward port");
    }
    ~Forward() {
        try {
            adb(prefix + "forward --remove tcp:" + std::to_string(port), 1500);
        } catch (...) {
        }
    }
};
struct Guard {
    Handle h;
    explicit Guard(string s)
        : h(CreateMutexW(nullptr, TRUE, path8("Local\\CPyla-serial-" + hexId(s)).c_str())) {
        check(h.h && GetLastError() != ERROR_ALREADY_EXISTS, "Device already in use");
    }
};
} // namespace
static string gameShell(const string &serial, const string &package) {
    check(safeSerial(serial) && package.size() <= 180 &&
              std::regex_match(package, std::regex("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z][A-Za-z0-9_]*)+")),
          "Invalid game package or serial");
    return "-s " + serial + " shell ";
}
bool gameRunning(const string &serial, const string &package) {
    const auto reply = adb(gameShell(serial, package) + "pidof " + package + " || echo MISSING");
    if (reply.starts_with("MISSING"))
        return false;
    check(!reply.empty() && reply.front() >= '0' && reply.front() <= '9', "Game probe failed");
    return true;
}
void openGame(const string &serial, const string &package, bool restart) {
    const auto shell = gameShell(serial, package);
    std::istringstream lines(adb(shell +
                                 "cmd package resolve-activity --brief -a android.intent.action.MAIN "
                                 "-c android.intent.category.LAUNCHER -p " +
                                 package));
    string component;
    for (string line; std::getline(lines, line);)
        if (line.starts_with(package + "/"))
            component = line.substr(0, line.find_first_of("\r\n"));
    check(std::regex_match(component, std::regex("[A-Za-z0-9_.]+/[A-Za-z0-9_.]+")), "Missing game activity");
    const auto result = adb(shell + "am start " + (restart ? "-S " : "") + "-n " + component);
    check(result.find("Error") == string::npos && result.find("Starting:") != string::npos,
          "Game launch failed");
}
J devices(int port) {
    if (port > 0 && port < 65536 && port != 5037)
        adb("connect 127.0.0.1:" + std::to_string(port));
    std::istringstream input(adb("devices"));
    string line;
    J a = J::array();
    while (std::getline(input, line)) {
        std::istringstream in(line);
        string serial, status;
        in >> serial >> status;
        if (status != "device" || !safeSerial(serial))
            continue;
        auto pos = serial.find_last_of(":-");
        J p = nullptr;
        if (pos != string::npos)
            try {
                p = std::stoi(serial.substr(pos + 1));
            } catch (...) {
            }
        a.push_back({{"serial", serial}, {"port", p}});
    }
    return a;
}
vector<uint8_t> packet(const Event &e, Transform tr) {
    vector<uint8_t> v;
    if (e.keycode) {
        v = {0, uint8_t(e.action)};
        put(v, e.keycode, 4);
        put(v, 0, 4);
        put(v, 0, 4);
        return v;
    }
    if (!e.text.empty()) {
        check(e.text.size() < 256, "Search text");
        v.push_back(1);
        put(v, e.text.size(), 4);
        v.insert(v.end(), e.text.begin(), e.text.end());
        return v;
    }
    auto p = tr.screen(e.point);
    check(p.x >= 0 && p.x < tr.width && p.y >= 0 && p.y < tr.height, "Button outside frame");
    v.push_back(2);
    v.push_back(uint8_t(e.action));
    put(v, e.pointer, 8);
    put(v, int(p.x), 4);
    put(v, int(p.y), 4);
    put(v, tr.width, 2);
    put(v, tr.height, 2);
    put(v, e.action == 1 ? 0 : 65535, 2);
    put(v, 1, 4);
    put(v, e.action == 1 ? 0 : 1, 4);
    return v;
}
J decodeTest(fs::path path, bool gpu) {
    string data = read(path, 128 << 20);
    Decoder decoder;
    decoder.init(gpu);
    size_t pos = 0;
    int count = 0;
    double start = now();
    J ms = J::array();
    auto emit = [&](cv::Mat frame) {
        check(!frame.empty(), "No pixels");
        count++;
    };
    while (pos + 4 <= data.size()) {
        auto n = get((const uint8_t *)data.data() + pos, 4);
        pos += 4;
        check(n > 0 && n <= data.size() - pos, "Truncated packet");
        double before = now();
        decoder.push({(const uint8_t *)data.data() + pos, size_t(n)}, emit);
        ms.push_back(1000 * (now() - before));
        pos += n;
    }
    check(pos == data.size(), "Truncated header");
    decoder.push({}, emit);
    check(count > 0, "No decoded frames");
    auto elapsed = 1000 * (now() - start);
    std::sort(ms.begin(), ms.end());
    return {{"frames", count},
            {"decoder", decoder.used ? "NVDEC" : "CPU"},
            {"ms", elapsed},
            {"p50_ms", ms[ms.size() / 2]},
            {"p95_ms", ms[ms.size() * 95 / 100]}};
}
void Device::run(std::stop_token stop, const J &cfg, std::function<Decision(Frame &, uint64_t)> decide,
                 std::function<void(const J &)> report) {
    check(safeSerial(serial), "Invalid serial");
    Guard guard(serial);
    static std::atomic<int> activeDevices = 0;
    struct Activity {
        Activity() { ++activeDevices; }
        ~Activity() { --activeDevices; }
    } activity;
    auto options = cfg.at("native");
    bool gpu = options.value("nvdec", false);
    for (int attempt = 0; !stop.stop_requested(); attempt++) {
        auto gen = ++generation;
        try {
            string p = "-s " + serial + " ";
            check(adb(p + "get-state").starts_with("device"), "Offline: " + serial);
            string jar = "/data/local/tmp/cpyla-2.4.jar";
            adb(p + "push scrcpy/scrcpy-server.jar " + jar);
            auto server = spawn(
                adbExe(), path8(p + "shell CLASSPATH=" + jar +
                                " app_process / com.genymobile.scrcpy.Server 2.4 log_level=warn max_fps=60 "
                                "video_bit_rate=8000000 tunnel_forward=true send_frame_meta=true "
                                "send_codec_meta=true audio=false control=true clipboard_autosync=false")
                              .wstring());
            Forward forward(p);
            std::unique_ptr<Sock> video;
            for (int i = 0; i < 35 && !stop.stop_requested(); i++) {
                try {
                    video = std::make_unique<Sock>();
                    video->connectLocal(forward.port, 600);
                    uint8_t dummy[1];
                    video->receive(dummy);
                    check(!dummy[0], "Bad scrcpy sync");
                    break;
                } catch (...) {
                    video.reset();
                    std::this_thread::sleep_for(100ms);
                }
            }
            if (stop.stop_requested())
                return;
            check(bool(video), "scrcpy 2.4 handshake failed");
            Sock control;
            control.connectLocal(forward.port, 500);
            int timeout = 4000;
            setsockopt(video->s, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof timeout);
            uint8_t meta[76];
            video->receive(meta);
            check(get(meta + 64, 4) == 0x68323634, "Expected H.264");
            Transform tr{int(get(meta + 68, 4)), int(get(meta + 72, 4)), options.value("left", 0),
                         options.value("top", 0)};
            check(tr.width > tr.height && tr.width <= 8192 && tr.height > 0 && tr.top >= 0 && tr.left >= 0 &&
                      tr.top * 2 < tr.height && tr.left * 2 < tr.width,
                  "Landscape calibration required");
            check(std::abs(double(tr.width - 2 * tr.left) / (tr.height - 2 * tr.top) - 16. / 9.) < .08,
                  "Adjust margins to the active 16:9 play area");
            Decoder decoder;
            decoder.init(gpu);
            std::mutex mx;
            std::condition_variable cv;
            std::optional<Frame> latest;
            std::optional<std::pair<Decision, Frame>> action;
            std::exception_ptr failure;
            std::atomic<int> dropped = 0, stale = 0;
            std::atomic<int> moveStarts = 0, moveStops = 0, moveTimeouts = 0;
            std::atomic<int> attackPresses = 0, aimedSupers = 0, ballKicks = 0, clearances = 0;
            std::atomic<int> superPresses = 0, gadgetPresses = 0, hyperchargePresses = 0;
            std::atomic<int> bushShots = 0;
            std::atomic<double> inputAge = 0, dragSent = -1;
            std::atomic<int> skippedConversions = 0;
            std::atomic<double> interruptedCharge = -1;
            std::deque<double> decisions, deliveries;
            std::mutex statsLock;
            int processed = 0;
            double began = now();
            std::atomic<bool> hardware = false;
            auto percentiles = [](const std::deque<double> &samples) {
                if (samples.empty())
                    return J(nullptr);
                vector<double> sorted(samples.begin(), samples.end());
                std::sort(sorted.begin(), sorted.end());
                J values;
                for (int p : {50, 95, 99})
                    values["p" + std::to_string(p)] = sorted[(sorted.size() - 1) * p / 100];
                return values;
            };
            auto fail = [&] {
                lock_guard lock(mx);
                failure = std::current_exception();
                cv.notify_all();
            };
            std::jthread reader([&](std::stop_token finish) {
                try {
                    vector<uint8_t> config;
                    uint64_t id = 0;
                    bool waitKey = true;
                    double convertedAt = -1;
                    while (!finish.stop_requested() && !stop.stop_requested()) {
                        const auto g = generation.load();
                        WSAPOLLFD poller{video->s, POLLRDNORM, 0};
                        const int ready = WSAPoll(&poller, 1, 200);
                        check(ready >= 0, "Video socket unavailable");
                        if (!ready)
                            continue;
                        uint8_t h[12];
                        video->receive(h);
                        auto flags = get(h, 8), n = get(h + 8, 4);
                        check(n && n <= 12 * 1024 * 1024, "Invalid scrcpy packet size");
                        vector<uint8_t> data(n);
                        video->receive(data);
                        double arrival = now();
                        if (flags >> 63) {
                            config = std::move(data);
                            waitKey = true;
                            continue;
                        }
                        if (waitKey && !(flags & (1ULL << 62)))
                            continue;
                        waitKey = false;
                        if (!config.empty()) {
                            config.insert(config.end(), data.begin(), data.end());
                            data = std::move(config);
                            config.clear();
                        }
                        const int live = activeDevices.load();
                        if (live > 1 && arrival - convertedAt < 1. / std::max(12, 60 / live)) {
                            decoder.push(data, [](cv::Mat) {}, false);
                            ++skippedConversions;
                            continue;
                        }
                        convertedAt = arrival;
                        decoder.push(data, [&](cv::Mat rgb) {
                            check(rgb.cols == tr.width && rgb.rows == tr.height, "Resolution changed");
                            hardware = decoder.used;
                            lock_guard lock(mx);
                            if (latest)
                                dropped++;
                            latest = Frame{
                                ++id,           g,     arrival, now(), int64_t(flags & ((1ULL << 62) - 1)),
                                std::move(rgb), serial};
                            cv.notify_all();
                        });
                    }
                } catch (...) {
                    fail();
                }
            });
            std::jthread sender([&](std::stop_token finish) {
                const double maxAge = options.value("max_age_ms", 180) / 1000.;
                InputTimeline timeline(cfg.at("buttons"), maxAge, gen);
                bool newPress = false;
                auto send = [&](const Event &e) {
                    control.sendAll(packet(e, tr));
                    if (e.pointer == 1) {
                        if (e.action == 0) {
                            newPress = true;
                            ++moveStarts;
                        } else if (e.action == 2 && newPress) {
                            dragSent = now();
                            newPress = false;
                        } else if (e.action == 1)
                            ++moveStops;
                    }
                    if (e.action == 0) {
                        if (e.pointer == 2)
                            ++attackPresses;
                        else if (e.pointer == 3)
                            ++superPresses;
                        else if (e.pointer == 4)
                            ++gadgetPresses;
                        else if (e.pointer == 5)
                            ++hyperchargePresses;
                    }
                    if (e.bushShot && e.action == 1)
                        ++bushShots;
                    if (e.pointer == 3 && e.action == 2)
                        ++aimedSupers;
                    if (e.kick && e.action == 1) {
                        ++ballKicks;
                        if (e.clearance)
                            ++clearances;
                    }
                };
                try {
                    while (!finish.stop_requested() && !stop.stop_requested()) {
                        std::unique_lock lock(mx);
                        cv.wait_for(lock, 2ms, [&] { return action.has_value() || failure; });
                        if (failure)
                            break;
                        auto cmd = std::exchange(action, {});
                        cv.notify_all();
                        lock.unlock();
                        double t = now();
                        const auto current = generation.load();
                        if (finish.stop_requested() || stop.stop_requested())
                            break;
                        if (cmd) {
                            auto &[d, f] = *cmd;
                            if (timeline.submit(d, f.received, f.generation, t, current, send)) {
                                inputAge = (now() - f.received) * 1000;
                                lock_guard g(statsLock);
                                deliveries.push_back(inputAge.load());
                                if (deliveries.size() > 600)
                                    deliveries.pop_front();
                            }
                        } else
                            timeline.tick(t, current, send);
                        stale = timeline.rejected;
                        interruptedCharge = timeline.interruptedCharge;
                        moveTimeouts = timeline.timeouts;
                    }
                    timeline.clear(now(), send);
                } catch (...) {
                    fail();
                    try {
                        timeline.clear(now(), send);
                    } catch (...) {
                        // The transport can already be disconnected. The next generation owns fresh controls.
                    }
                }
            });
            struct Interrupt {
                SOCKET s;
                ~Interrupt() { shutdown(s, SD_BOTH); }
            } interrupt{video->s};
            double lastReport = 0;
            while (!stop.stop_requested()) {
                std::unique_lock lock(mx);
                cv.wait_for(lock, 100ms, [&] { return latest.has_value() || failure; });
                if (failure)
                    std::rethrow_exception(failure);
                if (!latest) {
                    lock.unlock();
                    Frame idle;
                    idle.received = now();
                    idle.generation = generation.load();
                    decide(idle, gen);
                    continue;
                }
                Frame f = std::move(*latest);
                latest.reset();
                lock.unlock();
                if (f.generation != generation)
                    continue;
                f.interruptedCharge = interruptedCharge.load();
                f.dragSent = dragSent.load();
                auto d = decide(f, gen);
                double age = (now() - f.received) * 1000;
                processed++;
                decisions.push_back(age);
                if (decisions.size() > 600)
                    decisions.pop_front();
                f.rgb.release();
                lock.lock();
                while (action && !failure && !stop.stop_requested() && generation == f.generation)
                    cv.wait_for(lock, 10ms);
                if (!action && !failure && !stop.stop_requested() && generation == f.generation) {
                    action.emplace(std::move(d), f);
                    cv.notify_all();
                }
                lock.unlock();
                if (now() - lastReport > .4) {
                    J times;
                    {
                        lock_guard g(statsLock);
                        times = percentiles(deliveries);
                    }
                    report({{"fps_decoded", (f.id + skippedConversions.load()) / (now() - began)},
                            {"skipped_rgb_conversions", skippedConversions.load()},
                            {"active_devices", activeDevices.load()},
                            {"fps_processed", processed / (now() - began)},
                            {"frame_age_at_decision_ms", percentiles(decisions)},
                            {"receive_to_send_ms", times},
                            {"decoder", hardware.load() ? "NVDEC" : "CPU"},
                            {"pts_device_us", f.pts},
                            {"frame_id", f.id},
                            {"received", f.received},
                            {"age_ms", age},
                            {"decode_ms", 1000 * (f.decoded - f.received)},
                            {"input_age_ms", inputAge.load()},
                            {"dropped", dropped.load()},
                            {"stale", stale.load()},
                            {"movement_presses", moveStarts.load()},
                            {"movement_releases", moveStops.load()},
                            {"movement_timeouts", moveTimeouts.load()},
                            {"attack_presses", attackPresses.load()},
                            {"super_presses", superPresses.load()},
                            {"gadget_presses", gadgetPresses.load()},
                            {"hypercharge_presses", hyperchargePresses.load()},
                            {"bush_shots", bushShots.load()},
                            {"aimed_supers", aimedSupers.load()},
                            {"ball_kicks", ballKicks.load()},
                            {"ball_clearances", clearances.load()},
                            {"size", {tr.width, tr.height}},
                            {"retries", attempt}});
                    lastReport = now();
                }
            }
            return;
        } catch (const std::logic_error &) {
            throw;
        } catch (const std::exception &e) {
            if (stop.stop_requested())
                return;
            report({{"retries", attempt}, {"connection_error", e.what()}});
            if (attempt >= 3)
                throw;
            gpu = false;
            for (int i = 0; i < (10 << attempt) && !stop.stop_requested(); i++)
                std::this_thread::sleep_for(100ms);
        }
    }
}
