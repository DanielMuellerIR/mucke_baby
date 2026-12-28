#include "librarystore.h"
#include "codec_p.h"
#include "librarymerge_p.h"
#include "librarysettings_p.h"
#include "messages_p.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QMap>
#include <QStandardPaths>
#ifdef Q_OS_WIN
#include "../i18n.h"
#include "../../../windows/storage/ntfsdocument.h"
#else
#include <QDirIterator>
#include <QLockFile>
#include <QSaveFile>
#include <sys/stat.h>
#endif
#include <functional>
#include <algorithm>
using namespace Mucke::DataCodec;
namespace Mucke {
namespace {
constexpr qint64 historyByteLimit = 64LL * 1024 * 1024;
#ifdef Q_OS_WIN
constexpr auto localLibraryFormat = "mucke-baby-windows-library";

QByteArray readNativeFile(const Ntfs::Handle &file, const Ntfs::FileStamp &stamp, qint64 limit) {
    require(stamp && stamp.size <= limit, "The data file is not a regular file or is too large.");
    QByteArray bytes("", 0);
    bytes.resize(qsizetype(stamp.size));
    require(Ntfs::readAll(file.get(), bytes.data(), size_t(bytes.size())), "The data file could not be read.");
    return bytes;
}

std::wstring previousName(const QString &name) {
    return (".mucke-" + name + ".previous").toStdWString();
}
#else
constexpr auto localLibraryFormat = "mucke-baby-linux-library";
#endif
// Bekannte V3-Felder: höchstens 14.848 UTF-8-Textbytes, jeweils maximal doppelt
// JSON-escaped, plus konservative 2.048 Bytes für UUIDs, Daten, Schlüssel und Layout.
// Unbekannte Provenienzfelder bleiben erhalten; dafür gilt zusätzlich das exakte Dump-Limit.
static_assert((2LL * (6400 + 8448) + 2048) * 2000 + 2 < historyByteLimit);
QByteArray readFile(const QString &path, qint64 limit = 16 * 1024 * 1024) {
    QFileInfo info(path);
#ifdef Q_OS_WIN
    const auto directory = Ntfs::Directory::open(info.absolutePath().toStdWString());
    require(bool(directory), "The data file could not be read.");
    DWORD error = ERROR_SUCCESS;
    const auto file = directory.openRead(info.fileName().toStdWString(), &error);
    if (!file && Ntfs::absent(error))
        return {};
    return readNativeFile(file, Ntfs::stamp(file.get()), limit);
#else
    if (!info.exists() && !info.isSymLink())
        return {};
    require(info.isFile() && !info.isSymLink() && info.size() <= limit,
            "The data file is not a regular file or is too large.");
    QFile f(path);
    require(f.open(QIODevice::ReadOnly), "The data file could not be read.");
    auto b = f.read(limit + 1);
    require(b.size() <= limit && f.error() == QFileDevice::NoError, "The data file could not be read.");
    return b;
#endif
}
#ifndef Q_OS_WIN
bool saveFile(const QString &path, const QByteArray &b) {
    QSaveFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(b) == b.size() && f.commit();
}
#endif
Json localDocument(const Library &l) {
    auto j = arrays(l);
    j["format"] = localLibraryFormat;
    j["formatVersion"] = 1;
    return j;
}
bool sameLibrary(const Library &left, const Library &right) {
    if (left.stations.size() != right.stations.size() || left.groups.size() != right.groups.size() ||
        left.bookmarks.size() != right.bookmarks.size())
        return false;
    const auto sameStation = [](const Station &a, const Station &b) {
        return a.id == b.id && a.name == b.name && a.url == b.url && a.enabled == b.enabled &&
               a.favorite == b.favorite && a.radioBrowserID == b.radioBrowserID;
    };
    const auto sameGroup = [](const Group &a, const Group &b) {
        return a.id == b.id && a.name == b.name && a.stationIDs == b.stationIDs;
    };
    const auto sameBookmark = [](const Track &a, const Track &b) {
        return a.id == b.id && a.station == b.station && a.raw == b.raw && a.artist == b.artist &&
               a.title == b.title &&
               (a.heardAt.isValid() ? a.heardAt : a.receivedAt) ==
                   (b.heardAt.isValid() ? b.heardAt : b.receivedAt) &&
               a.savedAt == b.savedAt && a.recognition == b.recognition;
    };
    return std::equal(left.stations.begin(), left.stations.end(), right.stations.begin(), sameStation) &&
           std::equal(left.groups.begin(), left.groups.end(), right.groups.begin(), sameGroup) &&
           std::equal(left.bookmarks.begin(), left.bookmarks.end(), right.bookmarks.begin(), sameBookmark);
}
void validateLibraryRecords(const Library &library) {
    require(library.stations.size() <= 2000 && library.groups.size() <= 200 &&
            library.bookmarks.size() <= 20000);
    QSet<QString> stationIDs, groupIDs, bookmarkIDs;
    stationIDs.reserve(library.stations.size());
    groupIDs.reserve(library.groups.size());
    bookmarkIDs.reserve(library.bookmarks.size());
    for (const auto &record : library.stations) {
        const auto parsed = parseStation(stationJson(record));
        require(!stationIDs.contains(parsed.id));
        stationIDs.insert(parsed.id);
    }
    for (const auto &record : library.groups) {
        const auto parsed = parseGroup(groupJson(record));
        require(!groupIDs.contains(parsed.id));
        groupIDs.insert(parsed.id);
        for (const auto &id : parsed.stationIDs)
            require(stationIDs.contains(id));
    }
    for (const auto &record : library.bookmarks) {
        const auto parsed = parseBookmark(bookmarkJson(record));
        require(!bookmarkIDs.contains(parsed.id));
        bookmarkIDs.insert(parsed.id);
    }
}
void validateHistoryTrack(const Track &t) {
    uuid(t.id);
    if (!t.stationID.isEmpty())
        uuid(t.stationID);
    if (!t.sessionID.isEmpty())
        uuid(t.sessionID);
    require(textValid(t.station, 256) && textValid(t.raw, 4096) && textValid(t.artist, 1024) &&
                textValid(t.title, 1024),
            "Listening history contains invalid or oversized fields.");
    const auto validDate = [](const QDateTime &value) {
        return value.isValid() && value.toSecsSinceEpoch() >= -62135596800LL &&
               value.toSecsSinceEpoch() <= 253402300799LL;
    };
    require(validDate(t.receivedAt) && (!t.endedAt.isValid() || validDate(t.endedAt)),
            "Listening history contains invalid or oversized fields.");
    if (!t.recognition.is_null())
        validateRecognition(t.recognition);
}
Json historyJson(const Track &t) {
    validateHistoryTrack(t);
    Json j = {{"id", str(t.id)},
              {"station", str(t.station)},
              {"raw", str(t.raw)},
              {"start", timestamp(t.receivedAt)}};
    if (!t.stationID.isEmpty())
        j["stationID"] = str(t.stationID);
    if (!t.artist.isEmpty())
        j["artist"] = str(t.artist);
    if (!t.title.isEmpty())
        j["title"] = str(t.title);
    if (!t.sessionID.isEmpty())
        j["sessionID"] = str(t.sessionID);
    if (t.endedAt.isValid())
        j["end"] = timestamp(t.endedAt);
    if (t.placeholder)
        j["placeholder"] = true;
    if (!t.recognition.is_null())
        j["recognition"] = t.recognition;
    return j;
}
Track parseHistory(const Json &j) {
    Track t;
    t.id = uuid(requiredString(j, "id"));
    t.station = requiredString(j, "station");
    t.raw = requiredString(j, "raw");
    t.artist = optionalString(j, "artist");
    t.title = optionalString(j, "title");
    t.stationID = optionalString(j, "stationID");
    t.sessionID = optionalString(j, "sessionID");
    t.receivedAt = date(requiredString(j, "start"));
    t.heardAt = t.receivedAt;
    t.endedAt = optionalDate(j, "end");
    t.placeholder = flag(j, "placeholder", false);
    if (j.contains("recognition") && !j["recognition"].is_null()) {
        validateRecognition(j["recognition"]);
        t.recognition = j["recognition"];
    }
    validateHistoryTrack(t);
    return t;
}
template <class T> int byID(const QVector<T> &list, const QString &id) {
    for (int i = 0; i < list.size(); ++i)
        if (list[i].id == id)
            return i;
    return -1;
}
} // namespace
class LibraryStore::Impl {
  public:
    LibraryStore *q;
    QString dir, lastError;
    Library library;
    QVector<Track> history;
    QJsonObject settings;
#ifdef Q_OS_WIN
    Ntfs::Directory directory;
    Ntfs::Handle lock;
    QMap<QString, Ntfs::DocumentState> documents;
#else
    std::unique_ptr<QLockFile> lock;
#endif
    bool writable = false, historyWritable = false, settingsWritable = false;
    QByteArray libraryBytes, historyBytes, settingsBytes;
    struct Preview {
        LibraryMerge::Plan plan;
        QByteArray fingerprint;
    };
    QMap<QString, Preview> previews;
    Impl(LibraryStore *q, QString dir) : q(q), dir(std::move(dir)) {}
    bool fail(QString message) {
        lastError = localizedDataMessage(std::move(message));
        emit q->error(lastError);
        return false;
    }
    QString path(const QString &name) const { return QDir(dir).filePath(name); }
    QByteArray read(const QString &name, qint64 limit = 16 * 1024 * 1024, bool remember = false) {
#ifdef Q_OS_WIN
        DWORD currentError = ERROR_SUCCESS;
        const auto current = directory.openRead(name.toStdWString(), &currentError);
        const auto currentStamp = Ntfs::stamp(current.get());
        require(current ? bool(currentStamp) : Ntfs::absent(currentError),
                "The data file could not be read.");
        if (current && !remember)
            return readNativeFile(current, currentStamp, limit);

        DWORD previousError = ERROR_SUCCESS;
        const auto previous = directory.openRead(previousName(name), &previousError);
        const auto previousStamp = Ntfs::stamp(previous.get());
        if (remember)
            documents.insert(name, Ntfs::DocumentState{currentStamp, previousStamp});
        // Ein momentan gesperrter Vorgänger hat keine bestätigte Identität.
        // Der aktuelle Inhalt bleibt lesbar; die Rotation ersetzt den Vorgänger nicht.
        if (current)
            return readNativeFile(current, currentStamp, limit);
        require(previous ? bool(previousStamp) : Ntfs::absent(previousError),
                "The previous data file could not be read.");
        if (previous)
            return readNativeFile(previous, previousStamp, limit);
        return {};
#else
        Q_UNUSED(remember);
        return readFile(path(name), limit);
#endif
    }
    bool write(const QString &name, const QByteArray &bytes, bool discardPrevious = false) {
#ifdef Q_OS_WIN
        auto &document = documents[name];
        const auto temporary = (".mucke-" + name + '-' + newID() + ".tmp").toStdWString();
        return Ntfs::replaceDocument(directory, name.toStdWString(), previousName(name), temporary,
                                     document, bytes.constData(), size_t(bytes.size()), discardPrevious);
#else
        Q_UNUSED(discardPrevious);
        return saveFile(path(name), bytes);
#endif
    }
    QByteArray fingerprint() const {
        // Jeder Bibliothekswechsel übernimmt den erfolgreich gespeicherten Bytebestand gemeinsam mit dem
        // Modell.
        return QCryptographicHash::hash(libraryBytes, QCryptographicHash::Sha256);
    }
    bool commit(const Library &next) {
        if (!writable)
            return fail(QObject::tr("The library is read-only. Check the file version, permissions and "
                                    "whether another instance is running."));
        try {
            require(read("library.json") == libraryBytes,
                    "The library changed on disk. Reload it before saving.");
            if (!libraryBytes.isNull() && sameLibrary(next, library)) {
                lastError.clear();
                return true;
            }
            validateLibraryRecords(next);
            auto b = bytes(localDocument(next));
            require(b.size() <= 16 * 1024 * 1024, "The library is too large.");
            if (!write("library.json", b))
                return fail(QObject::tr("The library could not be saved."));
            library = next;
            libraryBytes = b;
            lastError.clear();
            return true;
        } catch (const std::exception &e) {
            return fail(QObject::tr("The library could not be saved: %1").arg(QString::fromUtf8(e.what())));
        }
    }
    enum class HistoryWrite { Update, Clear };
    bool writeHistory(const QVector<Track> &next, const QString &addedID = {},
                      HistoryWrite operation = HistoryWrite::Update) {
        if (!historyWritable)
            return fail(QObject::tr("Listening history is read-only."));
        try {
            require(read("history.json", historyByteLimit) == historyBytes,
                    "Listening history changed on disk.");
            require(next.size() <= 2000, "Listening history contains too many records.");
            Json a = Json::array();
            for (const auto &t : next)
                a.push_back(historyJson(t));
            auto b = bytes(a);
            require(b.size() <= historyByteLimit, "Listening history exceeds the 64 MiB limit.");
            require(write("history.json", b, operation == HistoryWrite::Clear),
                    "Listening history could not be saved.");
            history = next;
            historyBytes = b;
            emit q->historyChanged(addedID);
            return true;
        } catch (const std::exception &e) {
            return fail(QString::fromUtf8(e.what()));
        }
    }
    QByteArray recover(const QString &name, bool &canWrite, std::function<void(const QByteArray &)> parse,
                       qint64 byteLimit = 16 * 1024 * 1024) {
#ifdef Q_OS_WIN
        // Wenn die aktuelle Generation beschädigt ist, bleibt sie unter einem
        // eigenen Namen erhalten. Danach kann der Vorgänger geprüft werden.
        for (int generation = 0; generation < 2; ++generation) {
            const auto b = read(name, byteLimit, true);
            if (b.isNull())
                return b;
            try {
                parse(b);
                return b;
            } catch (const std::exception &) {
                const auto backup = name + ".broken-" + QDate::currentDate().toString(Qt::ISODate) + "-" + newID();
                auto &state = documents[name];
                auto &expected = state.current ? state.current : state.previous;
                const auto source = state.current ? name.toStdWString() : previousName(name);
                auto file = directory.openFile(source, GENERIC_READ | DELETE, 0, OPEN_EXISTING);
                require(canWrite && Ntfs::stamp(file.get()) == expected
                            && Ntfs::publish(file.get(), directory, backup.toStdWString()),
                        "Damaged data could not be backed up. The original file remains protected.");
                expected = {};
                fail(QObject::tr("Damaged data was backed up as %1.").arg(backup));
            }
        }
        return {};
#else
        auto b = readFile(path(name), byteLimit);
        if (b.isNull())
            return b;
        try {
            parse(b);
            return b;
        } catch (const std::exception &) {
            const auto backup =
                path(name) + ".broken-" + QDate::currentDate().toString(Qt::ISODate) + "-" + newID();
            require(canWrite && QFile::rename(path(name), backup),
                    "Damaged data could not be backed up. The original file remains protected.");
            fail(QObject::tr("Damaged data was backed up as %1.").arg(QFileInfo(backup).fileName()));
            return {};
        }
#endif
    }
};
LibraryStore::LibraryStore(QString directory, QObject *parent)
    : QObject(parent), d(std::make_unique<Impl>(this, std::move(directory))) {}
LibraryStore::~LibraryStore() = default;
QString LibraryStore::dataDirectory() const { return d->dir; }
QString LibraryStore::lastError() const { return d->lastError; }
QVector<Station> LibraryStore::stations() const { return d->library.stations; }
QVector<Group> LibraryStore::groups() const { return d->library.groups; }
QVector<Track> LibraryStore::history() const { return d->history; }
QVector<Track> LibraryStore::bookmarks() const { return d->library.bookmarks; }
QJsonObject LibraryStore::settings() const { return d->settings; }
Station LibraryStore::station(QString id) const {
    for (const auto &s : d->library.stations)
        if (s.id == id)
            return s;
    return {};
}
bool LibraryStore::load() {
    d->previews.clear();
    d->lastError.clear();
    d->libraryBytes = {};
    d->writable = d->historyWritable = d->settingsWritable = false;
#ifdef Q_OS_WIN
    if (!d->directory) {
        d->directory = Ntfs::Directory::open(QFileInfo(d->dir).absoluteFilePath().toStdWString(), true);
        if (!d->directory)
            return d->fail(germanOrEnglish("Der Datenordner muss auf einem sicheren lokalen NTFS-Laufwerk liegen.",
                                          "The data directory must be on a safe local NTFS volume."));
        d->dir = QDir::fromNativeSeparators(QString::fromStdWString(d->directory.path()));
    }
    if (!d->lock)
        d->lock = d->directory.openFile(L".mucke-library.lock", GENERIC_READ, 0, OPEN_ALWAYS);
    const bool locked = bool(d->lock);
#else
    if (!QDir().mkpath(d->dir))
        return d->fail(tr("The data directory could not be created."));
    if (!d->lock)
        d->lock = std::make_unique<QLockFile>(d->path(".library.lock"));
    d->lock->setStaleLockTime(30000);
    const bool locked = d->lock->isLocked() || d->lock->tryLock(0);
#endif
    d->writable = d->historyWritable = d->settingsWritable = locked;
    bool ok = true;
    try {
        d->libraryBytes = d->recover("library.json", d->writable, [&](const QByteArray &b) {
            const auto doc = Json::parse(b.constData(), b.constData() + b.size());
            require(doc.is_object());
            // Eine fremde oder neuere Generation ist kein beschädigtes Dokument.
            // Auch beim Rückgriff auf den Vorgänger weder archivieren noch ersetzen.
            if ((doc.contains("formatVersion") &&
                 (!doc["formatVersion"].is_number_integer() || doc["formatVersion"] != 1 ||
                  !doc.contains("format"))) ||
                (doc.contains("format") && doc["format"] != localLibraryFormat)) {
                d->writable = false;
                ok = d->fail(tr("This library uses an unsupported version and remains unchanged."));
                return;
            }
            require(doc.contains("formatVersion") && doc.contains("groups") && doc.contains("bookmarks"));
            d->library = parseLibrary(doc);
        });
        if (d->libraryBytes.isNull() && d->writable) {
            d->library = {};
            QFile seed(":/Resources/seed-stations.example.json");
            if (seed.open(QIODevice::ReadOnly)) {
                const auto b = seed.readAll();
                const auto j = Json::parse(b.constData(), b.constData() + b.size());
                d->library = parseLibrary(j, true);
            }
            if (!d->commit(d->library))
                ok = false;
        }
    } catch (const std::exception &e) {
        d->writable = false;
        ok = d->fail(tr("The library could not be loaded: %1").arg(QString::fromUtf8(e.what())));
    }
    try {
        d->history.clear();
        d->historyBytes = d->recover(
            "history.json", d->historyWritable,
            [&](const QByteArray &b) {
                const auto a = Json::parse(b.constData(), b.constData() + b.size());
                require(a.is_array());
                QVector<Track> loaded;
                for (const auto &v : a)
                    loaded.append(parseHistory(v));
                while (loaded.size() > 2000)
                    loaded.removeFirst();
                d->history = std::move(loaded);
            },
            historyByteLimit);
    } catch (const std::exception &e) {
        d->historyWritable = false;
        ok = d->fail(tr("Listening history could not be loaded: %1").arg(QString::fromUtf8(e.what())));
    }
    try {
        d->settings = LibrarySettings::defaults();
        d->settingsBytes = d->recover("settings.json", d->settingsWritable, [&](const QByteArray &b) {
            d->settings = LibrarySettings::decode(b);
#ifdef Q_OS_WIN
            // Die verlorene neuere Generation könnte die Freigabe widerrufen haben.
            if (!d->documents.value("settings.json").current)
                d->settings["recordingEnabled"] = false;
#endif
        });
    } catch (const std::exception &e) {
        d->settingsWritable = false;
        ok = d->fail(tr("Settings could not be loaded: %1").arg(QString::fromUtf8(e.what())));
    }
    if (d->historyBytes.isNull())
        d->history.clear();
    if (locked && d->historyWritable && !d->history.isEmpty()) {
        auto next = d->history;
        if (!next.last().endedAt.isValid())
            next.last().endedAt = qMax(next.last().receivedAt, QDateTime::currentDateTimeUtc());
        next.erase(std::remove_if(next.begin(), next.end(),
                                  [](const Track &t) {
                                      return t.endedAt.isValid() && t.receivedAt.msecsTo(t.endedAt) < 20000;
                                  }),
                   next.end());
        if (bytes([&] {
                Json a = Json::array();
                for (const auto &t : next)
                    a.push_back(historyJson(t));
                return a;
            }()) != d->historyBytes &&
            !d->writeHistory(next))
            ok = false;
    }
    if (!locked)
        ok = d->fail(tr("Another instance is using this library. Changes are disabled."));
    emit libraryChanged();
    emit bookmarksChanged();
    emit historyChanged();
    emit settingsChanged();
    return ok;
}
bool LibraryStore::saveStation(Station s) {
    try {
        if (s.id.isEmpty())
            s.id = newID();
        s = parseStation(stationJson(s));
        auto next = d->library;
        int i = byID(next.stations, s.id);
        if (i < 0)
            next.stations.append(s);
        else
            next.stations[i] = s;
        if (!d->commit(next))
            return false;
        emit libraryChanged();
        return true;
    } catch (const std::exception &e) {
        return d->fail(QString::fromUtf8(e.what()));
    }
}
bool LibraryStore::removeStation(QString id) {
    auto next = d->library;
    int i = byID(next.stations, id);
    if (i < 0)
        return false;
    next.stations.removeAt(i);
    for (auto &g : next.groups)
        g.stationIDs.removeAll(id);
    if (!d->commit(next))
        return false;
    emit libraryChanged();
    return true;
}
bool LibraryStore::setStationOrder(QStringList ids) {
    if (ids.size() != d->library.stations.size() ||
        QSet<QString>(ids.begin(), ids.end()).size() != ids.size())
        return d->fail(tr("The station order is invalid."));
    auto next = d->library;
    next.stations.clear();
    for (const auto &id : ids) {
        int i = byID(d->library.stations, id);
        if (i < 0)
            return d->fail(tr("The station order is invalid."));
        next.stations.append(d->library.stations[i]);
    }
    if (!d->commit(next))
        return false;
    emit libraryChanged();
    return true;
}
bool LibraryStore::saveGroup(Group g) {
    try {
        if (g.id.isEmpty())
            g.id = newID();
        g = parseGroup(groupJson(g));
        auto next = d->library;
        int i = byID(next.groups, g.id);
        if (i < 0)
            next.groups.append(g);
        else
            next.groups[i] = g;
        if (!d->commit(next))
            return false;
        emit libraryChanged();
        return true;
    } catch (const std::exception &e) {
        return d->fail(QString::fromUtf8(e.what()));
    }
}
bool LibraryStore::removeGroup(QString id) {
    auto next = d->library;
    int i = byID(next.groups, id);
    if (i < 0)
        return false;
    next.groups.removeAt(i);
    if (!d->commit(next))
        return false;
    emit libraryChanged();
    return true;
}
bool LibraryStore::saveSettings(QJsonObject patch) {
    if (!d->settingsWritable)
        return d->fail(tr("Settings are read-only."));
    try {
        require(d->read("settings.json") == d->settingsBytes, "Settings changed on disk.");
        const auto next = LibrarySettings::applyPatch(d->settings, std::move(patch));
        const auto b = LibrarySettings::encode(next);
        require(d->write("settings.json", b), "Settings could not be saved.");
        d->settings = next;
        d->settingsBytes = b;
        emit settingsChanged();
        return true;
    } catch (const std::exception &e) {
        return d->fail(QString::fromUtf8(e.what()));
    }
}
bool LibraryStore::bookmark(Track t) {
    try {
        require(!t.placeholder && !t.raw.trimmed().isEmpty(), "This entry contains no song title.");
        if (t.id.isEmpty())
            t.id = newID();
        if (!t.receivedAt.isValid())
            t.receivedAt = QDateTime::currentDateTimeUtc();
        if (!t.heardAt.isValid())
            t.heardAt = t.receivedAt;
        if (!t.savedAt.isValid())
            t.savedAt = QDateTime::currentDateTimeUtc();
        t = parseBookmark(bookmarkJson(t));
        for (const auto &existing : d->library.bookmarks)
            if (bookmarkIdentity(existing) == bookmarkIdentity(t))
                return true;
        auto next = d->library;
        if (byID(next.bookmarks, t.id) >= 0)
            t.id = newID();
        next.bookmarks.append(t);
        if (!d->commit(next))
            return false;
        emit bookmarksChanged();
        return true;
    } catch (const std::exception &e) {
        return d->fail(QString::fromUtf8(e.what()));
    }
}
bool LibraryStore::removeBookmark(QString id) {
    auto next = d->library;
    int i = byID(next.bookmarks, id);
    if (i < 0)
        return false;
    next.bookmarks.removeAt(i);
    if (!d->commit(next))
        return false;
    emit bookmarksChanged();
    return true;
}
bool LibraryStore::canClearHistory() const {
#ifdef Q_OS_WIN
    if (d->documents.value("history.json").previous)
        return true;
#endif
    return !d->history.isEmpty();
}
bool LibraryStore::clearHistory() { return d->writeHistory({}, {}, Impl::HistoryWrite::Clear); }
void LibraryStore::receiveTrack(Track t) {
    if (t.raw.trimmed().isEmpty() && !t.placeholder)
        return;
    if (!t.receivedAt.isValid())
        t.receivedAt = QDateTime::currentDateTimeUtc();
    auto next = d->history;
    if (!next.isEmpty()) {
        auto &last = next.last();
        if (!last.endedAt.isValid() && last.station == t.station && last.raw == t.raw &&
            last.sessionID == t.sessionID)
            return;
        if (!last.endedAt.isValid())
            last.endedAt = qMax(last.receivedAt, t.receivedAt);
        if (last.receivedAt.msecsTo(last.endedAt) < 5000)
            next.removeLast();
    }
    if (t.id.isEmpty())
        t.id = newID();
    if (!t.heardAt.isValid())
        t.heardAt = t.receivedAt;
    next.append(t);
    while (next.size() > 2000)
        next.removeFirst();
    d->writeHistory(next, t.id);
}
void LibraryStore::endReception(QDateTime at) {
    if (d->history.isEmpty() || d->history.last().endedAt.isValid())
        return;
    auto next = d->history;
    auto &t = next.last();
    t.endedAt = qMax(t.receivedAt, at.isValid() ? at : QDateTime::currentDateTimeUtc());
    if (t.receivedAt.msecsTo(t.endedAt) < 5000)
        next.removeLast();
    d->writeHistory(next);
}
QJsonObject LibraryStore::previewImport(QString path) {
    if (!d->writable) {
        d->fail(tr("The library is read-only."));
        return {};
    }
    try {
        require(d->read("library.json") == d->libraryBytes,
                "The library changed on disk. Reload it before importing.");
        d->previews.clear();
        auto draft = LibraryMerge::prepare(d->library, decodeExchange(readFile(path, 8 * 1024 * 1024)));
        const auto token = newID();
        d->previews.insert(token, Impl::Preview{std::move(draft.plan), d->fingerprint()});
        draft.presentation["token"] = token;
        return draft.presentation;
    } catch (const std::exception &e) {
        d->fail(tr("The import could not be previewed: %1").arg(QString::fromUtf8(e.what())));
        return {};
    }
}
void LibraryStore::discardImport(QJsonObject preview) {
    d->previews.remove(preview.value("token").toString());
}
bool LibraryStore::applyImport(QJsonObject preview, QJsonObject choices) {
    const auto token = preview.value("token").toString();
    if (!d->previews.contains(token))
        return d->fail(tr("The import preview has expired. Open a new preview."));
    try {
        const auto planIterator = d->previews.constFind(token);
        const auto &draft = planIterator.value();
        require(draft.fingerprint == d->fingerprint() && d->read("library.json") == d->libraryBytes,
                "The library changed after preview. Open a new preview.");
        if (!d->commit(LibraryMerge::apply(d->library, draft.plan, choices)))
            return false;
        d->previews.clear();
        emit libraryChanged();
        emit bookmarksChanged();
        return true;
    } catch (const std::exception &e) {
        return d->fail(tr("The import could not be saved: %1").arg(QString::fromUtf8(e.what())));
    }
}
namespace {
#ifdef Q_OS_WIN
bool protectedDestination(const Ntfs::Directory &target, const QStringList &directories) {
    const auto canonical = QDir::fromNativeSeparators(QString::fromStdWString(target.path()));
    for (const auto &directory : directories) {
        const QFileInfo info(directory);
        const auto guarded = Ntfs::Directory::open(info.absoluteFilePath().toStdWString());
        auto root = guarded ? QString::fromStdWString(guarded.path()) : info.canonicalFilePath();
        if (root.isEmpty())
            root = QDir::cleanPath(info.absoluteFilePath());
        root = QDir::fromNativeSeparators(root);
        if (canonical.compare(root, Qt::CaseInsensitive) == 0
            || canonical.startsWith(root.endsWith('/') ? root : root + '/', Qt::CaseInsensitive))
            return true;
    }
    return false;
}

bool saveExport(const QString &path, const QByteArray &bytes, const QStringList &protectedRoots) {
    const QFileInfo destination(path);
    const auto parent = Ntfs::Directory::open(destination.absolutePath().toStdWString());
    require(bool(parent), germanOrEnglish("Der Exportordner muss auf einem sicheren lokalen NTFS-Laufwerk liegen.",
                                          "The export directory must be on a safe local NTFS volume.").toUtf8().constData());
    require(!protectedDestination(parent, protectedRoots),
            "Choose an export destination outside the application data and recording directories.");
    const auto name = destination.fileName().toStdWString();
    if (!Ntfs::validName(name))
        return false;
    const auto temporary = (".mucke-export-" + newID() + ".tmp").toStdWString();
    auto file = parent.openFile(temporary, GENERIC_WRITE | DELETE, 0, CREATE_NEW);
    if (!file)
        return false;
    const bool success = Ntfs::writeAll(file.get(), bytes.constData(), size_t(bytes.size()))
        && FlushFileBuffers(file.get()) && Ntfs::publish(file.get(), parent, name);
    if (!success)
        Ntfs::remove(file.get());
    return success;
}
#else
bool protectedDestination(const QString &path, const QStringList &directories) {
    const QFileInfo target(path);
    QString canonical = target.canonicalFilePath();
    if (canonical.isEmpty())
        canonical = QDir(target.absolutePath()).canonicalPath() + "/" + target.fileName();
    if (target.isSymLink() || (target.exists() && !target.isFile()))
        return true;
    struct stat targetStat{};
    const bool exists = ::stat(QFile::encodeName(path).constData(), &targetStat) == 0;
    for (const auto &directory : directories) {
        QString root = QFileInfo(directory).canonicalFilePath();
        if (root.isEmpty())
            root = QDir::cleanPath(QFileInfo(directory).absoluteFilePath());
        if (canonical == root || canonical.startsWith(root + "/"))
            return true;
        if (!exists)
            continue;
        // Auch ein außerhalb liegender Hardlink darf keine Nutzerdaten ersetzen.
        QDirIterator files(directory, QDir::Files | QDir::Hidden | QDir::NoSymLinks,
                           QDirIterator::Subdirectories);
        while (files.hasNext()) {
            struct stat sourceStat{};
            const auto source = files.next();
            if (::stat(QFile::encodeName(source).constData(), &sourceStat) == 0 &&
                sourceStat.st_dev == targetStat.st_dev && sourceStat.st_ino == targetStat.st_ino)
                return true;
        }
    }
    return false;
}
bool saveExport(const QString &path, const QByteArray &bytes, const QStringList &) {
    return saveFile(path, bytes);
}
#endif
QString recordingDirectory(const QJsonObject &settings) {
    const auto configured = settings.value("recordingsDirectory").toString();
    if (!configured.isEmpty())
        return configured;
    auto music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (music.isEmpty())
        music = QDir::homePath() + "/Music";
    return music + "/MuckeBaby/Aufnahmen";
}
} // namespace
bool LibraryStore::exportLibrary(QString path) {
    try {
        const QStringList protectedRoots{d->dir, recordingDirectory(d->settings)};
#ifndef Q_OS_WIN
        require(!protectedDestination(path, protectedRoots),
                "Choose an export destination outside the application data and recording directories.");
#endif
        auto j = arrays(d->library);
        parseLibrary(j);
        j["format"] = "mucke-baby-library";
        j["formatVersion"] = version(d->library);
        j["exportedAt"] = timestamp(QDateTime::currentDateTimeUtc());
        auto b = bytes(j);
        require(b.size() <= 8 * 1024 * 1024, "The exchange file exceeds 8 MiB.");
        require(saveExport(path, b, protectedRoots), "The export could not be saved.");
        return true;
    } catch (const std::exception &e) {
        return d->fail(QString::fromUtf8(e.what()));
    }
}
bool LibraryStore::exportBookmarks(QString path, bool csv, const QStringList *selection) {
    try {
        const QStringList protectedRoots{d->dir, recordingDirectory(d->settings)};
#ifndef Q_OS_WIN
        require(!protectedDestination(path, protectedRoots),
                "Choose an export destination outside the application data and recording directories.");
#endif
        const auto &bookmarks = d->library.bookmarks;
        QVector<qsizetype> indices;
        if (selection) {
            QHash<QString, qsizetype> indexByID;
            for (qsizetype i = 0; i < bookmarks.size(); ++i) indexByID.insert(bookmarks.at(i).id, i);
            QSet<QString> seen;
            for (const auto &id : *selection) {
                if (indexByID.contains(id) && !seen.contains(id)) {
                    seen.insert(id);
                    indices.append(indexByID.value(id));
                }
            }
        } else {
            for (qsizetype i = 0; i < bookmarks.size(); ++i) indices.append(i);
        }
        QString text;
        bool recognition = false, listening = false;
        for (const auto index : indices) {
            const auto &t = bookmarks.at(index);
            if (!t.recognition.is_null()) {
                recognition = true;
                if (t.recognition.contains("listening") && !t.recognition["listening"].is_null())
                    listening = true;
            }
        }
        auto quote = [](QString s) {
            const auto trimmed = s.trimmed();
            if (!trimmed.isEmpty() && QString("=+-@").contains(trimmed.front()))
                s.prepend('\'');
            s.replace('"', "\"\"");
            return '"' + s + '"';
        };
        if (csv)
            text = "artist,title,original,station,heard_at,saved_at" +
                   QString(recognition
                               ? ",source,recognized_at,station_id,original_icy,shazam_id,apple_music_url"
                               : "") +
                   QString(listening ? ",output_id,output_revision,buffer_position,audio_received_at" : "") +
                   "\r\n";
        for (const auto index : indices) {
            const auto &t = bookmarks.at(index);
            QStringList fields;
            if (csv)
                fields = {t.artist,
                          t.title.isEmpty() ? t.raw : t.title,
                          t.raw,
                          t.station,
                          t.heardAt.toUTC().toString(Qt::ISODate),
                          t.savedAt.toUTC().toString(Qt::ISODate)};
            else
                fields = {t.raw, t.station, t.heardAt.toUTC().toString(Qt::ISODate),
                          t.savedAt.toUTC().toString(Qt::ISODate)};
            if (recognition) {
                QStringList extra;
                const auto &r = t.recognition;
                for (const auto *key :
                     {"source", "recognizedAt", "stationID", "originalICY", "shazamID", "appleMusicURL"})
                    extra.append(r.is_object() ? optionalString(r, key) : QString());
                if (csv)
                    fields += extra;
                else if (!r.is_null()) {
                    fields.prepend(t.artist + " – " + t.title);
                    for (int i = 0; i < extra.size(); ++i)
                        fields.append(QStringList{"source", "recognized_at", "station_id", "original_icy",
                                                  "shazam_id", "apple_music_url"}[i] +
                                      ": " + extra[i]);
                }
            }
            if (listening) {
                QStringList extra;
                const auto &r = t.recognition;
                const Json l = r.is_object() && r.contains("listening") ? r["listening"] : Json();
                extra.append(l.is_object() ? optionalString(l, "outputID") : QString());
                extra.append(l.is_object() ? QString::fromStdString(l["revision"].dump()) : QString());
                extra.append(l.is_object() && l.contains("position") && !l["position"].is_null()
                                 ? QString::fromStdString(l["position"].dump())
                                 : QString());
                extra.append(l.is_object() ? optionalString(l, "receivedAt") : QString());
                if (csv)
                    fields += extra;
                else if (l.is_object()) {
                    for (int i = 0; i < extra.size(); ++i)
                        fields.append(QStringList{"output_id", "output_revision", "buffer_position",
                                                  "audio_received_at"}[i] +
                                      ": " + extra[i]);
                }
            }
            if (csv) {
                for (auto &f : fields)
                    f = quote(f);
                text += fields.join(',') + "\r\n";
            } else
                text += fields.join('\n') + "\n\n";
        }
        require(saveExport(path, text.toUtf8(), protectedRoots), "The bookmark export could not be saved.");
        return true;
    } catch (const std::exception &e) {
        return d->fail(QString::fromUtf8(e.what()));
    }
}
} // namespace Mucke
