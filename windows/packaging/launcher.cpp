#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include "installstate.h"

#include <filesystem>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace Mucke::WindowsInstall;

constexpr wchar_t leaseName[] = L"mucke-launch.lock";
constexpr wchar_t stateLockName[] = L"mucke-install.lock";
constexpr wchar_t stateName[] = L"mucke-install.state";
constexpr wchar_t stagedStateName[] = L"mucke-install.state.new";
constexpr wchar_t readyVariable[] = L"MUCKE_WINDOWS_STARTUP_EVENT";
constexpr DWORD startupDeadline = 45000;

class Handle {
    HANDLE value;
public:
    explicit Handle(HANDLE handle = nullptr) : value(handle) {}
    ~Handle() { if (*this) CloseHandle(value); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return value; }
};

fs::path installRoot() {
    std::wstring name(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (length == 0 || length >= name.size()) return {};
    name.resize(length);
    return fs::path(name).parent_path();
}

fs::path executable(const fs::path &root, const std::string &version) {
    return root / L"versions" / version / L"MuckeBaby.exe";
}

bool haveExecutable(const fs::path &root, const std::string &version) {
    if (!validVersion(version)) return false;
    const auto attributes = GetFileAttributesW(executable(root, version).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES
        && (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0;
}

HANDLE lockState(const fs::path &root) {
    // Setup und Starter lesen und ersetzen die kleine Zustandsdatei unter derselben Sperre.
    const auto path = root / stateLockName;
    for (int attempt = 0; attempt < 80; ++attempt) {
        const auto lock = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                     OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (lock != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION) return lock;
        Sleep(25);
    }
    return INVALID_HANDLE_VALUE;
}

std::optional<InstallState> readState(const fs::path &root) {
    const Handle file(CreateFileW((root / stateName).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return InstallState{};
        return std::nullopt;
    }
    char bytes[128];
    DWORD size = 0;
    if (!ReadFile(file.get(), bytes, sizeof(bytes), &size, nullptr) || size == sizeof(bytes))
        return std::nullopt;
    return decodeState(std::string_view(bytes, size));
}

bool writeState(const fs::path &root, const InstallState &state) {
    const std::string bytes = encodeState(state);
    const auto temporary = root / stagedStateName;
    {
        const Handle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                      FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        DWORD count = 0;
        if (!file || !WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr)
            || count != bytes.size() || !FlushFileBuffers(file.get())) return false;
    }
    return MoveFileExW(temporary.c_str(), (root / stateName).c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

bool stageVersion(const fs::path &root, const std::string &version) {
    const Handle lock(lockState(root));
    if (!lock || !haveExecutable(root, version)) return false;
    auto state = readState(root);
    return state && stage(*state, version) && writeState(root, *state);
}

std::wstring quoteArgument(std::wstring_view argument) {
    // CreateProcess übernimmt einen String, MSVC zerlegt ihn nach den Backslash-Regeln.
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (const wchar_t character : argument) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        quoted.append(character == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
        quoted.push_back(character);
        backslashes = 0;
    }
    quoted.append(2 * backslashes, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

HANDLE start(const fs::path &program, const std::vector<std::wstring> &arguments,
             HANDLE lease = nullptr, HANDLE ready = nullptr) {
    std::wstring command = quoteArgument(program.native());
    for (const auto &argument : arguments) command += L' ' + quoteArgument(argument);

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(STARTUPINFOW);
    std::vector<unsigned char> attributeBuffer;
    if (lease) {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) return nullptr;
        attributeBuffer.resize(size);
        startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeBuffer.data());
        if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size)) return nullptr;
        startup.StartupInfo.cb = sizeof(startup);
    }
    HANDLE inherited[]{lease, ready};
    if (lease && !UpdateProcThreadAttribute(startup.lpAttributeList, 0,
                                            PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                            (ready ? 2 : 1) * sizeof(HANDLE), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(startup.lpAttributeList);
        return nullptr;
    }
    // Nur dieser Einzelthread-Launcher ändert seine Umgebung für genau den nächsten Kindprozess.
    const auto eventNumber = ready ? std::to_wstring(reinterpret_cast<UINT_PTR>(ready)) : std::wstring{};
    const auto environmentSet = SetEnvironmentVariableW(readyVariable, ready ? eventNumber.c_str() : nullptr);
    PROCESS_INFORMATION process{};
    const auto started = (!ready || environmentSet)
        && CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, lease != nullptr,
                          lease ? EXTENDED_STARTUPINFO_PRESENT : 0, nullptr, program.parent_path().c_str(),
                          &startup.StartupInfo, &process);
    SetEnvironmentVariableW(readyVariable, nullptr);
    if (lease) DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!started) return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
}

int launchError(const wchar_t *message) {
    MessageBoxW(nullptr, message, L"Mucke, Baby!", MB_OK | MB_ICONERROR);
    return 1;
}

int waitForExit(HANDLE process) {
    DWORD result = 1;
    if (WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0) GetExitCodeProcess(process, &result);
    return static_cast<int>(result);
}

bool awaitConfirmation(HANDLE process, HANDLE ready) {
    HANDLE signals[]{process, ready};
    const auto result = WaitForMultipleObjects(2, signals, FALSE, startupDeadline);
    // Bei einem frühen Prozessende erhält das Prozesssignal Vorrang.
    if (result == WAIT_OBJECT_0 + 1 && WaitForSingleObject(process, 300) == WAIT_TIMEOUT) return true;
    if (result != WAIT_OBJECT_0 && WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
        // Das Startsignal muss vor Wiedergabe, Aufnahme und Benutzereingaben erfolgen.
        TerminateProcess(process, ERROR_TIMEOUT);
        WaitForSingleObject(process, INFINITE);
    }
    return false;
}

int launch(const fs::path &root, const std::vector<std::wstring> &arguments) {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const Handle lease(CreateFileW((root / leaseName).c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                                   &inherit, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    const auto leaseError = lease ? ERROR_SUCCESS : GetLastError();
    std::string active;
    std::string trial;
    {
        const Handle lock(lockState(root));
        if (!lock) return launchError(L"Unable to lock the Mucke, Baby! installation.");
        auto state = readState(root);
        if (!state) return launchError(L"Unable to read the Mucke, Baby! installation.");
        active = state->active;

        if (!lease) {
            if (leaseError != ERROR_SHARING_VIOLATION)
                return launchError(L"Unable to start Mucke, Baby! from this location.");
            const auto running = state->trial.empty() ? state->active : state->trial;
            if (haveExecutable(root, running)) {
                const Handle relay(start(executable(root, running), {L"--mucke-raise-existing"}));
                return relay ? 0 : 1;
            }
            return 0;
        }

        if (!state->pending.empty() || !state->trial.empty()) {
            trial = beginTrial(*state);
            // Bei einem Schreibfehler bleibt die vorhandene App startbar.
            if (!writeState(root, *state)) trial.clear();
        }
    }

    if (!trial.empty()) {
        const Handle ready(CreateEventW(&inherit, TRUE, FALSE, nullptr));
        const Handle process(ready && haveExecutable(root, trial)
            ? start(executable(root, trial), arguments, lease.get(), ready.get()) : nullptr);
        const bool confirmed = process && awaitConfirmation(process.get(), ready.get());
        {
            const Handle lock(lockState(root));
            if (lock) {
                auto state = readState(root);
                if (state && finishTrial(*state, trial, confirmed)) writeState(root, *state);
            }
        }
        if (confirmed) return waitForExit(process.get());
    }

    if (!haveExecutable(root, active))
        return launchError(L"No working installation found. Please reinstall Mucke, Baby!");
    const Handle process(start(executable(root, active), arguments, lease.get()));
    if (!process) return launchError(L"Unable to start the installed version of Mucke, Baby!");
    return waitForExit(process.get());
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    const auto root = installRoot();
    if (root.empty()) return 1;
    int count = 0;
    auto **raw = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!raw) return 1;
    const std::vector<std::wstring> arguments(raw + 1, raw + count);
    LocalFree(raw);
    if (!arguments.empty() && arguments.front() == L"--stage") {
        if (arguments.size() != 2 || arguments[1].find_first_not_of(L"0123456789.") != std::wstring::npos)
            return 1;
        std::string version;
        for (const auto digit : arguments[1]) version.push_back(static_cast<char>(digit));
        return stageVersion(root, version) ? 0 : 1;
    }
    return launch(root, arguments);
}
