#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>

#include "startup.h"
#include "../packaging/processargs.h"
#include "../packaging/launcherwait.h"

#include <charconv>
#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <memory>

namespace Mucke {
namespace {
namespace fs = std::filesystem;
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

fs::path runningExecutable() {
    std::wstring name(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (length == 0 || length >= name.size()) return {};
    name.resize(length);
    return fs::path(name);
}

fs::path launcherFor(const fs::path &program) {
    const auto versions = program.parent_path().parent_path();
    if (versions.filename() != L"versions") return {};
    return versions.parent_path() / L"MuckeBabyLauncher.exe";
}

DWORD parentProcessId() {
    const auto raw = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (raw == INVALID_HANDLE_VALUE) return 0;
    const Handle snapshot(raw, CloseHandle);
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot.get(), &entry)) {
        do {
            if (entry.th32ProcessID == GetCurrentProcessId()) return entry.th32ParentProcessID;
        } while (Process32NextW(snapshot.get(), &entry));
    }
    return 0;
}

bool startProcess(const fs::path &program, const std::vector<std::wstring> &arguments,
                  HANDLE *inherited = nullptr, size_t count = 0, bool wait = false) {
    auto command = WindowsInstall::quoteArgument(program.native());
    for (const auto &argument : arguments) command += L' ' + WindowsInstall::quoteArgument(argument);

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(STARTUPINFOW);
    std::vector<unsigned char> attributes;
    if (inherited) {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) return false;
        attributes.resize(size);
        startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size)) return false;
        if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                       inherited, count * sizeof(HANDLE), nullptr, nullptr)) {
            DeleteProcThreadAttributeList(startup.lpAttributeList);
            return false;
        }
        startup.StartupInfo.cb = sizeof(startup);
    }
    PROCESS_INFORMATION process{};
    const bool created = CreateProcessW(program.c_str(), command.data(), nullptr, nullptr,
                                        inherited != nullptr, inherited ? EXTENDED_STARTUPINFO_PRESENT : 0,
                                        nullptr, program.parent_path().c_str(), &startup.StartupInfo, &process);
    if (inherited) DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!created) return false;
    CloseHandle(process.hThread);
    const Handle child(process.hProcess, CloseHandle);
    if (!wait) return true;
    DWORD code = 1;
    return WaitForSingleObject(child.get(), 5000) == WAIT_OBJECT_0
        && GetExitCodeProcess(child.get(), &code) && code == 0;
}

HANDLE argumentHandle(const std::wstring &argument) {
    if (argument.empty() || argument.find_first_not_of(L"0123456789") != std::wstring::npos) return nullptr;
    wchar_t *end = nullptr;
    const auto value = std::wcstoull(argument.c_str(), &end, 10);
    if (*end != L'\0') return nullptr;
    return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
}
}

void signalWindowsUpdateReady() {
    char value[32];
    const auto length = GetEnvironmentVariableA("MUCKE_WINDOWS_STARTUP_EVENT", value, sizeof(value));
    SetEnvironmentVariableW(L"MUCKE_WINDOWS_STARTUP_EVENT", nullptr);
    if (length == 0 || length >= sizeof(value)) return;

    std::uintptr_t handle = 0;
    const auto result = std::from_chars(value, value + length, handle);
    if (result.ec == std::errc{} && result.ptr == value + length && handle != 0) {
        const auto event = reinterpret_cast<HANDLE>(handle);
        if (SetEvent(event)) CloseHandle(event);
    }
}

bool scheduleWindowsUpdateRestart(const std::vector<std::wstring> &arguments) {
    const auto program = runningExecutable();
    const auto launcher = launcherFor(program);
    if (launcher.empty()) return false;
    const Handle parent(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, parentProcessId()),
                        CloseHandle);
    std::wstring parentPath(32768, L'\0');
    auto length = static_cast<DWORD>(parentPath.size());
    if (!parent || !QueryFullProcessImageNameW(parent.get(), 0, parentPath.data(), &length)
        || CompareStringOrdinal(parentPath.c_str(), static_cast<int>(length), launcher.c_str(), -1, TRUE)
            != CSTR_EQUAL) return false;

    HANDLE ownProcess = nullptr;
    const auto current = GetCurrentProcess();
    if (!DuplicateHandle(current, current, current, &ownProcess,
                         SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0)) return false;
    const Handle self(ownProcess, CloseHandle);

    // Der alte Launcher hält die Installationssperre bis nach dem App-Ende.
    // Der Helfer erbt nur zwei Prozesshandles, damit er die Sperre nicht selbst festhält.
    HANDLE inherited[]{self.get(), parent.get()};
    const std::string_view restartArgument(windowsUpdateRestartArgument);
    std::vector<std::wstring> helperArguments{
        std::wstring(restartArgument.begin(), restartArgument.end()), std::to_wstring(reinterpret_cast<UINT_PTR>(self.get())),
        std::to_wstring(reinterpret_cast<UINT_PTR>(parent.get()))
    };
    helperArguments.insert(helperArguments.end(), arguments.begin(), arguments.end());
    return startProcess(program, helperArguments, inherited, 2);
}

int runWindowsUpdateRestart(const std::vector<std::wstring> &arguments) {
    const auto launcher = launcherFor(runningExecutable());
    if (launcher.empty() || arguments.size() < 2) return 1;
    const Handle app(argumentHandle(arguments[0]), CloseHandle);
    const Handle parent(argumentHandle(arguments[1]), CloseHandle);
    if (!app || !parent) return 1;
    const auto appId = GetProcessId(app.get());
    const auto parentId = GetProcessId(parent.get());
    if (!appId || !parentId || appId == parentId || appId == GetCurrentProcessId()
        || parentId == GetCurrentProcessId()) return 1;
    HANDLE signals[]{app.get(), parent.get()};
    if (WaitForMultipleObjects(2, signals, TRUE, INFINITE) != WAIT_OBJECT_0) return 1;
    // Der vom Setup gestartete Helfer wartet auf denselben alten Starter.
    const auto root = launcher.parent_path();
    if (!WindowsInstall::waitForLauncher(root, true, 5000)) return 1;
    // Das Ende des Helfers allein bestätigt keinen erfolgreichen Tausch.
    {
        // Auch bei Zeitüberschreitung muss die Deinstallation warten, bis der
        // Wartungsprozess die ausführbare Datei und die Startsperre freigibt.
        SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        auto rawLease = CreateFileW((root / L"mucke-launch.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                                    0, &inherit, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (rawLease == INVALID_HANDLE_VALUE) return 1;
        const Handle lease(rawLease, CloseHandle);
        const auto maintenance = root / L"MuckePackageMaintenance.exe";
        if (!startProcess(maintenance, {L"--refresh-launcher"}, &rawLease, 1, true)) return 1;
    }
    return startProcess(launcher, std::vector<std::wstring>(arguments.begin() + 2, arguments.end())) ? 0 : 1;
}

}
