#include "core.hpp"
#include "ipc.hpp"
namespace {
std::atomic<bool> quit = false;
BOOL WINAPI signalHandler(DWORD) {
    quit = true;
    return TRUE;
}
int serve(fs::path cfg) {
    auto single = uniqueProcess("engine");
    if (!single.h)
        return ready() ? 0 : 2;
    Service service(cfg);
    httplib::Server server;
    auto secret = token();
    server.new_task_queue = []() { return new httplib::ThreadPool(5); };
    server.set_payload_max_length(2 * 1024 * 1024);
    server.set_read_timeout(5);
    std::mutex cacheLock;
    std::deque<std::pair<string, J>> cache;
    server.Post("/v1", [&](const httplib::Request &req, httplib::Response &res) {
        if (req.get_header_value("X-CPyla-Key") != secret || req.has_header("Origin")) {
            res.status = 403;
            return;
        }
        try {
            auto input = J::parse(req.body);
            string id = input.at("id"), path = input.at("path");
            check(input.at("v") == 1 && !id.empty() && id.size() <= 128 && safeSerial(input.at("device")),
                  "Protocol");
            J out;
            bool exit = path == "shutdown";
            if (exit || path == "ping")
                out = {{"ok", true}};
            else if (input.value("method", "GET") == "GET")
                out = service.dispatch(input);
            else {
                lock_guard g(cacheLock);
                auto key = input.at("device").get<string>() + "|" + id;
                auto hit =
                    std::find_if(cache.begin(), cache.end(), [&](auto &pair) { return pair.first == key; });
                if (hit != cache.end())
                    out = hit->second;
                else {
                    out = service.dispatch(input);
                    cache.emplace_back(key, out);
                    if (cache.size() > 64)
                        cache.pop_front();
                }
            }
            res.set_content(
                J{{"v", 1}, {"id", id}, {"result", out}}.dump(-1, ' ', false, J::error_handler_t::replace),
                "application/json");
            if (exit)
                quit = true;
        } catch (...) {
            res.status = 400;
        }
    });
    auto port = server.bind_to_any_port("127.0.0.1");
    check(port > 0, "Cannot bind engine");
    SetConsoleCtrlHandler(signalHandler, TRUE);
    std::jthread listener([&] {
        server.listen_after_bind();
        quit = true;
    });
    writeFile(local() / "engine.json",
              J{{"port", port}, {"key", secret}, {"pid", GetCurrentProcessId()}}.dump());
    std::cout << "CPyla engine ready on loopback. Use --command status or --command exit." << std::endl;
    while (!quit)
        std::this_thread::sleep_for(100ms);
    server.stop();
    listener.join();
    service.shutdown();
    fs::remove(local() / "engine.json");
    return 0;
}
} // namespace
int wmain(int argc, wchar_t **argv) try {
    SetConsoleOutputCP(CP_UTF8);
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    WSADATA wsa{};
    check(WSAStartup(MAKEWORD(2, 2), &wsa) == 0, "Winsock");
    cv::setNumThreads(2);
    fs::path cfg = "cfg", trace, packetFile, body, reference;
    string command, device = "default", provider, path, method = "GET", model;
    fs::path install;
    bool restore = false;
    bool test = false, bench = false, step = false, gpu = false;
    int loops = 0;
    auto origin = fs::current_path();
    if (fs::exists(home() / "cfg") || !fs::exists("cfg"))
        fs::current_path(home());
    for (int i = 1; i < argc; i++) {
        string flag = utf(argv[i]);
        auto arg = [&] {
            check(i + 1 < argc, "Missing value: " + flag);
            return utf(argv[++i]);
        };
        if (flag == "--help" || flag == "-h") {
            std::cout << R"(cpyla-engine.exe [--headless | --no-webapp] [--config CFG_DIRECTORY]
  --self-test | --benchmark [--loops N] [--provider cpu|gpu|cuda|tensorrt]
  --install-model ID MODEL.onnx | --restore-model ID (engine stopped)
  --decode FILE.h264p [--nvdec] | --replay FILE.json [--step] [--compare RESULT.json]
  --command devices|status|start|pause|resume|stop|queue|history|logs|exit [--device SERIAL]
  --request GET|PUT|POST|DELETE /api/... [--body JSON_FILE] [--device SERIAL]
Start the engine once, then use --command or --request from another console.
)";
            return 0;
        } else if (flag == "--self-test")
            test = true;
        else if (flag == "--benchmark")
            bench = true;
        else if (flag == "--loops") {
            const auto count = arg();
            check(!count.empty() && count.size() <= 5 && count.find_first_not_of("0123456789") == string::npos,
                  "Expected --loops 1..10000");
            loops = std::stoi(count);
            check(loops > 0 && loops <= 10000, "Expected --loops 1..10000");
        } else if (flag == "--step")
            step = true;
        else if (flag == "--nvdec")
            gpu = true;
        else if (flag == "--install-model") {
            model = arg();
            install = origin / path8(arg());
        } else if (flag == "--restore-model") {
            model = arg();
            restore = true;
        } else if (flag == "--decode")
            packetFile = origin / path8(arg());
        else if (flag == "--replay")
            trace = origin / path8(arg());
        else if (flag == "--compare")
            reference = origin / path8(arg());
        else if (flag == "--config")
            cfg = origin / path8(arg());
        else if (flag == "--body")
            body = origin / path8(arg());
        else if (flag == "--command")
            command = arg();
        else if (flag == "--device")
            device = arg();
        else if (flag == "--provider")
            provider = arg();
        else if (flag == "--request") {
            method = arg();
            path = arg();
        } else
            check(flag == "--no-console" || flag == "--headless" || flag == "--no-webapp" ||
                      flag == "--serve",
                  "Unknown option: " + flag);
    }
    check(!loops || bench, "--loops requires --benchmark");
    check(!step || !trace.empty(), "--step requires --replay");
    check(reference.empty() || !trace.empty(), "--compare requires --replay");
    const int offline = int(!trace.empty()) + int(test) + int(bench);
    check(!offline || (offline == 1 && command.empty() && path.empty() && model.empty() && packetFile.empty()),
          "Choose a single offline command");
    J out;
    if (!model.empty()) {
        auto lock = uniqueProcess("engine");
        check(lock.h, "Stop the engine before changing models");
        out = chooseModel(model, install, restore);
    } else if (!command.empty() || !path.empty()) {
        if (!command.empty()) {
            if (command == "exit") {
                path = "shutdown";
                method = "POST";
            } else if (command == "devices")
                path = "/api/adb/devices";
            else if (command == "history" || command == "queue")
                path = "/api/" + command;
            else {
                if (command == "resume")
                    command = "start";
                path = "/api/runtime/" + command;
                if (command != "status" && command != "logs")
                    method = "POST";
            }
        }
        out = rpc({{"path", path},
                   {"method", method},
                   {"device", device},
                   {"body", body.empty() ? J::object() : load(body)}});
    } else if (!packetFile.empty())
        out = decodeTest(packetFile, gpu);
    else if (test || bench || !trace.empty()) {
        auto config = settings(cfg);
        if (const auto *offlineProvider = _wgetenv(L"CPYLA_OFFLINE_PROVIDER");
            provider.empty() && offlineProvider && *offlineProvider)
            provider = utf(offlineProvider);
        if (provider != "")
            config["general"]["cpu_or_gpu"] = provider;
        out = test ? selfTest(config) : bench ? benchmark(config, loops ? loops : 100) : replay(trace, config, step);
        if (!reference.empty()) {
            auto comparison = compareReplay(J::parse(read(reference, 128 << 20)), out);
            out["ok"] = comparison.at("equal");
            out["comparison"] = std::move(comparison);
        }
    } else
        return serve(cfg);
    std::cout << out.dump(2) << std::endl;
    return out.value("ok", true) ? 0 : 2;
} catch (std::exception &e) {
    std::cerr << "CPyla: " << e.what() << std::endl;
    return 1;
}
