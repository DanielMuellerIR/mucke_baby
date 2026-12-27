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

inline bool unlinkPrevious(HANDLE file) {
    // Beim Schließen dieses Handles wird der Name frei. Offene Leser können
    // ihre alte Datei bis zum Schließen ihres eigenen Handles weiter lesen.
    FILE_DISPOSITION_INFO_EX info{FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS};
    return regular(file) && SetFileInformationByHandle(file, FileDispositionInfoEx, &info, sizeof(info));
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

    Handle old;
    const bool hadCurrent = bool(document.current);
    if (hadCurrent) {
        DWORD error = ERROR_SUCCESS;
        old = Detail::openForRotation(directory, name, error);
        if (!(stamp(old.get()) == document.current))
            return abandon();
        if (document.previous) {
            auto previous = Detail::openForRotation(directory, backup, error);
            if (previous ? !(stamp(previous.get()) == document.previous) || !Detail::unlinkPrevious(previous.get())
                         : !absent(error))
                return abandon();
            document.previous = {};
        }
        if (!publish(old.get(), directory, backup))
            return abandon();
        document.previous = stamp(old.get());
        document.current = {};
    } else if (discardPrevious) {
        // Nach einer Wiederherstellung kann der Vorgänger die einzige Kopie sein.
        // Einen beim Laden unbekannten oder inzwischen ausgetauschten Bestand schützen.
        DWORD error = ERROR_SUCCESS;
        old = Detail::openForRotation(directory, backup, error);
        if (old ? !(stamp(old.get()) == document.previous) : document.previous || !absent(error))
            return abandon();
    }

    const auto rollback = [&] {
        if (hadCurrent && publish(old.get(), directory, name)) {
            document.current = stamp(old.get());
            document.previous = {};
        }
        return false;
    };
    if (!publish(staging.get(), directory, name)) {
        abandon();
        return rollback();
    }
    if (discardPrevious && old) {
        // Erst nach der Veröffentlichung löschen. Beide Dateien sind bis dahin
        // über ihre geprüften Handles gegen fremde Änderungen geschützt.
        if (!Detail::unlinkPrevious(old.get())) {
            abandon();
            staging.reset();
            return rollback();
        }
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
