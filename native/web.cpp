#include "ipc.hpp"
void openBrowser(int port);
namespace {
using Req = httplib::Request;
using Res = httplib::Response;
void answer(Res &res, J result) {
    res.status = result.value("_status", 200);
    result.erase("_status");
    res.set_content(result.dump(-1, ' ', false, J::error_handler_t::replace), "application/json");
}
void reject(Res &res, int status, string code, string what) {
    answer(res, {{"_status", status}, {"ok", false}, {"code", code}, {"message", what}});
}
void file(Res &res, const fs::path &root, string name) {
    static const std::map<string, string> types = {{".js", "text/javascript; charset=utf-8"},
                                                   {".css", "text/css; charset=utf-8"},
                                                   {".png", "image/png"},
                                                   {".jpg", "image/jpeg"},
                                                   {".svg", "image/svg+xml"},
                                                   {".webp", "image/webp"},
                                                   {".ico", "image/x-icon"},
                                                   {".woff2", "font/woff2"}};
    res.status = 404;
    if (name.size() > 240 || name.find_first_of("\\:") != string::npos || name.find('\0') != string::npos)
        return;
    auto path = root;
    for (auto &c : path8(name)) {
        if (!leaf(utf(c)) || c.has_root_path())
            return;
        path /= c;
        if (fs::is_symlink(path))
            return;
    }
    auto it = types.find(utf(path.extension()));
    if (it == types.end() || !fs::is_regular_file(path))
        return;
    res.set_content(read(path), it->second);
    res.status = 200;
}
} // namespace
void nativeWeb(bool open) {
    httplib::Server server;
    server.new_task_queue = []() { return new httplib::ThreadPool(6); };
    server.set_payload_max_length(2 * 1024 * 1024);
    server.set_read_timeout(6);
    int port = server.bind_to_any_port("127.0.0.1");
    check(port > 0, "Cannot bind web panel");
    auto host = "127.0.0.1:" + std::to_string(port), key = token();
    auto html = read("templates/index.html");
    html = std::regex_replace(html, std::regex(R"(\{\{ url_for\('static', filename='([^']+)'\) \}\})"),
                              "/static/$1");
    html = std::regex_replace(html, std::regex(R"(\{\{ ui_api_token \}\})"), key);
    std::atomic<bool> closing = false;
    server.set_pre_routing_handler([&](const Req &req, Res &res) {
        if (req.get_header_value("Host") != host)
            reject(res, 403, "INVALID_LOCAL_HOST", "Invalid local host");
        else if (req.path.starts_with("/api/") && !req.path.starts_with("/api/assets/")) {
            if (req.get_header_value("X-Pyla-UI-Token") != key)
                reject(res, 403, "INVALID_UI_SESSION", "Reload this page.");
            else if (req.has_header("Origin") && req.get_header_value("Origin") != "http://" + host)
                reject(res, 403, "INVALID_UI_ORIGIN", "Invalid origin");
        }
        return res.status == 403 ? httplib::Server::HandlerResponse::Handled
                                 : httplib::Server::HandlerResponse::Unhandled;
    });
    server.set_post_routing_handler([](const Req &, Res &res) {
        res.set_header("Cache-Control", "no-store");
        res.set_header("X-Frame-Options", "DENY");
        res.set_header("X-Content-Type-Options", "nosniff");
        res.set_header("Referrer-Policy", "no-referrer");
    });
    server.Get("/", [&](const Req &, Res &res) { res.set_content(html, "text/html; charset=utf-8"); });
    server.Get("/health", [](const Req &, Res &res) { res.set_content("CPyla-1", "text/plain"); });
    server.Get("/static/(.+)", [](const Req &req, Res &res) { file(res, "static", req.matches[1].str()); });
    server.Get("/api/assets/support/(.+)",
               [](const Req &req, Res &res) { file(res, "images", req.matches[1].str()); });
    server.Get("/api/assets/brawlers/([^/]+)", [](const Req &req, Res &res) {
        string name = req.matches[1].str() + ".png";
        file(res, "api/assets/brawler_icons", name);
        if (res.status == 404)
            file(res, "api/assets/brawler_icons2", name);
    });
    auto proxy = [&](const Req &req, Res &res) {
        J body = J::object(), params = J::object();
        bool exit = req.path == "/api/exit" && req.method == "POST";
        if (req.has_file("file")) {
            auto f = req.get_file_value("file");
            body = {{"content", f.content}, {"filename", f.filename}};
        } else if (!req.body.empty())
            body = J::parse(req.body, nullptr, false);
        if (!body.is_object()) {
            reject(res, 400, "INVALID_REQUEST", "Expected JSON object");
            return;
        }
        for (auto &[k, v] : req.params)
            params[k] = v;
        auto device = req.has_header("X-Device") ? req.get_header_value("X-Device") : "default";
        if (!safeSerial(device)) {
            reject(res, 400, "INVALID_REQUEST", "Invalid serial");
            return;
        }
        J request = {{"method", req.method},
                     {"device", device},
                     {"path", exit ? "shutdown" : req.path},
                     {"query", params},
                     {"body", body}};
        if (req.has_header("X-Request-ID"))
            request["id"] = req.get_header_value("X-Request-ID");
        try {
            answer(res, rpc(request));
            if (exit)
                closing = true;
        } catch (...) {
            reject(res, 503, "ENGINE_UNAVAILABLE", "Engine unavailable. Restart CPyla.exe.");
        }
    };
    server.Get("/api/.*", proxy);
    server.Post("/api/.*", proxy);
    server.Put("/api/.*", proxy);
    server.Delete("/api/.*", proxy);
    auto info = local() / "ui.json";
    std::jthread listener([&] {
        server.listen_after_bind();
        closing = true;
    });
    try {
        for (int n = 0; n < 40 && !uiAlive(port); n++)
            std::this_thread::sleep_for(50ms);
        check(uiAlive(port), "Native panel unavailable");
        writeFile(info, J{{"port", port}, {"pid", GetCurrentProcessId()}}.dump());
        if (open)
            openBrowser(port);
        while (!closing)
            std::this_thread::sleep_for(100ms);
    } catch (...) {
        server.stop();
        throw;
    }
    server.stop();
    listener.join();
    fs::remove(info);
}
