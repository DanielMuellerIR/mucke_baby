#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include "installstate.h"
#include "launcherwait.h"
#include "processargs.h"
#include "retireversions.h"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace Mucke::WindowsInstall;

constexpr wchar_t leaseName[] = L"mucke-launch.lock";
constexpr wchar_t stateLockName[] = L"mucke-install.lock";
constexpr wchar_t stateName[] = L"mucke-install.state";
constexpr wchar_t stagedStateName[] = L"mucke-install.state.new";
constexpr wchar_t readyVariable[] = L"MUCKE_WINDOWS_STARTUP_EVENT";
constexpr wchar_t leaseVariable[] = L"MUCKE_WINDOWS_LAUNCH_LEASE";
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

fs::path modulePath() {
    std::wstring name(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (length == 0 || length >= name.size()) return {};
    name.resize(length);
    return fs::path(name);
}

fs::path executable(const fs::path &root, const std::string &version) {
    return root / L"versions" / version / L"MuckeBaby.exe";
}

bool haveExecutable(const fs::path &root, const std::string &version) {
    if (directoryVersion(version).empty()) return false;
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
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return InstallState{};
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

std::string latestPackage(const InstallState &state) {
    if (!state.pending.empty()) return state.pending;
    if (!state.trial.empty()) return state.trial;
    return state.active;
}

// Der Aufrufer hält die Zustandssperre und hat den Kandidaten erneut geprüft.
bool replaceLauncher(const fs::path &root, const std::string &version) {
    if (!haveExecutable(root, version)) return false;
    const auto package = root / L"versions" / version;
    const auto installed = root / L"MuckeBabyLauncher.exe";
    const auto candidate = package / (L"MuckeBabyLauncher-" + std::to_wstring(GetCurrentProcessId()) + L".new");
    if (!CopyFileW((package / L"MuckeLauncherUpdate.exe").c_str(), candidate.c_str(), TRUE)) return false;
    if (MoveFileExW(candidate.c_str(), installed.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(candidate.c_str());
    return false;
}

HANDLE start(const fs::path &, const std::vector<std::wstring> &, HANDLE, HANDLE);

bool stageVersion(const fs::path &root, const std::string &version, bool updateLauncher) {
    const Handle lock(lockState(root));
    if (!lock || !haveExecutable(root, version)) return false;
    const auto previous = readState(root);
    if (!previous) return false;
    auto state = *previous;
    if (!stage(state, version) || !writeState(root, state)) return false;
    if (!updateLauncher || replaceLauncher(root, version)) return true;

    const auto program = root / L"versions" / version / L"MuckeLauncherUpdate.exe";
    const Handle helper(start(program, {L"--finish-launcher"}, nullptr, nullptr));
    if (helper) return true;
    writeState(root, *previous);
    return false;
}

// Der laufende Starter braucht die Sperre selbst, um seinen Teststart abzuschließen.
bool finishLauncher(const fs::path &package) {
    const auto versions = package.parent_path();
    if (versions.filename() != L"versions") return false;
    const auto root = versions.parent_path();
    const auto folder = package.filename().wstring();
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (!waitForLauncher(root, false, INFINITE)) return false;
        if (attempt) Sleep(100);
        const Handle lock(lockState(root));
        if (!lock) return false;
        const auto state = readState(root);
        if (!state) return false;
        const auto version = latestPackage(*state);
        if (folder != std::wstring(version.begin(), version.end())) return false;
        if (replaceLauncher(root, version)) return true;
    }
    return false;
}

bool refreshLauncher(const fs::path &root) {
    const Handle lock(lockState(root));
    if (!lock) return false;
    const auto state = readState(root);
    if (!state) return false;
    const auto version = latestPackage(*state);
    return !version.empty() && replaceLauncher(root, version);
}

bool pathOption(std::wstring_view option) {
    return option == L"--data-dir" || option == L"--recordings-dir" || option == L"--cache-dir"
        || option == L"--state-file" || option == L"--event-log" || option == L"--screenshots";
}

bool valueOption(std::wstring_view option) {
    return pathOption(option) || option == L"--play" || option == L"--volume"
        || option == L"--recording" || option == L"--quit-after";
}

// DLLs und Plugins weiterhin aus dem Paket laden. Vom Benutzer übergebene
// Pfade beziehen sich dagegen auf das ursprüngliche Arbeitsverzeichnis.
bool resolvePaths(std::vector<std::wstring> &arguments) {
    for (size_t i = 0; i < arguments.size(); ++i) {
        const auto &arg = arguments[i];
        if (arg == L"--") break;
        const auto separator = arg.find(L'=');
        const auto option = arg.substr(0, separator);
        if (!valueOption(option)) continue;
        if (separator == arg.npos && ++i == arguments.size()) return false;
        if (!pathOption(option)) continue;
        const auto value = separator == arg.npos ? arguments[i] : arg.substr(separator + 1);
        std::wstring path(32768, L'\0');
        const auto length = GetFullPathNameW(value.c_str(), static_cast<DWORD>(path.size()), path.data(), nullptr);
        if (!length || length >= path.size()) return false;
        path.resize(length);
        arguments[i] = separator == arg.npos ? path : option + L"=" + path;
    }
    return true;
}

bool controlOnly(const std::vector<std::wstring> &arguments) {
    if (arguments.empty()) return false;
    if (arguments.front().empty() || arguments.front().front() != L'-') return true;
    for (size_t i = 0; i < arguments.size(); ++i) {
        const auto &arg = arguments[i];
        if (arg == L"--") break;
        if (arg == L"--version" || arg == L"-v" || arg == L"--help" || arg == L"--help-all" ||
            arg == L"-h" || arg == L"--status" || arg == L"--stop" || arg == L"--pause" ||
            arg == L"--screenshots" || arg.rfind(L"--screenshots=", 0) == 0) return true;
        if (valueOption(arg)) ++i;
    }
    return false;
}

// Die GUI besitzt nicht automatisch eine Konsole. Nur bei Abfragen die
// expliziten Ausgabekanäle übernehmen, ohne andere Handles zu vererben.
HANDLE childStream(DWORD stream) {
    HANDLE copy = nullptr;
    const auto source = GetStdHandle(stream);
    if (source && source != INVALID_HANDLE_VALUE &&
        DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS))
        return copy;
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    return CreateFileW(L"NUL", stream == STD_INPUT_HANDLE ? GENERIC_READ : GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
}

HANDLE start(const fs::path &program, const std::vector<std::wstring> &arguments,
             HANDLE lease = nullptr, HANDLE ready = nullptr) {
    std::wstring command = quoteArgument(program.native());
    for (const auto &argument : arguments) command += L' ' + quoteArgument(argument);

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(STARTUPINFOW);
    std::vector<unsigned char> attributeBuffer;
    const bool redirect = !lease || controlOnly(arguments);
    {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) return nullptr;
        attributeBuffer.resize(size);
        startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeBuffer.data());
        if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size)) return nullptr;
        startup.StartupInfo.cb = sizeof(startup);
    }
    const Handle input(redirect ? childStream(STD_INPUT_HANDLE) : nullptr);
    const Handle output(redirect ? childStream(STD_OUTPUT_HANDLE) : nullptr);
    const Handle error(redirect ? childStream(STD_ERROR_HANDLE) : nullptr);
    std::vector<HANDLE> inherited;
    if (lease) inherited.push_back(lease);
    if (ready) inherited.push_back(ready);
    if (redirect) {
        startup.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = input.get();
        startup.StartupInfo.hStdOutput = output.get();
        startup.StartupInfo.hStdError = error.get();
        inherited.insert(inherited.end(), {input.get(), output.get(), error.get()});
    }
    if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherited.data(), inherited.size() * sizeof(HANDLE), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(startup.lpAttributeList);
        return nullptr;
    }
    // Nur dieser Einzelthread-Launcher ändert seine Umgebung für genau den nächsten Kindprozess.
    const auto eventNumber = ready ? std::to_wstring(reinterpret_cast<UINT_PTR>(ready)) : std::wstring{};
    const auto environmentSet = SetEnvironmentVariableW(readyVariable, ready ? eventNumber.c_str() : nullptr);
    PROCESS_INFORMATION process{};
    const auto leaseSet = SetEnvironmentVariableW(leaseVariable, lease ? L"1" : nullptr);
    const auto started = (!ready || environmentSet) && (!lease || leaseSet)
        && CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE,
                          EXTENDED_STARTUPINFO_PRESENT, nullptr, program.parent_path().c_str(),
                          &startup.StartupInfo, &process);
    SetEnvironmentVariableW(readyVariable, nullptr);
    SetEnvironmentVariableW(leaseVariable, nullptr);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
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

int launch(const fs::path &root, const std::vector<std::wstring> &arguments) {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const Handle lease(CreateFileW((root / leaseName).c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                                   &inherit, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    const auto leaseError = lease ? ERROR_SUCCESS : GetLastError();
    std::string active;
    std::string trial;
    bool relay = false;
    std::string checkedCandidate;
    for (;;) {
        {
            const Handle lock(lockState(root));
            if (!lock) return launchError(L"Unable to lock the Mucke, Baby! installation.");
            auto state = readState(root);
            if (!state) return launchError(L"Unable to read the Mucke, Baby! installation.");
            active = state->active;

            if (!lease) {
                if (leaseError != ERROR_SHARING_VIOLATION)
                    return launchError(L"Unable to start Mucke, Baby! from this location.");
                relay = true;
                if (!state->trial.empty()) active = state->trial;
                else if (active.empty()) active = state->pending;
                break;
            }
            if (controlOnly(arguments)) {
                // Abfragen dürfen keinen Teststart verbrauchen.
                if (active.empty()) active = state->trial.empty() ? state->pending : state->trial;
                break;
            }
            if (state->pending.empty() && state->trial.empty()) break;
            // beginTrial wirkt bis zum Schreiben nur auf die lokale Kopie.
            trial = beginTrial(*state);
            if (arguments.empty() || trial.empty() || trial == checkedCandidate) {
                if (!writeState(root, *state)) trial.clear();
                break;
            }
            checkedCandidate = trial;
        }
        // Qt prüft die Argumente vor der Zustandsänderung. Währenddessen
        // darf Setup eine neuere Version vorbereiten. Diese wird erneut geprüft.
        if (haveExecutable(root, checkedCandidate)) {
            auto check = arguments;
            check.insert(check.begin(), L"--mucke-validate-start");
            const Handle validator(start(executable(root, checkedCandidate), check));
            // Ein defektes Paket muss den Rückfall weiterhin erlauben.
            if (validator) {
                if (WaitForSingleObject(validator.get(), startupDeadline) != WAIT_OBJECT_0) return 1;
                if (waitForExit(validator.get()) == 2) return 2;
            }
        }
    }

    if (relay) {
        if (!haveExecutable(root, active)) return 1;
        auto forwarded = arguments;
        if (forwarded.empty()) forwarded.emplace_back(L"--mucke-raise-existing");
        else if (arguments.front().rfind(L"-", 0) == 0) {
            for (const auto &arg : arguments)
                if (arg == L"--screenshots" || arg.rfind(L"--screenshots=", 0) == 0) return 1;
            forwarded.insert(forwarded.begin(), L"--mucke-ipc-only");
        }
        const Handle process(start(executable(root, active), forwarded));
        return process ? waitForExit(process.get()) : 1;
    }

    if (!trial.empty()) {
        const Handle ready(CreateEventW(&inherit, TRUE, FALSE, nullptr));
        const Handle process(ready && haveExecutable(root, trial)
            ? start(executable(root, trial), arguments, lease.get(), ready.get()) : nullptr);
        HANDLE signals[]{process.get(), ready.get()};
        const auto result = process ? WaitForMultipleObjects(2, signals, FALSE, startupDeadline) : WAIT_FAILED;
        const bool confirmed = result == WAIT_OBJECT_0 + 1 && WaitForSingleObject(process.get(), 300) == WAIT_TIMEOUT;
        // Auch eine langsame Instanz kann bereits aufzeichnen. Bei einem
        // Timeout nie abschießen oder eine zweite Version parallel starten.
        const bool stillRunning = !confirmed && process && WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT;
        // Während eines langsamen Starts bleibt der tatsächlich laufende
        // Kandidat für Steuerbefehle sichtbar.
        const int lateExit = stillRunning ? waitForExit(process.get()) : 1;
        std::optional<InstallState> committed;
        {
            const Handle lock(lockState(root));
            if (lock) {
                auto state = readState(root);
                if (state && finishTrial(*state, trial, confirmed) && writeState(root, *state) && confirmed)
                    committed = std::move(state);
            }
        }
        if (committed) retireVersions(root, *committed);
        if (stillRunning) return lateExit;
        if (confirmed || active.empty()) return process ? waitForExit(process.get()) : 1;
    }

    if (!haveExecutable(root, active))
        return launchError(L"No working installation found. Please reinstall Mucke, Baby!");
    const Handle process(start(executable(root, active), arguments, lease.get()));
    if (!process) return launchError(L"Unable to start the installed version of Mucke, Baby!");
    const auto exit = waitForExit(process.get());
    // Nach einem späteren regulären Start erneut versuchen, falls noch Dateien
    // der alten Version belegt waren. Abfragen und fehlgeschlagene Starts räumen nicht auf.
    if (exit == 0 && !controlOnly(arguments)) {
        std::optional<InstallState> state;
        {
            const Handle lock(lockState(root));
            if (lock) state = readState(root);
        }
        if (state && state->active == active) retireVersions(root, *state);
    }
    return exit;
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    const auto program = modulePath();
    const auto root = program.parent_path();
    if (root.empty()) return 1;
    int count = 0;
    auto **raw = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!raw) return 1;
    std::vector<std::wstring> arguments(raw + 1, raw + count);
    LocalFree(raw);
    if (arguments.size() == 1 && arguments.front() == L"--finish-launcher")
        return finishLauncher(root) ? 0 : 1;
    if (!arguments.empty() && (arguments.front() == L"--stage" || arguments.front() == L"--stage-and-refresh"
                               || arguments.front() == L"--can-stage")) {
        if ((arguments.size() != 2 && arguments.size() != 3)
            || arguments[1].find_first_not_of(L"0123456789.-retry") != std::wstring::npos) return 1;
        std::string directory;
        for (const auto character : arguments[1]) directory.push_back(static_cast<char>(character));
        if (directoryVersion(directory).empty()) return 1;
        const auto target = arguments.size() == 3 ? fs::path(arguments[2]) : root;
        if (!target.is_absolute()) return 1;
        if (arguments.front() == L"--can-stage") {
            const auto state = readState(target);
            return state && canStage(*state, directory) ? 0 : 1;
        }
        return stageVersion(target, directory, arguments.front() == L"--stage-and-refresh") ? 0 : 1;
    }
    if (arguments == std::vector<std::wstring>{L"--refresh-launcher"}
        && program.filename() == L"MuckePackageMaintenance.exe")
        return refreshLauncher(root) ? 0 : 1;
    if (program.filename() == L"MuckePackageMaintenance.exe" && arguments.size() == 1) {
        // Das Deinstallationsprogramm hält beide Sperren vor dem Warten und Löschen.
        if (arguments.front() == L"--wait-for-launchers")
            return waitForLauncher(root, true, 5000) && waitForLauncher(root, false, 5000) ? 0 : 1;
        if (arguments.front() == L"--remove-packages") {
            removePackages(root);
            return 0;
        }
    }
    if (!arguments.empty() && (arguments.front().empty() || arguments.front().front() != L'-'))
        return launch(root, arguments);
    if (!resolvePaths(arguments)) return 2;
    return launch(root, arguments);
}
