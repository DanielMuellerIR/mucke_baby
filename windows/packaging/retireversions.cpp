#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

#include "installstate.h"
#include "retireversions.h"

#include <array>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace Mucke::WindowsInstall {
namespace {
namespace fs = std::filesystem;

struct CloseFile {
    void operator()(HANDLE file) const { CloseHandle(file); }
};
using File = std::unique_ptr<void, CloseFile>;

bool plainFileData(HANDLE file, bool directory) {
    BY_HANDLE_FILE_INFORMATION info{};
    return GetFileInformationByHandle(file, &info)
        && ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory
        && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0
        && (directory || info.nNumberOfLinks == 1);
}

File openPath(const fs::path &path, bool directory, bool erase) {
    const auto access = (directory ? FILE_READ_ATTRIBUTES : GENERIC_READ) | (erase ? DELETE : 0);
    // Offene Dateien oder neue Schreibzugriffe unterbinden. Bei Ordnern
    // verhindert der offene Handle, dass der Pfad umbenannt oder ersetzt wird.
    const auto sharing = directory ? FILE_SHARE_READ | FILE_SHARE_WRITE : 0;
    const auto flags = FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0);
    const auto handle = CreateFileW(path.c_str(), access, sharing, nullptr, OPEN_EXISTING, flags, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    File file(handle);
    if (!plainFileData(handle, directory)) return {};
    return file;
}

bool samePath(HANDLE file, const fs::path &path) {
    std::wstring name(path.native().size() + 1, L'\0');
    const auto size = GetFinalPathNameByHandleW(file, name.data(), static_cast<DWORD>(name.size()), FILE_NAME_NORMALIZED);
    return size == path.native().size()
        && CompareStringOrdinal(name.data(), size, path.c_str(), size, TRUE) == CSTR_EQUAL;
}

bool onlyDefaultStream(const fs::path &path) {
    WIN32_FIND_STREAM_DATA stream{};
    const auto search = FindFirstStreamW(path.c_str(), FindStreamInfoStandard, &stream, 0);
    if (search == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_HANDLE_EOF;
    const bool plain = std::wstring_view(stream.cStreamName) == L"::$DATA"
        && !FindNextStreamW(search, &stream) && GetLastError() == ERROR_HANDLE_EOF;
    FindClose(search);
    return plain;
}

std::string hashFile(HANDLE file, std::string *content = nullptr) {
    LARGE_INTEGER size{};
    constexpr LONGLONG maxInventory = 1024 * 1024;
    constexpr LONGLONG maxPayloadFile = 512 * 1024 * 1024;
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0
        || size.QuadPart > (content ? maxInventory : maxPayloadFile)) return {};
    BCRYPT_HASH_HANDLE hash{};
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0) != 0) return {};
    std::array<unsigned char, 65536> buffer;
    std::array<unsigned char, 32> digest;
    DWORD count = 0;
    bool ok = true;
    do {
        ok = ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) != 0
            && BCryptHashData(hash, buffer.data(), count, 0) == 0;
        if (ok && content) content->append(reinterpret_cast<const char *>(buffer.data()), count);
    } while (ok && count);
    ok = ok && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0;
    BCryptDestroyHash(hash);
    if (!ok) return {};
    std::string hex;
    for (const auto byte : digest) {
        constexpr char digits[] = "0123456789ABCDEF";
        hex += digits[byte >> 4];
        hex += digits[byte & 15];
    }
    return hex;
}

bool validHash(std::string_view hash) {
    return hash.size() == 64 && hash.find_first_not_of("0123456789ABCDEF") == hash.npos;
}

// Inventarpfade werden nur als Schlüssel verwendet. Geöffnet werden allein
// tatsächlich gefundene Einträge unter geöffneten, geprüften Verzeichnissen.
using Inventory = std::map<std::string, std::string>;
Inventory parseInventory(std::string_view bytes, std::string_view version) {
    const auto header = "mucke-package-v1 " + std::string(version) + '\n';
    if (bytes.substr(0, header.size()) != header) return {};
    bytes.remove_prefix(header.size());
    Inventory inventory;
    while (!bytes.empty()) {
        const auto end = bytes.find('\n');
        const auto space = bytes.find(' ');
        if (end == bytes.npos || space >= end || space + 1 == end) return {};
        const auto kind = bytes.substr(0, space);
        const auto name = bytes.substr(space + 1, end - space - 1);
        if ((kind != "D" && !validHash(kind)) || !inventory.emplace(name, kind).second) return {};
        bytes.remove_prefix(end + 1);
    }
    for (const auto *name : {"MuckeBaby.exe", "MuckeLauncherUpdate.exe"}) {
        const auto entry = inventory.find(name);
        if (entry == inventory.end() || !validHash(entry->second)) return {};
    }
    return inventory;
}

struct Package {
    std::vector<File> files;
    std::vector<File> directories;
};

bool checkPackage(const fs::path &base, const fs::path &parent, const Inventory &inventory,
                  Package &opened, unsigned depth = 0) {
    if (depth > 32) return false;
    auto directory = openPath(parent, true, true);
    if (!directory || !onlyDefaultStream(parent)) return false;
    opened.directories.push_back(std::move(directory));

    std::error_code error;
    fs::directory_iterator entries(parent, error), end;
    for (; !error && entries != end; entries.increment(error)) {
        const auto &path = entries->path();
        const auto match = inventory.find(path.lexically_relative(base).generic_u8string());
        if (match == inventory.end()) return false;
        if (match->second == "D") {
            if (!checkPackage(base, path, inventory, opened, depth + 1)) return false;
        } else {
            auto file = openPath(path, false, true);
            if (!file || !onlyDefaultStream(path) || hashFile(file.get()) != match->second) return false;
            opened.files.push_back(std::move(file));
        }
    }
    return !error;
}

bool dispose(HANDLE file, bool erase) {
    FILE_DISPOSITION_INFO info{static_cast<BOOLEAN>(erase)};
    return SetFileInformationByHandle(file, FileDispositionInfo, &info, sizeof(info)) != FALSE;
}

void retirePackage(const fs::path &versions, const fs::path &receipt, const std::string &name,
                   const std::string &inventoryHash) {
    const auto inventoryFile = openPath(receipt, false, true);
    std::string content;
    if (!inventoryFile || !onlyDefaultStream(receipt)
        || hashFile(inventoryFile.get(), &content) != inventoryHash) return;
    const auto inventory = parseInventory(content, directoryVersion(name));
    if (inventory.empty()) return;
    const auto folder = versions / name;
    Package opened;
    if (!checkPackage(folder, folder, inventory, opened)) return;

    // Die Vorprüfung öffnet alle Dateien exklusiv und vergleicht ihre Bytes.
    // Eine erst beim Markieren erkannte Belegung bricht die Löschung ab.
    auto file = opened.files.begin();
    for (; file != opened.files.end() && dispose(file->get(), true); ++file) {}
    if (file != opened.files.end()) {
        for (auto marked = opened.files.begin(); marked != file; ++marked) dispose(marked->get(), false);
        return;
    }
    opened.files.clear();
    // Leere Ordner von innen nach außen löschen. Neu hinzugekommene Dateien
    // werden nie angefasst und verhindern das Entfernen ihres Verzeichnisses.
    for (auto it = opened.directories.rbegin(); it != opened.directories.rend(); ++it) {
        if (!dispose(it->get(), true)) return;
        it->reset();
    }
    dispose(inventoryFile.get(), true);
}

void cleanPackages(const fs::path &root, const InstallState *state) {
    const auto activeVersion = state ? directoryVersion(state->active) : std::string_view{};
    if (state && activeVersion.empty()) return;
    const auto &path = root.native();
    if (path.size() < 3 || path[1] != L':' || path[2] != L'\\') return;
    const fs::path absolute = L"\\\\?\\" + path;
    const auto rootDirectory = openPath(absolute, true, false);
    if (!rootDirectory || !samePath(rootDirectory.get(), absolute)) return;
    const auto versions = absolute / L"versions";
    const auto versionsDirectory = openPath(versions, true, false);
    if (!versionsDirectory) return;

    // Es gibt für Altinstallationen ohne Inventar keine sichere Zuordnung.
    // Ebenso bleiben gleich alte Wiederholungen und jede neuere Version liegen.
    constexpr std::wstring_view extension = L".inventory";
    std::error_code error;
    std::vector<fs::path> receipts;
    fs::directory_iterator entries(versions, error), end;
    for (; !error && entries != end; entries.increment(error)) {
        if (entries->path().extension() == extension)
            receipts.push_back(entries->path());
    }
    if (error) return;
    for (const auto &receipt : receipts) {
        const auto stem = receipt.stem();
        const auto &wideName = stem.native();
        if (wideName.size() <= 65 || wideName.find_first_not_of(L"0123456789.-retryABCDEF") != wideName.npos)
            continue;
        const auto filename = stem.u8string();
        const auto separator = filename.size() - 65;
        const auto name = filename.substr(0, separator);
        const auto hash = filename.substr(separator + 1, 64);
        const auto version = directoryVersion(name);
        if (filename[separator] != '-' || !validHash(hash) || version.empty()) continue;
        if (state && (name == state->active || name == state->pending || name == state->trial
                      || !newerVersion(activeVersion, version))) continue;
        try {
            retirePackage(versions, receipt, name, hash);
        } catch (const fs::filesystem_error &) {
            // Ein von Windows gemeldeter Pfad kann sich nicht als UTF-8
            // darstellen lassen. Das betroffene Paket bleibt liegen.
        }
    }
}


} // namespace

void retireVersions(const fs::path &root, const InstallState &state) {
    cleanPackages(root, &state);
}

void removePackages(const fs::path &root) {
    cleanPackages(root, nullptr);
}

}
