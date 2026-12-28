#pragma once
#include "common.hpp"
#include <httplib.h>
inline J endpoint() {
    return load(local() / "engine.json");
}
inline J rpc(J request, int timeout = 10) {
    auto ep = endpoint();
    auto port = ep.at("port").get<int>();
    httplib::Client c("127.0.0.1", port);
    c.set_connection_timeout(0, 400000);
    c.set_read_timeout(timeout);
    request["v"] = 1;
    if (!request.contains("id"))
        request["id"] = token();
    if (!request.contains("device"))
        request["device"] = "default";
    auto r = c.Post("/v1", {{"X-CPyla-Key", ep.at("key").get<string>()}}, request.dump(), "application/json");
    check(bool(r) && r->status == 200, "Engine unavailable. Restart CPyla.exe.");
    auto result = J::parse(r->body);
    check(result.at("id") == request["id"] && result.at("v") == 1, "IPC mismatch");
    return result.at("result");
}
inline bool ready() {
    try {
        return rpc({{"path", "ping"}}, 1).value("ok", false);
    } catch (...) {
        return false;
    }
}
inline Handle uniqueProcess(string role) {
    auto name = path8("Local\\CPyla-" + role + "-" + hash256(utf(home())));
    auto h = CreateMutexW(nullptr, TRUE, name.c_str());
    if (h && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        h = nullptr;
    }
    return Handle(h);
}
inline bool uiAlive(int port) {
    try {
        httplib::Client c("127.0.0.1", port);
        c.set_connection_timeout(0, 150000);
        c.set_read_timeout(1);
        auto r = c.Get("/health");
        return r && r->status == 200 && r->body == "CPyla-1";
    } catch (...) {
        return false;
    }
}
