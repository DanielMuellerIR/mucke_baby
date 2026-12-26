#include "../ntfsdocument.h"
#include <winioctl.h>
#include <filesystem>
#include <iostream>
#include <thread>

using namespace Mucke::Ntfs;

namespace {
bool check(bool result, const char *description) {
    const auto error = GetLastError();
    std::cout << (result ? "PASS " : "FAIL ") << description;
    if (!result)
        std::cout << " (GetLastError=" << error << ")";
    std::cout << '\n';
    return result;
}

bool run(const std::wstring &program, const std::wstring &arguments) {
    auto command = L"\"" + program + L"\" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &startup, &process))
        return false;
    Handle thread(process.hThread), child(process.hProcess);
    if (WaitForSingleObject(child.get(), 15000) != WAIT_OBJECT_0) {
        TerminateProcess(child.get(), 1);
        WaitForSingleObject(child.get(), INFINITE);
        return false;
    }
    DWORD code = 1;
    return GetExitCodeProcess(child.get(), &code) && code == 0;
}

bool junction(const std::wstring &path, const std::wstring &target) {
    if (!CreateDirectoryW(path.c_str(), nullptr))
        return false;
    Handle directory(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!directory)
        return false;
    struct Mount {
        DWORD tag;
        WORD length, reserved;
        WORD substituteOffset, substituteLength, printOffset, printLength;
        wchar_t paths[32768];
    };
    auto data = std::make_unique<Mount>();
    const auto substitute = L"\\??\\" + target;
    data->tag = IO_REPARSE_TAG_MOUNT_POINT;
    data->substituteLength = WORD(substitute.size() * sizeof(wchar_t));
    data->printOffset = data->substituteLength + sizeof(wchar_t);
    data->printLength = WORD(target.size() * sizeof(wchar_t));
    data->length = WORD(sizeof(WORD) * 4 + data->printOffset + data->printLength + sizeof(wchar_t));
    std::memcpy(data->paths, substitute.c_str(), data->substituteLength + sizeof(wchar_t));
    std::memcpy(data->paths + data->printOffset / sizeof(wchar_t), target.c_str(), data->printLength + sizeof(wchar_t));
    DWORD returned = 0;
    return DeviceIoControl(directory.get(), FSCTL_SET_REPARSE_POINT, data.get(), data->length + 8,
                           nullptr, 0, &returned, nullptr);
}

std::string wave() {
    // Halbe Sekunde PCM-Stille, unabhängig von Codecs und externen Dateien.
    std::string bytes("RIFF\x64\x1F\0\0" "WAVEfmt \x10\0\0\0\x01\0\x01\0"
                      "\x40\x1F\0\0\x80\x3E\0\0\x02\0\x10\0" "data\x40\x1F\0\0", 44);
    bytes.append(8000, '\0');
    return bytes;
}

bool test(const std::wstring &root, const wchar_t *ffprobe, const wchar_t *ffmpeg) {
    auto directory = Directory::open(root + L"\\Aufnahmen", true);
    if (!check(bool(directory), "local NTFS parents and directory"))
        return false;
    std::uint64_t free = 0;
    bool ok = check(directory.freeBytes(free) && free > 0, "free bytes on destination volume");
    const auto name = L"Aufnahme-\u00e4.wav";
    const auto source = directory.childPath(name);
    const auto bytes = wave();
    DWORD creationError = ERROR_SUCCESS;
    auto writable = directory.openFile(name, GENERIC_WRITE, FILE_SHARE_READ, CREATE_NEW, &creationError);
    if (!writable)
        SetLastError(creationError);
    if (!check(bool(writable), "Unicode source and exclusive creation")
        || !check(writeAll(writable.get(), bytes.data(), bytes.size()), "write source fixture")
        || !check(FlushFileBuffers(writable.get()) != 0, "flush source fixture"))
        return false;
    writable.reset();
    auto reader = directory.openRead(name);
    const auto original = stamp(reader.get());
    if (!check(original && original.size == std::int64_t(bytes.size()), "held single-link file identity"))
        return false;

    const auto renamePath = directory.childPath(L"other.wav");
    ok &= check(!MoveFileW(source.c_str(), renamePath.c_str()), "held source refuses rename");
    ok &= check(!DeleteFileW(source.c_str()), "held source refuses delete");
    ok &= check(!MoveFileW(directory.path().c_str(), (root + L"\\other").c_str()), "held parent refuses rename");
    ok &= check(!directory.openFile(name, GENERIC_WRITE, FILE_SHARE_READ, OPEN_EXISTING), "held source refuses writers");
    ok &= check(!directory.openFile(L"CON.wav", GENERIC_WRITE, 0, CREATE_NEW)
                    && !directory.openFile(L"file.wav:ads", GENERIC_WRITE, 0, CREATE_NEW)
                    && !directory.openFile(L"space. ", GENERIC_WRITE, 0, CREATE_NEW),
                "reserved names, alternate streams and trailing characters rejected");
    ok &= check(run(ffprobe, L"-v error -show_entries stream=codec_name -of csv=p=0 \"" + source + L"\""),
                "absolute FFprobe in a child process reads the held Unicode path");
    ok &= check(run(ffmpeg, L"-nostdin -hide_banner -loglevel error -i \"" + source + L"\" -f null -"),
                "absolute FFmpeg in a child process decodes the held Unicode path");
    ok &= check(stamp(reader.get()) == original, "identity and revision unchanged after both processes");
    reader.reset();

    const auto hard = directory.childPath(L"hard.wav");
    const bool hardCreated = CreateHardLinkW(hard.c_str(), source.c_str(), nullptr);
    ok &= check(hardCreated, "hard link fixture created");
    if (hardCreated) {
        ok &= check(!directory.openRead(name), "hard link deters reads");
        ok &= check(DeleteFileW(hard.c_str()), "hard link fixture removed");
        ok &= check(bool(directory.openRead(name)), "single-link source readable after unlink");
    }
    const auto redirected = root + L"\\redirected";
    ok &= check(junction(redirected, directory.path()) && !Directory::open(redirected)
                    && RemoveDirectoryW(redirected.c_str()), "directory junction rejected");

    auto staging = directory.openFile(L"stage.tmp", GENERIC_READ | GENERIC_WRITE | DELETE, 0, CREATE_NEW);
    ok &= check(staging && writeAll(staging.get(), "new", 3) && FlushFileBuffers(staging.get())
                    && !publish(staging.get(), directory, name), "publication refuses an existing target");
    reader = directory.openRead(name);
    std::string actual(bytes.size(), '\0');
    ok &= check(reader && readAll(reader.get(), actual.data(), actual.size()) && actual == bytes,
                "existing target contains original bytes");
    reader.reset();
    ok &= check(staging && publish(staging.get(), directory, L"index.json"), "exclusive publication into vacant name");
    staging.reset();
    auto old = directory.openFile(L"index.json", GENERIC_READ | DELETE, 0, OPEN_EXISTING);
    ok &= check(old && publish(old.get(), directory, L"index.previous.json"), "held index moves into recovery slot");
    old.reset();
    DWORD error = ERROR_SUCCESS;
    auto current = directory.openRead(L"index.json", &error);
    auto previous = directory.openRead(L"index.previous.json");
    char recovered[3]{};
    ok &= check(!current && absent(error) && previous && readAll(previous.get(), recovered, sizeof(recovered))
                    && std::string_view(recovered, sizeof(recovered)) == "new", "opening previous index after interrupted replacement");
    previous.reset();

    DocumentState document;
    const auto commit = [&](const char *bytes) {
        return replaceDocument(directory, L"document.json", L"document.previous.json", L"document.tmp",
                               document, bytes, 3);
    };
    ok &= check(commit("one") && commit("two") && commit("xyz"), "atomic document commits through two rotations");
    auto prior = directory.openRead(L"document.previous.json");
    auto latest = directory.openRead(L"document.json");
    char priorBytes[3]{}, latestBytes[3]{};
    ok &= check(prior && latest && readAll(prior.get(), priorBytes, sizeof(priorBytes))
                    && readAll(latest.get(), latestBytes, sizeof(latestBytes))
                    && std::string_view(priorBytes, sizeof(priorBytes)) == "two"
                    && std::string_view(latestBytes, sizeof(latestBytes)) == "xyz",
                "last complete generation and previous generation contain exact data");

    prior.reset();
    latest.reset();
    constexpr DWORD fullSharing = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    prior = directory.openFile(L"document.previous.json", GENERIC_READ, fullSharing, OPEN_EXISTING);
    latest = directory.openFile(L"document.json", GENERIC_READ, fullSharing, OPEN_EXISTING);
    ok &= check(prior && latest && commit("new"), "rotation allows live readers with full sharing");
    ok &= check(prior && latest && readAll(prior.get(), priorBytes, sizeof(priorBytes))
                    && readAll(latest.get(), latestBytes, sizeof(latestBytes))
                    && std::string_view(priorBytes, sizeof(priorBytes)) == "two"
                    && std::string_view(latestBytes, sizeof(latestBytes)) == "xyz",
                "existing readers continue to see the old bytes after rotation");
    prior.reset();
    latest.reset();

    auto blocker = directory.openRead(L"document.json");
    DWORD sharingError = ERROR_SUCCESS;
    const auto blocked = directory.openFile(L"document.json", GENERIC_READ | DELETE, FILE_SHARE_READ, OPEN_EXISTING,
                                            &sharingError);
    ok &= check(blocker && !blocked && sharingError == ERROR_SHARING_VIOLATION, "reader without delete sharing blocks rotation");
    std::thread release([handle = std::move(blocker)]() mutable {
        Sleep(25);
        handle.reset();
    });
    auto retried = Detail::openForRotation(directory, L"document.json", sharingError);
    release.join();
    ok &= check(retried && sharingError == ERROR_SUCCESS && stamp(retried.get()) == document.current,
                "retry accepts the same file after a short sharing conflict clears");
    retried.reset();

    auto writer = directory.openFile(L"document.previous.json", GENERIC_WRITE, fullSharing, OPEN_EXISTING);
    ok &= check(writer && !commit("bad"), "open writer prevents rotation even when it shares all access");
    writer.reset();
    latest = directory.openRead(L"document.json");
    prior = directory.openRead(L"document.previous.json");
    ok &= check(latest && prior && readAll(latest.get(), latestBytes, sizeof(latestBytes))
                    && readAll(prior.get(), priorBytes, sizeof(priorBytes))
                    && std::string_view(latestBytes, sizeof(latestBytes)) == "new"
                    && std::string_view(priorBytes, sizeof(priorBytes)) == "xyz",
                "persistent conflict preserves both named generations");

    auto longPath = root;
    for (const wchar_t component : {L'a', L'b', L'c'}) {
        longPath += L'/';
        longPath.append(90, component);
    }
    DWORD longError = ERROR_SUCCESS;
    auto longDirectory = Directory::open(longPath, true, &longError);
    if (!longDirectory)
        SetLastError(longError);
    ok &= check(bool(longDirectory), "open directory beyond MAX_PATH");
    auto longFile = longDirectory.openFile(L"stage.tmp", GENERIC_WRITE | DELETE, 0, CREATE_NEW, &longError);
    if (!longFile)
        SetLastError(longError);
    ok &= check(bool(longFile), "create staging file beyond MAX_PATH");
    if (longFile) {
        ok &= check(writeAll(longFile.get(), "long", 4) && FlushFileBuffers(longFile.get()),
                    "write and flush staging file beyond MAX_PATH");
        ok &= check(publish(longFile.get(), longDirectory, L"Ergebnis.json"), "exclusive publication beyond MAX_PATH");
    }
    longFile.reset();
    ok &= check(bool(longDirectory.openRead(L"Ergebnis.json")), "read published file beyond MAX_PATH");
    return ok;
}
} // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc != 3 || !std::filesystem::path(argv[1]).is_absolute() || !std::filesystem::path(argv[2]).is_absolute()) {
        std::cerr << "Usage: ntfs_probe.exe <absolute ffprobe.exe> <absolute ffmpeg.exe>\n";
        return 2;
    }
    wchar_t temporary[MAX_PATH + 1]{};
    const DWORD length = GetTempPathW(DWORD(std::size(temporary)), temporary);
    if (!length || length >= std::size(temporary))
        return 2;
    const auto root = std::wstring(temporary) + L"mucke-ntfs-probe-" + std::to_wstring(GetCurrentProcessId())
        + L"-" + std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(root.c_str(), nullptr))
        return 2;
    const bool success = test(root, argv[1], argv[2]);
    std::error_code error;
    std::filesystem::remove_all(std::filesystem::path(nativePath(root)), error);
    return success && !error ? 0 : 1;
}
