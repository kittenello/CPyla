#include "common.hpp"
#include <bcrypt.h>
#include <toml.hpp>
fs::path home() {
    wchar_t file[32768]{};
    GetModuleFileNameW(nullptr, file, 32768);
    return fs::path(file).parent_path();
}
fs::path local() {
    auto dir = fs::path(_wgetenv(L"LOCALAPPDATA")) / "CPyla" / hash256(utf(home())).substr(0, 16);
    fs::create_directories(dir);
    return dir;
}
string read(const fs::path &p, size_t limit) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    auto n = f.tellg();
    check(n >= 0 && size_t(n) <= limit, "Cannot read or size limit exceeded: " + utf(p));
    string s(size_t(n), 0);
    f.seekg(0);
    check(bool(f.read(s.data(), n)), "Short file: " + utf(p));
    return s;
}
void writeFile(const fs::path &p, const string &s) {
    if (p.has_parent_path())
        fs::create_directories(p.parent_path());
    auto t = p;
    t += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId()) +
         L".tmp";
    std::ofstream out(t, std::ios::binary);
    out.write(s.data(), s.size());
    out.close();
    check(bool(out) && MoveFileExW(t.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
          "Cannot save " + utf(p));
}
string token() {
    string s(32, 0);
    check(BCryptGenRandom(nullptr, (PUCHAR)s.data(), 32, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0, "RNG");
    return hexId(s);
}
string hash256(const string &s) {
    string digest(32, 0);
    check(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)s.data(), ULONG(s.size()),
                     (PUCHAR)digest.data(), 32) == 0,
          "SHA256");
    return hexId(digest);
}
string dateTime() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &t);
    char b[32];
    std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &tm);
    return b;
}
bool safeSerial(const string &s) {
    static const std::regex r("[a-zA-Z0-9][a-zA-Z0-9_.:-]{0,85}");
    return std::regex_match(s, r);
}
J fromToml(fs::path p) {
    std::ostringstream o;
    try {
        auto t = toml::parse(read(p, 1 << 20));
        o << toml::json_formatter(t);
        return J::parse(o.str());
    } catch (...) {
        throw runtime_error("Invalid TOML: " + utf(p));
    }
}
Handle spawn(fs::path binary, std::wstring args, HANDLE output) {
    binary = fs::absolute(binary);
    auto cmd = L"\"" + binary.wstring() + L"\" " + args;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (output) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = si.hStdError = output;
    }
    check(CreateProcessW(binary.c_str(), cmd.data(), nullptr, nullptr, output != nullptr, CREATE_NO_WINDOW,
                         nullptr, nullptr, &si, &pi) != 0,
          "Cannot launch " + utf(binary.filename()) + " (" + std::to_string(GetLastError()) + ")");
    CloseHandle(pi.hThread);
    return Handle(pi.hProcess);
}
