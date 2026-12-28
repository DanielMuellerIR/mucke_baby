#pragma once

#include <windows.h>
#include <tlhelp32.h>
#include <filesystem>
#include <string>

namespace Mucke::WindowsInstall {
// Nur Prozesse dieser Installation abwarten. Der Prozesshandle bleibt auch
// dann eindeutig, wenn Windows die Prozessnummer inzwischen neu vergeben hat.
inline bool waitForLauncher(const std::filesystem::path &root, bool helper, DWORD timeout) {
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    const auto start = GetTickCount64();
    bool finished = true;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    const auto name = helper ? L"MuckeLauncherUpdate.exe" : L"MuckeBabyLauncher.exe";
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (_wcsicmp(entry.szExeFile, name) != 0 || entry.th32ProcessID == GetCurrentProcessId()) continue;
        const auto process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        std::wstring image(32768, L'\0');
        auto length = static_cast<DWORD>(image.size());
        if (QueryFullProcessImageNameW(process, 0, image.data(), &length)) {
            image.resize(length);
            const auto directory = std::filesystem::path(image).parent_path();
            const auto expected = helper ? root / L"versions" : root;
            const auto actual = helper ? directory.parent_path() : directory;
            if (_wcsicmp(actual.c_str(), expected.c_str()) == 0) {
                const auto elapsed = GetTickCount64() - start;
                const auto remaining = timeout == INFINITE ? INFINITE
                    : elapsed < timeout ? timeout - static_cast<DWORD>(elapsed) : 0;
                finished = WaitForSingleObject(process, remaining) == WAIT_OBJECT_0;
            }
        }
        CloseHandle(process);
        if (!finished) break;
    }
    CloseHandle(snapshot);
    return finished;
}
} // namespace Mucke::WindowsInstall
