#pragma once
#include <winsock2.h>
#include <windows.h>
#include <json.hpp>
#include <filesystem>
#include <chrono>
#include <string>
#include <fstream>
#include <iostream>
#include <optional>
#include <mutex>
#include <thread>
#include <deque>
#include <functional>
#include <regex>
#include <map>
#include <vector>
#include <atomic>
#include <condition_variable>
namespace fs = std::filesystem;
using J = nlohmann::json;
using std::string, std::vector, std::runtime_error, std::lock_guard;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
inline double now() {
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}
inline double epoch() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
inline string utf(const fs::path &p) {
    auto s = p.u8string();
    return string((const char *)s.data(), s.size());
}
inline fs::path path8(const string &s) {
    return fs::u8path(s);
}
inline void check(bool b, string msg) {
    if (!b)
        throw runtime_error(msg);
}
fs::path home();
fs::path local();
string read(const fs::path &, size_t limit = 8 << 20);
void writeFile(const fs::path &, const string &);
string hash256(const string &);
string token();
string dateTime();
bool safeSerial(const string &);
J fromToml(fs::path);
struct Handle {
    HANDLE h = nullptr;
    explicit Handle(HANDLE value = nullptr) : h(value) {}
    Handle(const Handle &) = delete;
    Handle(Handle &&o) noexcept : h(std::exchange(o.h, nullptr)) {}
    ~Handle() {
        if (h && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
};
Handle spawn(fs::path binary, std::wstring args, HANDLE output = nullptr);
inline J load(const fs::path &p) {
    return J::parse(read(p));
}
inline string cleanLF(string s) {
    std::erase(s, '\r');
    return s;
}
inline string hexId(const string &s) {
    string r;
    for (unsigned char c : s) {
        r += "0123456789abcdef"[c >> 4];
        r += "0123456789abcdef"[c & 15];
    }
    return r;
}
inline bool leaf(const string &s) {
    return !s.empty() && s.size() < 128 && s.find_first_of("\\/:*?\"<>|") == string::npos &&
           s.find("..") == string::npos && s.find('\0') == string::npos && s.front() != '.';
}
