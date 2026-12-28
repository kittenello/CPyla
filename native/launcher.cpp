#include "ipc.hpp"
#include <shellapi.h>
#ifdef NATIVE_WEB
void nativeWeb(bool open);
#endif
static int runningUI() {
    try {
        int port = load(local() / "ui.json").at("port");
        if (uiAlive(port))
            return port;
    } catch (...) {
    }
    return 0;
}
void openBrowser(int port) {
    auto url = L"http://127.0.0.1:" + std::to_wstring(port) + L"/";
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR line, int) try {
    fs::current_path(home());
    WSADATA ws{};
    WSAStartup(MAKEWORD(2, 2), &ws);
    std::wstring flags = line;
    bool open = flags.find(L"--no-browser") == std::wstring::npos;
    if (flags.find(L"--headless") != string::npos || flags.find(L"--no-webapp") != string::npos ||
        flags.find(L"--benchmark") != string::npos || flags.find(L"--self-test") != string::npos) {
        auto child = spawn("cpyla-engine.exe", flags);
        WaitForSingleObject(child.h, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(child.h, &code);
        return int(code);
    }
    auto guard = uniqueProcess("launcher");
    if (!ready()) {
        auto engine = spawn("cpyla-engine.exe", L"--serve");
        for (int n = 0; n < 150 && !ready(); n++)
            if (WaitForSingleObject(engine.h, 80) != WAIT_TIMEOUT)
                break;
        check(ready(), "Engine failed. Run cpyla-engine.exe --self-test from a terminal.");
    }
    int port = runningUI();
    if (!guard.h)
        for (int n = 0; n < 100 && !port; n++) {
            std::this_thread::sleep_for(100ms);
            port = runningUI();
        }
    if (port) {
        if (open)
            openBrowser(port);
        return 0;
    }
    check(guard.h, "Panel did not start.");
#ifdef NATIVE_WEB
    nativeWeb(open);
#else
    auto child = spawn("ui/python.exe", L"-B \"ui/app.py\" \"" + local().wstring() + L"\"");
    for (int n = 0; n < 150 && !port; n++) {
        if (WaitForSingleObject(child.h, 80) != WAIT_TIMEOUT)
            break;
        port = runningUI();
    }
    check(port > 0, "Flask failed to start. Check the ui directory.");
    if (open)
        openBrowser(port);
#endif
    return 0;
} catch (std::exception &e) {
    try {
        writeFile(local() / "launch.log", e.what());
    } catch (...) {
    }
    if (!wcsstr(GetCommandLineW(), L"--no-browser"))
        MessageBoxA(nullptr, e.what(), "CPyla", MB_ICONERROR);
    return 1;
}
