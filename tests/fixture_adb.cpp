// Standalone test double. This executable is never packaged with CPyla.
#include <winsock2.h>
#include <windows.h>
#include <fstream>
#include <string>
#include <iostream>
#include <thread>
#include <atomic>
#include <filesystem>
#include <chrono>
#include <vector>
#pragma comment(lib, "ws2_32.lib")
using namespace std::chrono_literals;
using namespace std;
void push(string &s, unsigned long long x, int n) {
    while (n--)
        s += char(x >> (8 * n));
}
bool sendBytes(SOCKET sock, string_view b) {
    while (!b.empty()) {
        auto n = send(sock, b.data(), int(min<size_t>(b.size(), 12471)), 0);
        if (n <= 0)
            return false;
        b.remove_prefix(n);
    }
    return true;
}
int main(int argc, char **argv) {
    if (argc == 2 && string(argv[1]) == "devices") {
        cout << "List of devices attached\nfixture-11\tdevice\nfixture-22\tdevice\nfixture-33\tdevice\n";
        return 0;
    }
    if (argc < 4)
        return 2;
    string id = argv[2], cmd = argv[3];
    if (id != "fixture-11" && id != "fixture-22" && id != "fixture-33")
        return 3;
    if (cmd == "get-state") {
        cout << "device\n";
        return 0;
    }
    if (cmd == "push")
        return 0;
    auto path = id + ".port";
    if (cmd == "forward") {
        if (argc > 4 && string(argv[4]) == "--remove")
            return 0;
        for (int n = 0; n < 150; n++) {
            int port;
            if (ifstream(path) >> port) {
                cout << port << endl;
                return 0;
            }
            this_thread::sleep_for(15ms);
        }
        return 5;
    }
    if (cmd != "shell")
        return 6;
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server, (sockaddr *)&a, sizeof a) != 0 || listen(server, 2) != 0)
        return 9;
    int len = sizeof a;
    getsockname(server, (sockaddr *)&a, &len);
    ofstream(path) << ntohs(a.sin_port);
    auto acceptClient = [&]() {
        fd_set f;
        FD_ZERO(&f);
        FD_SET(server, &f);
        timeval tv{6, 0};
        if (select(0, &f, nullptr, nullptr, &tv) <= 0)
            return INVALID_SOCKET;
        return accept(server, nullptr, nullptr);
    };
    auto video = acceptClient();
    if (video == INVALID_SOCKET)
        return 7;
    sendBytes(video, string(1, 0));
    auto control = acceptClient();
    if (control == INVALID_SOCKET)
        return 8;
    filesystem::remove(path);
    closesocket(server);
    string meta = id;
    meta.resize(64);
    meta += "h264";
    push(meta, 1280, 4);
    push(meta, 720, 4);
    for (char b : meta)
        sendBytes(video, string(1, b));
    auto ending = chrono::steady_clock::now() + 60s;
    ifstream in("tests/reference.h264p", ios::binary);
    string frame((istreambuf_iterator<char>(in)), {});
    thread rx([&] {
        ofstream file(id + ".touch", ios::binary | ios::app);
        char b[512];
        while (true) {
            int n = recv(control, b, sizeof b, 0);
            if (n <= 0)
                break;
            file.write(b, n);
            file.flush();
        }
    });
    for (unsigned long long i = 0; chrono::steady_clock::now() < ending; i++) {
        string h;
        push(h, (1ULL << 62) | (i * 100000), 8);
        if (!sendBytes(video, h.substr(0, 3)))
            break;
        this_thread::sleep_for(1ms);
        if (id == "fixture-33")
            break;
        if (!sendBytes(video, h.substr(3)) || !sendBytes(video, frame))
            break;
        this_thread::sleep_for(99ms);
    }
    closesocket(video);
    shutdown(control, SD_BOTH);
    rx.join();
    closesocket(control);
    return 0;
}
