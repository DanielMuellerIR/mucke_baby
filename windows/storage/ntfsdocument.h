#pragma once
#include "ntfsfiles.h"

namespace Mucke::Ntfs {
struct DocumentState {
    FileStamp current;
    FileStamp previous;
};

namespace Detail {
inline Handle openForRotation(const Directory &directory, std::wstring_view name, DWORD &error) {
    // Fremde Leser dürfen offen bleiben, wenn sie das Umbenennen erlauben.
    // Fremde Schreib- und Löschzugriffe bleiben während der Rotation gesperrt.
    constexpr int retryCount = 3;
    for (int attempt = 0;; ++attempt) {
        auto file = directory.openFile(name, GENERIC_READ | DELETE, FILE_SHARE_READ, OPEN_EXISTING, &error);
        if (file || error != ERROR_SHARING_VIOLATION || attempt == retryCount)
            return file;
        Sleep(15);
    }
}

inline bool markPrevious(HANDLE file, bool erase) {
    // Beim Schließen des markierten Handles wird der Name frei. Offene
    // Leser behalten ihren Zugriff auf die Bytes der bisherigen Generation.
    FILE_DISPOSITION_INFO_EX info{FILE_DISPOSITION_FLAG_POSIX_SEMANTICS
        | (erase ? FILE_DISPOSITION_FLAG_DELETE : FILE_DISPOSITION_FLAG_DO_NOT_DELETE)};
    return SetFileInformationByHandle(file, FileDispositionInfoEx, &info, sizeof(info));
}
} // namespace Detail

// Der aufrufende Store hält seine exklusive Instanzsperre. Die Vorgängerdatei
// bleibt bei jedem Prozessabbruch zwischen den beiden Umbenennungen lesbar.
inline bool replaceDocument(const Directory &directory, std::wstring_view name, std::wstring_view backup,
                            std::wstring_view temporary, DocumentState &document,
                            const char *bytes, size_t length, bool discardPrevious = false) {
    auto staging = directory.openFile(temporary, GENERIC_READ | GENERIC_WRITE | DELETE, 0, CREATE_NEW);
    if (!staging)
        return false;
    const auto abandon = [&] {
        remove(staging.get());
        return false;
    };
    if (!writeAll(staging.get(), bytes, length) || !FlushFileBuffers(staging.get()))
        return abandon();
    const auto staged = stamp(staging.get());
    if (!staged)
        return abandon();

    Handle old, previous;
    const bool hadCurrent = bool(document.current);
    const auto reserved = std::wstring(temporary) + L".previous";
    bool previousMoved = false, currentMoved = false;
    const auto rollback = [&] {
        abandon();
        staging.reset();
        if (currentMoved && publish(old.get(), directory, name)) {
            document.current = stamp(old.get());
            document.previous = {};
        }
        if (previousMoved && publish(previous.get(), directory, backup))
            document.previous = stamp(previous.get());
        return false;
    };

    if (hadCurrent || discardPrevious) {
        DWORD error = ERROR_SUCCESS;
        previous = Detail::openForRotation(directory, backup, error);
        // Bei einer normalen Rotation darf ein entfernter Vorgänger fehlen.
        if (previous ? !(stamp(previous.get()) == document.previous)
                     : !absent(error) || (!hadCurrent && document.previous))
            return abandon();
        if (hadCurrent) {
            old = Detail::openForRotation(directory, name, error);
            if (!(stamp(old.get()) == document.current))
                return abandon();
            // Der belegte Sicherungsname muss frei werden. Den vorherigen
            // Inhalt bis zum Abschluss unter dem reservierten Namen halten.
            if (previous) {
                if (!publish(previous.get(), directory, reserved))
                    return abandon();
                previousMoved = true;
                document.previous = {};
            }
            if (!publish(old.get(), directory, backup))
                return rollback();
            currentMoved = true;
            document.previous = stamp(old.get());
            document.current = {};
        }
    }

    if (!publish(staging.get(), directory, name))
        return rollback();
    if (previous && !Detail::markPrevious(previous.get(), true))
        return rollback();
    if (discardPrevious && old && !Detail::markPrevious(old.get(), true)) {
        if (previous)
            Detail::markPrevious(previous.get(), false);
        return rollback();
    }
    previous.reset();
    if (discardPrevious) {
        old.reset();
        document.previous = {};
    }
    staging.reset();
    const auto published = directory.openRead(name);
    const auto observed = stamp(published.get());
    if (!staged.sameIdentity(observed))
        return false;
    document.current = observed;
    return true;
}
} // namespace Mucke::Ntfs
