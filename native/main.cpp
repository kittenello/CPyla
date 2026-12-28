#include <filesystem>
#include <pybind11/embed.h>
#include <vector>
#include <windows.h>
namespace py = pybind11;
namespace fs = std::filesystem;
void bind_runtime(py::module_ &);
void bind_input(py::module_ &);
void motion(py::module_ &);
void vision(py::module_ &);
int dashboard(py::function);
PYBIND11_EMBEDDED_MODULE(cpyla_native, m) {
    bind_runtime(m);
    bind_input(m);
    motion(m);
    vision(m);
    m.def("dashboard", &dashboard);
}

int wmain(int argc, wchar_t **argv) {
    wchar_t file[32768]{};
    GetModuleFileNameW(nullptr, file, 32768);
    auto root = fs::path(file).parent_path();
    fs::current_path(root);
    std::wstring path = (root / L"platform-tools").wstring() + L";" + root.wstring() + L";";
    if (auto old = _wgetenv(L"PATH"))
        path += old;
    _wputenv_s(L"PATH", path.c_str());
    std::wstring script = L"main.py";
    bool worker = argc > 1 && (std::wstring_view(argv[1]) == L"-u" || std::wstring_view(argv[1]) == L"-c");
    bool check = argc > 1 && std::wstring_view(argv[1]) == L"--self-test";
    if (check)
        script = L"self_test.py";
    std::vector<wchar_t *> args{file};
    if (!worker)
        args.push_back(script.data());
    for (int i = check ? 2 : 1; i < argc; ++i)
        args.push_back(argv[i]);
    args.push_back(nullptr);
    int status = Py_Main(int(args.size() - 1), args.data());
    if (status && argc == 1)
        MessageBoxW(nullptr, L"Launch failed. Run CPyla.exe --self-test from a terminal for diagnostics.",
                    L"CPyla", MB_ICONERROR);
    return status;
}
