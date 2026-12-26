#pragma once
#include "ntfsfiles.h"

namespace Mucke::Ntfs {
struct DocumentState {
    FileStamp current;
    FileStamp previous;
};

// Der aufrufende Store hält seine exklusive Instanzsperre. Die Vorgängerdatei
// bleibt bei jedem Prozessabbruch zwischen den beiden Umbenennungen lesbar.
inline bool replaceDocument(const Directory &directory, std::wstring_view name, std::wstring_view backup,
                            std::wstring_view temporary, DocumentState &document,
                            const char *bytes, size_t length) {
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
    if (document.current) {
        old = directory.openFile(name, GENERIC_READ | DELETE, 0, OPEN_EXISTING);
        if (!(stamp(old.get()) == document.current))
            return abandon();
        if (document.previous) {
            DWORD error = ERROR_SUCCESS;
            auto previous = directory.openFile(backup, GENERIC_READ | DELETE, 0, OPEN_EXISTING, &error);
            if (previous ? !(stamp(previous.get()) == document.previous) || !remove(previous.get()) : !absent(error))
                return abandon();
            document.previous = {};
        }
        if (!publish(old.get(), directory, backup))
            return abandon();
        document.previous = stamp(old.get());
        document.current = {};
    }

    if (!publish(staging.get(), directory, name)) {
        if (old && publish(old.get(), directory, name)) {
            document.current = stamp(old.get());
            document.previous = {};
        }
        return abandon();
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
