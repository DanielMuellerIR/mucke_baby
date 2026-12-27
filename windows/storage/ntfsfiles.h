#pragma once

// Die Pfade und Handles dieses Adapters sind ausschließlich für lokales NTFS bestimmt.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <memory>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Mucke::Ntfs {
class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE value) : value_(value) {}
    ~Handle() { reset(); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    Handle(Handle &&other) noexcept : value_(other.release()) {}
    Handle &operator=(Handle &&other) noexcept {
        if (this != &other) {
            reset();
            value_ = other.release();
        }
        return *this;
    }
    explicit operator bool() const { return value_ != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return value_; }
    HANDLE release() { return std::exchange(value_, INVALID_HANDLE_VALUE); }
    void reset() {
        if (*this)
            CloseHandle(release());
    }
private:
    HANDLE value_ = INVALID_HANDLE_VALUE;
};

inline bool equalName(std::wstring_view first, std::wstring_view second) {
    return first.size() == second.size()
        && CompareStringOrdinal(first.data(), int(first.size()), second.data(), int(second.size()), TRUE) == CSTR_EQUAL;
}

inline bool validName(std::wstring_view name) {
    if (name.empty() || name.size() > 255 || name == L"." || name == L".."
        || name.back() == L'.' || name.back() == L' ')
        return false;
    for (wchar_t ch : name)
        if (ch < 32 || std::wstring_view(L"\\/:*?\"<>|").find(ch) != std::wstring_view::npos)
            return false;
    auto stem = name.substr(0, name.find(L'.'));
    while (!stem.empty() && stem.back() == L' ')
        stem.remove_suffix(1);
    for (auto reserved : {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"})
        if (equalName(stem, reserved))
            return false;
    if (stem.size() == 4 && (equalName(stem.substr(0, 3), L"COM") || equalName(stem.substr(0, 3), L"LPT"))
        && std::wstring_view(L"0123456789\u00b9\u00b2\u00b3").find(stem[3]) != std::wstring_view::npos)
        return false;
    return true;
}

inline std::wstring nativePath(const std::wstring &path) {
    return path.empty() ? std::wstring() : L"\\\\?\\" + path;
}

inline bool regular(HANDLE handle, bool allowMultipleLinks = false) {
    if (handle == INVALID_HANDLE_VALUE || GetFileType(handle) != FILE_TYPE_DISK)
        return false;
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    FILE_STANDARD_INFO info{};
    return GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &attributes, sizeof(attributes))
        && !(attributes.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        && GetFileInformationByHandleEx(handle, FileStandardInfo, &info, sizeof(info))
        && !info.DeletePending && (allowMultipleLinks || info.NumberOfLinks == 1);
}

struct FileStamp {
    FILE_ID_INFO id{};
    std::int64_t size = -1;
    std::int64_t modified = 0;
    std::int64_t changed = 0;
    explicit operator bool() const { return size >= 0; }
    bool sameIdentity(const FileStamp &other) const {
        return *this && other && id.VolumeSerialNumber == other.id.VolumeSerialNumber
            && std::memcmp(id.FileId.Identifier, other.id.FileId.Identifier, sizeof(id.FileId.Identifier)) == 0;
    }
    bool operator==(const FileStamp &other) const {
        return sameIdentity(other) && size == other.size && modified == other.modified && changed == other.changed;
    }
};

inline FileStamp stamp(HANDLE handle) {
    FileStamp result;
    FILE_STANDARD_INFO standard{};
    FILE_BASIC_INFO basic{};
    if (regular(handle) && GetFileInformationByHandleEx(handle, FileIdInfo, &result.id, sizeof(result.id))
        && GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard))
        && GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic))) {
        result.size = standard.EndOfFile.QuadPart;
        result.modified = basic.LastWriteTime.QuadPart;
        result.changed = basic.ChangeTime.QuadPart;
    }
    return result;
}

inline std::wstring pathOf(HANDLE handle) {
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    wchar_t canonical[32768];
    const DWORD length = GetFinalPathNameByHandleW(handle, canonical, DWORD(std::size(canonical)),
                                                   FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length < 7 || length >= std::size(canonical) || std::wstring_view(canonical, 4) != L"\\\\?\\"
        || canonical[5] != L':' || canonical[6] != L'\\')
        return {};
    return std::wstring(canonical + 4, length - 4);
}

namespace Detail {
inline Handle openRelative(HANDLE parent, std::wstring_view name, DWORD access, DWORD share,
                           ULONG disposition, bool directory, DWORD *error = nullptr) {
    // Relative Handles lassen keine erneute Auflösung eines zuvor geprüften Pfads zu.
    static const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    static const auto create = ntdll ? reinterpret_cast<decltype(&NtCreateFile)>(GetProcAddress(ntdll, "NtCreateFile")) : nullptr;
    static const auto toDosError = ntdll ? reinterpret_cast<decltype(&RtlNtStatusToDosError)>(GetProcAddress(ntdll, "RtlNtStatusToDosError")) : nullptr;
    if (!create || !toDosError) {
        if (error)
            *error = ERROR_NOT_SUPPORTED;
        return {};
    }
    const auto length = USHORT(name.size() * sizeof(wchar_t));
    UNICODE_STRING relative{length, length, const_cast<wchar_t *>(name.data())};
    OBJECT_ATTRIBUTES object{};
    InitializeObjectAttributes(&object, &relative, OBJ_CASE_INSENSITIVE, parent, nullptr);
    IO_STATUS_BLOCK result{};
    HANDLE value = INVALID_HANDLE_VALUE;
    const ULONG options = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT
        | (directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE);
    const auto status = create(&value, access | SYNCHRONIZE, &object, &result, nullptr, FILE_ATTRIBUTE_NORMAL,
                               share, disposition, options, nullptr, 0);
    if (error)
        *error = status < 0 ? toDosError(status) : ERROR_SUCCESS;
    return status < 0 ? Handle() : Handle(value);
}
} // namespace Detail

class Directory {
public:
    Directory() = default;
    explicit operator bool() const { return !components_.empty(); }
    const std::wstring &path() const { return path_; }

    static Directory open(std::wstring path, bool create = false, DWORD *error = nullptr) {
        if (error)
            *error = ERROR_INVALID_NAME;
        std::replace(path.begin(), path.end(), L'/', L'\\');
        if (path.size() < 3 || ((path[0] < L'A' || path[0] > L'Z') && (path[0] < L'a' || path[0] > L'z'))
            || path[1] != L':' || path[2] != L'\\')
            return {};
        Directory result;
        result.path_ = path.substr(0, 3);
        const auto drive = GetDriveTypeW(result.path_.c_str());
        if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE)
            return {};
        constexpr DWORD directoryAccess = FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES;
        constexpr DWORD directoryShare = FILE_SHARE_READ | FILE_SHARE_WRITE;
        Handle volume(CreateFileW(nativePath(result.path_).c_str(), directoryAccess, directoryShare,
                                  nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        if (!result.hold(std::move(volume))) {
            if (error)
                *error = GetLastError();
            return {};
        }
        wchar_t filesystem[32]{};
        if (!GetVolumeInformationByHandleW(result.components_.front().get(), nullptr, 0,
                                           nullptr, nullptr, nullptr, filesystem, DWORD(std::size(filesystem)))
            || !equalName(filesystem, L"NTFS"))
            return {};

        for (size_t cursor = 3; cursor < path.size();) {
            const size_t next = path.find(L'\\', cursor);
            const auto part = path.substr(cursor, next == std::wstring::npos ? next : next - cursor);
            if (!validName(part))
                return {};
            if (result.path_.back() != L'\\')
                result.path_ += L'\\';
            result.path_ += part;
            DWORD openError = ERROR_SUCCESS;
            auto component = Detail::openRelative(result.handle(), part, directoryAccess, directoryShare,
                                                  create ? FILE_OPEN_IF : FILE_OPEN, true, &openError);
            if (!result.hold(std::move(component))) {
                if (error)
                    *error = openError != ERROR_SUCCESS ? openError : ERROR_ACCESS_DENIED;
                return {};
            }
            if (next == std::wstring::npos)
                break;
            cursor = next + 1;
        }
        // Der normalisierte Pfad schließt Laufwerksalias und 8.3-Namen in Schutzvergleichen aus.
        auto canonical = pathOf(result.handle());
        if (canonical.empty() || !equalName(std::wstring_view(canonical).substr(0, 3),
                                            std::wstring_view(result.path_).substr(0, 3))) {
            if (error)
                *error = canonical.empty() ? GetLastError() : ERROR_INVALID_DRIVE;
            return {};
        }
        result.path_ = std::move(canonical);
        if (error)
            *error = ERROR_SUCCESS;
        return result;
    }

    HANDLE handle() const { return *this ? components_.back().get() : INVALID_HANDLE_VALUE; }

    std::wstring childPath(std::wstring_view name) const {
        if (!*this || !validName(name))
            return {};
        std::wstring result = path_;
        if (result.back() != L'\\')
            result += L'\\';
        result += name;
        return result;
    }

    bool contains(HANDLE file) const {
        if (!*this)
            return false;
        const auto actual = pathOf(file);
        const auto prefix = path_.back() == L'\\' ? path_ : path_ + L'\\';
        return actual.size() > prefix.size() && actual.compare(0, prefix.size(), prefix) == 0
            && actual.find(L'\\', prefix.size()) == std::wstring::npos;
    }

    Handle openRead(std::wstring_view name, DWORD *error = nullptr) const {
        return openFile(name, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, error);
    }

    Handle openFile(std::wstring_view name, DWORD access, DWORD share, DWORD mode,
                    DWORD *error = nullptr) const {
        if (!*this || !validName(name) || (mode != OPEN_EXISTING && mode != CREATE_NEW && mode != OPEN_ALWAYS)) {
            if (error)
                *error = ERROR_INVALID_NAME;
            return {};
        }
        const auto disposition = mode == OPEN_EXISTING ? FILE_OPEN : mode == CREATE_NEW ? FILE_CREATE : FILE_OPEN_IF;
        auto result = Detail::openRelative(handle(), name, access | FILE_READ_ATTRIBUTES, share, disposition, false, error);
        if (!result)
            return {};
        if (!regular(result.get()) || !contains(result.get())) {
            if (error)
                *error = ERROR_ACCESS_DENIED;
            return {};
        }
        if (error)
            *error = ERROR_SUCCESS;
        return result;
    }

    bool freeBytes(std::uint64_t &bytes) const {
        if (!*this)
            return false;
        ULARGE_INTEGER available{};
        // Alle Teile wurden auf demselben lokalen Volume und ohne Mountpoint geöffnet.
        if (!GetDiskFreeSpaceExW(nativePath(path_.substr(0, 3)).c_str(), &available, nullptr, nullptr))
            return false;
        bytes = available.QuadPart;
        return true;
    }

private:
    bool hold(Handle handle) {
        // Fehlende Löschfreigabe hält die Eltern an ihrem Ort. Umbenennungen
        // von Dateien brauchen weiterhin Schreibfreigabe am Zielverzeichnis.
        FILE_ATTRIBUTE_TAG_INFO attributes{};
        if (!handle || !GetFileInformationByHandleEx(handle.get(), FileAttributeTagInfo, &attributes, sizeof(attributes))
            || !(attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            || (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
        components_.push_back(std::move(handle));
        return true;
    }
    std::wstring path_;
    std::vector<Handle> components_;
};

inline bool absent(DWORD error) { return error == ERROR_FILE_NOT_FOUND; }

inline DWORD transferSize(size_t bytes) { return DWORD((std::min)(bytes, size_t(1024 * 1024))); }
inline bool writeAll(HANDLE file, const char *data, size_t size) {
    while (size) {
        DWORD written = 0;
        if (!WriteFile(file, data, transferSize(size), &written, nullptr) || written == 0)
            return false;
        size -= written;
        data += written;
    }
    return true;
}
inline bool readAll(HANDLE file, char *data, size_t size) {
    while (size) {
        DWORD read = 0;
        if (!ReadFile(file, data, transferSize(size), &read, nullptr) || read == 0)
            return false;
        size -= read;
        data += read;
    }
    return true;
}
inline bool seek(HANDLE file, std::int64_t offset) {
    LARGE_INTEGER position{};
    position.QuadPart = offset;
    return SetFilePointerEx(file, position, nullptr, FILE_BEGIN);
}
inline bool remove(HANDLE file) {
    FILE_DISPOSITION_INFO info{TRUE};
    return regular(file) && SetFileInformationByHandle(file, FileDispositionInfo, &info, sizeof(info));
}

inline bool publishFrom(HANDLE file, const Directory &source, const Directory &directory, std::wstring_view name) {
    const auto destination = directory.childPath(name);
    if (destination.empty() || destination.size() >= 32763 || !regular(file) || !source.contains(file))
        return false;
    const auto path = destination.size() >= MAX_PATH ? nativePath(destination) : destination;
    // Beide Ordner sind bis zur Umbenennung gegen Austausch geschützt.
    // Auf einem anderen Volume scheitert die Operation ohne Kopier-Fallback.
    const DWORD bytes = DWORD(path.size() * sizeof(wchar_t));
    const DWORD size = DWORD(sizeof(FILE_RENAME_INFO)) + bytes;
    // new liefert die für FILE_RENAME_INFO nötige Ausrichtung.
    auto data = std::make_unique<unsigned char[]>(size);
    auto *info = reinterpret_cast<FILE_RENAME_INFO *>(data.get());
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = nullptr;
    info->FileNameLength = bytes;
    std::memcpy(info->FileName, path.data(), bytes);
    return SetFileInformationByHandle(file, FileRenameInfo, info, size);
}
inline bool publish(HANDLE file, const Directory &directory, std::wstring_view name) {
    return publishFrom(file, directory, directory, name);
}
} // namespace Mucke::Ntfs
