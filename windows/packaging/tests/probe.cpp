#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include "../../update/startup.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#ifndef PROBE_VERSION
#error PROBE_VERSION fehlt.
#endif

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    wchar_t directory[32768];
    const auto length = GetEnvironmentVariableW(L"MUCKE_FIXTURE_DIR", directory, 32768);
    if (length == 0 || length >= 32768) return 1;
    const std::filesystem::path root(directory);
    const auto label = std::to_wstring(PROBE_VERSION);
    const auto marker = root / (label + L"-started");
    int count = 0;
    auto **args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return 1;
    const std::string_view restartArgument = Mucke::windowsUpdateRestartArgument;
    if (count > 1 && std::wstring_view(args[1]) == std::wstring(restartArgument.begin(), restartArgument.end())) {
        const std::vector<std::wstring> values(args + 2, args + count);
        LocalFree(args);
        return Mucke::runWindowsUpdateRestart(values);
    }
    const bool raise = count == 2 && std::wstring_view(args[1]) == L"--mucke-raise-existing";
    const bool validate = count > 1 && std::wstring_view(args[1]) == L"--mucke-validate-start";
    const bool version = count == 2 && std::wstring_view(args[1]) == L"--version";
    const bool holdImage = count == 2 && std::wstring_view(args[1]) == L"--hold-mapped-image";
    const bool find = count == 4 && std::wstring_view(args[1]) == L"find"
        && std::wstring_view(args[2]) == L"--name" && std::wstring_view(args[3]) == L"--data-dir";
    LocalFree(args);
    if (version && std::filesystem::exists(root / L"restart-when-stopped"))
        std::ofstream(root / L"restart-reached").put('*');
    if (version || find) return 0;
    if (holdImage) {
        std::ofstream(root / L"mapped-image-ready").put('*');
        for (int i = 0; i < 300 && !std::filesystem::exists(root / L"release-mapped-image"); ++i)
            Sleep(100);
        return 0;
    }
    if (validate) return PROBE_VERSION == 3 ? 3 : 0;
    if (raise) {
        std::ofstream(root / (label + L"-raised")).put('*');
        return 0;
    }
    if (std::filesystem::exists(root / L"slow-first-start")) {
        Sleep(46500);
        return 42;
    }
    std::ofstream(marker, std::ios::app).put('*');
    if (PROBE_VERSION == 3) return 3;
    Mucke::signalWindowsUpdateReady();
    if (PROBE_VERSION == 2 && std::filesystem::exists(root / L"hold-second")) {
        std::ofstream(root / L"second-ready").put('*');
        for (int i = 0; i < 600 && std::filesystem::exists(root / L"hold-second"); ++i)
            Sleep(100);
    } else if (PROBE_VERSION == 1) {
        const auto locked = CreateFileW(L"locked.dll", GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (locked == INVALID_HANDLE_VALUE) return 1;
        std::ofstream recording(root / L"recording.sample", std::ios::binary | std::ios::app);
        for (int i = 0; i < 1800 && !std::filesystem::exists(root / L"stop-recording"); ++i) {
            recording.put('R').flush();
            Sleep(100);
        }
        CloseHandle(locked);
        if (std::filesystem::exists(root / L"restart-when-stopped")
            && !Mucke::scheduleWindowsUpdateRestart({L"--version"}))
            return 1;
    } else {
        Sleep(1000);
    }
    return 0;
}
