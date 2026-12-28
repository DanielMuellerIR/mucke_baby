#include "recorder.h"
#include "../i18n.h"
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QMap>
#include <cmath>
#include <algorithm>
#include <utility>
#include <QUuid>
#ifdef Q_OS_WIN
#include "../../../windows/storage/ntfsdocument.h"
#include <QHash>
#include <QRegularExpression>
#else
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/statvfs.h>
#include <cerrno>
#endif
namespace Mucke::MediaPrivate {
static QString identifier() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
static QDateTime date(const QJsonValue &value) { return QDateTime::fromString(value.toString(), Qt::ISODateWithMs); }
static bool plainName(const QString &file) { return !file.isEmpty() && !file.startsWith('.') && !file.contains('/') && !file.contains('\\') && !file.contains(QChar(0)); }
// 0 bedeutet unvollständig, -1 ungültig, 1 vollständige initiale Codec-Header.
static int completeHeader(const QByteArray &bytes, const QString &extension) {
    if (extension == "flac") {
        qsizetype offset = 4;
        while (offset + 4 <= bytes.size()) {
            const auto *p = reinterpret_cast<const unsigned char *>(bytes.constData() + offset);
            const qsizetype size = (p[1] << 16) | (p[2] << 8) | p[3];
            if (offset == 4 && ((p[0] & 0x7f) != 0 || size != 34)) return -1;
            if (offset + 4 + size > bytes.size()) return 0;
            offset += 4 + size;
            if (p[0] & 0x80) return 1;
        }
        return 0;
    }
    if (extension != "ogg") return 1;
    qsizetype offset = 0; int packets = 0, required = 0; QByteArray packet;
    while (offset + 27 <= bytes.size()) {
        if (bytes.mid(offset, 4) != "OggS" || bytes[offset + 4] != 0) return -1;
        const auto *p = reinterpret_cast<const unsigned char *>(bytes.constData() + offset);
        const int segments = p[26];
        if (offset + 27 + segments > bytes.size()) return 0;
        qsizetype payload = offset + 27 + segments, end = payload;
        for (int i = 0; i < segments; ++i) end += p[27 + i];
        if (end > bytes.size()) return 0;
        for (int i = 0; i < segments; ++i) {
            const int length = p[27 + i]; packet.append(bytes.constData() + payload, length); payload += length;
            if (packet.size() > 256 * 1024) return -1;
            if (length < 255) {
                if (packets == 0) {
                    if (packet.startsWith("OpusHead") && packet.size() >= 19) required = 2;
                    else if (packet.startsWith(QByteArray("\x01vorbis", 7)) && packet.size() >= 30) required = 3;
                    else return -1;
                } else if ((required == 2 && packets == 1 && !packet.startsWith("OpusTags"))
                    || (required == 3 && packets == 1 && !packet.startsWith(QByteArray("\x03vorbis", 7)))
                    || (required == 3 && packets == 2 && !packet.startsWith(QByteArray("\x05vorbis", 7)))) return -1;
                ++packets; packet.clear(); if (packets >= required) return 1;
            }
        }
        offset = end;
    }
    return 0;
}
struct Recorder::IndexContents {
    QVector<Recording> recordings;
    QVector<RecordingBoundary> boundaries;
#ifdef Q_OS_WIN
    bool audioUnavailable = false;
    QHash<QString, QString> identities;
#endif
};

#ifdef Q_OS_WIN
struct Recorder::Storage {
    Ntfs::Directory directory;
    Ntfs::Handle lock, file;
    Ntfs::DocumentState index;
    QHash<QString, QString> identities;
};

static const auto indexName = L"index.json";
static const auto previousIndexName = L".mucke-index.previous.json";
static constexpr auto indexFormat = "mucke-baby-windows-recording-index";

static QString fileIdentity(const Ntfs::FileStamp &stamp) {
    if (!stamp)
        return {};
    const auto *id = reinterpret_cast<const char *>(stamp.id.FileId.Identifier);
    return QString::number(qulonglong(stamp.id.VolumeSerialNumber), 16) + ':'
        + QString::fromLatin1(QByteArray(id, sizeof(stamp.id.FileId.Identifier)).toHex());
}

static QByteArray readIndex(HANDLE file, const Ntfs::FileStamp &revision) {
    if (!revision || revision.size > 32 * 1024 * 1024)
        return {};
    QByteArray bytes(qsizetype(revision.size), Qt::Uninitialized);
    if (!Ntfs::readAll(file, bytes.data(), size_t(bytes.size())))
        return {};
    return bytes;
}
#endif

Recorder::Recorder(QString directory, std::function<QDateTime()> clock)
    : root(QDir(directory).absolutePath()), clock(std::move(clock)) {}
bool Recorder::hasOpenFile() const {
#ifdef Q_OS_WIN
    return storage && bool(storage->file);
#else
    return fileFD >= 0;
#endif
}
bool Recorder::storageReady() const {
#ifdef Q_OS_WIN
    return storage && bool(storage->lock);
#else
    return rootFD >= 0;
#endif
}
QDateTime Recorder::now() const { return clock ? clock() : QDateTime::currentDateTimeUtc(); }
void Recorder::initialize() {
#ifdef Q_OS_WIN
    if (storageReady()) {
        if (!retryIndex) return;
    } else {
        storage = std::make_unique<Storage>();
        storage->directory = Ntfs::Directory::open(root.toStdWString(), true);
        if (!storage->directory) {
            message = germanOrEnglish("Für Aufnahmen ist ein sicherer lokaler NTFS-Musikordner erforderlich",
                                      "Recording requires a safe local NTFS music directory");
            return;
        }
        root = QDir::fromNativeSeparators(QString::fromStdWString(storage->directory.path()));
        DWORD error = ERROR_SUCCESS;
        storage->lock = storage->directory.openFile(L".mucke-recording.lock", GENERIC_READ, 0, OPEN_ALWAYS, &error);
        if (!storage->lock) {
            message = error == ERROR_SHARING_VIOLATION
                ? germanOrEnglish("Aufnahmeordner wird bereits von einer anderen Instanz verwendet", "Recording directory is in use by another instance")
                : germanOrEnglish("Aufnahmeordner kann nicht geschützt werden", "Cannot protect recording directory");
            return;
        }
    }
#else
    if (storageReady()) return;
    if (!QDir().mkpath(root) || QFileInfo(root).isSymLink()) { message = germanOrEnglish("Aufnahmeordner nicht verfügbar", "Recording directory unavailable"); return; }
    rootFD = ::open(QFile::encodeName(root).constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (rootFD >= 0 && ::flock(rootFD, LOCK_EX | LOCK_NB) != 0) {
        ::close(rootFD); rootFD = -1;
        message = germanOrEnglish("Aufnahmeordner wird bereits von einer anderen Instanz verwendet", "Recording directory is in use by another instance");
        return;
    }
#endif
    message.clear();
    indexReady = storageReady() && load();
    if (!indexReady) message = germanOrEnglish("Aufnahmeindex nicht verfügbar; vorhandene Audiodateien bleiben erhalten", "Recording index unavailable; existing audio was preserved");
}
Recorder::~Recorder() {
    finish();
#ifndef Q_OS_WIN
    if (rootFD >= 0) ::close(rootFD);
#endif
}
bool Recorder::load() {
#ifdef Q_OS_WIN
    retryIndex = false;
    struct Generation {
        Ntfs::FileStamp stamp;
        bool missing = false, temporarilyUnavailable = false;
        std::optional<IndexContents> contents;
    };
    const auto read = [this](std::wstring_view name) {
        Generation result;
        DWORD error = ERROR_SUCCESS;
        const auto file = storage->directory.openRead(name, &error);
        result.missing = !file && Ntfs::absent(error);
        result.stamp = Ntfs::stamp(file.get());
        IndexContents decoded;
        if (result.stamp && decodeIndex(readIndex(file.get(), result.stamp), decoded))
            result.contents = std::move(decoded);
        result.temporarilyUnavailable = error == ERROR_SHARING_VIOLATION
            || (result.contents && result.contents->audioUnavailable);
        return result;
    };
    auto current = read(indexName);
    auto previous = read(previousIndexName);
    // Geprüfte Einträge bleiben auch bei einer vorübergehenden Dateisperre
    // lesbar. Keine Rotation, bis beide Generationen wieder prüfbar sind.
    retryIndex = current.temporarilyUnavailable || previous.temporarilyUnavailable;
    auto &chosen = current.contents ? current.contents : previous.contents;
    entries = chosen ? std::move(chosen->recordings) : QVector<Recording>{};
    boundaries = chosen ? std::move(chosen->boundaries) : QVector<RecordingBoundary>{};
    storage->identities = chosen ? std::move(chosen->identities) : decltype(storage->identities){};
    if (!chosen)
        return current.missing && previous.missing;
    if (retryIndex)
        return false;
    storage->index = {current.contents ? current.stamp : Ntfs::FileStamp{},
                      previous.contents ? previous.stamp : Ntfs::FileStamp{}};

    // Gültige Metadaten bleiben auch lesbar, wenn ein belegter Indexname
    // sich nicht sicher freimachen lässt. Speichern und Löschen bleiben dann gesperrt.
    bool archived = false;
    const auto preserve = [&](const Generation &generation, std::wstring_view name, const QString &prefix) {
        if (generation.missing || generation.contents)
            return true;
        if (!generation.stamp)
            return false;
        const auto held = storage->directory.openFile(name, GENERIC_READ | DELETE, 0, OPEN_EXISTING);
        if (!(Ntfs::stamp(held.get()) == generation.stamp))
            return false;
        const auto archive = (prefix + ".broken-" + identifier() + ".json").toStdWString();
        if (!Ntfs::publish(held.get(), storage->directory, archive))
            return false;
        archived = true;
        return true;
    };
    const bool ready = preserve(current, indexName, "index.current")
        && preserve(previous, previousIndexName, "index.previous");
    if (ready && archived)
        message = germanOrEnglish("Aufnahmeindex wiederhergestellt; beschädigte Indexdatei wurde gesichert",
                                  "Recording index recovered; damaged index file was preserved");
    return ready;
#else
    int fd = ::openat(rootFD, "index.json", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT;
    struct stat info{};
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size > 32 * 1024 * 1024) { ::close(fd); return false; }
    QByteArray contents(info.st_size, '\0');
    qint64 offset = 0;
    while (offset < contents.size()) { const ssize_t count = ::read(fd, contents.data() + offset, size_t(contents.size() - offset)); if (count <= 0) { ::close(fd); return false; } offset += count; }
    ::close(fd);
    IndexContents decoded;
    if (!decodeIndex(contents, decoded))
        return false;
    entries = std::move(decoded.recordings);
    boundaries = std::move(decoded.boundaries);
    return true;
#endif
}

bool Recorder::decodeIndex(const QByteArray &contents, IndexContents &decoded) const {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(contents, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() || document.object().value("version").toInt() != 1 || !document.object().value("recordings").isArray()) return false;
#ifdef Q_OS_WIN
    if (document.object().value("format") != indexFormat || !document.object().value("currentBoundaries").isArray())
        return false;
#endif
    const QJsonArray array = document.object().value("recordings").toArray();
    const auto savedBoundaries = document.object().value("currentBoundaries").toArray();
    if (array.size() > 8192) return false;
#ifdef Q_OS_WIN
    static const QRegularExpression identityPattern(QStringLiteral("^[0-9a-f]{1,16}:[0-9a-f]{32}$"));
    if (savedBoundaries.size() > 4096)
        return false;
#endif
    QSet<QString> seenIDs, seenFiles;
    for (const QJsonValue &value : array) {
        const QJsonObject object = value.toObject();
        Recording r;
        r.id = object.value("id").toString(); r.file = object.value("file").toString(); r.station = object.value("station").toString();
        r.sessionID = object.value("sessionID").toString(); r.ext = object.value("ext").toString();
        r.start = date(object.value("start")); r.end = date(object.value("end")); r.receivedEnd = date(object.value("receivedEnd"));
        const bool valid = !r.id.isEmpty() && plainName(r.file) && r.start.isValid() && !seenIDs.contains(r.id)
            && QStringList{"mp3", "aac", "ogg", "flac"}.contains(r.ext) && r.file.endsWith("." + r.ext);
#ifdef Q_OS_WIN
        const auto key = r.file.toCaseFolded();
        const auto storedIdentity = object.value("fileIdentity").toString();
        if (!valid || !Ntfs::validName(r.file.toStdWString()) || seenFiles.contains(key)
            || !identityPattern.match(storedIdentity).hasMatch())
            return false;
        seenIDs.insert(r.id);
        seenFiles.insert(key);
        DWORD openError = ERROR_SUCCESS;
        const auto file = storage->directory.openRead(r.file.toStdWString(), &openError);
        if (!file && Ntfs::absent(openError)) continue;
        const auto info = Ntfs::stamp(file.get());
        if (!info) {
            if (openError != ERROR_SHARING_VIOLATION)
                return false;
            decoded.audioUnavailable = true;
            continue;
        }
        if (fileIdentity(info) != storedIdentity)
            continue;
        decoded.identities.insert(r.id, storedIdentity);
        r.bytes = info.size;
        const QDateTime modified = QDateTime::fromMSecsSinceEpoch((info.modified - 116444736000000000LL) / 10000, Qt::UTC);
#else
        if (!valid || seenFiles.contains(r.file))
            continue;
        struct stat fileInfo{};
        if (::fstatat(rootFD, QFile::encodeName(r.file).constData(), &fileInfo, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(fileInfo.st_mode)) continue;
        seenIDs.insert(r.id);
        seenFiles.insert(r.file);
        r.bytes = fileInfo.st_size;
        const QDateTime modified = QDateTime::fromSecsSinceEpoch(fileInfo.st_mtime, Qt::UTC);
#endif
        // Recovery übernimmt die vorhandene Länge, ohne Audiodateien zu kürzen.
        if (!r.end.isValid()) {
            if (!r.receivedEnd.isValid() || modified > r.receivedEnd) r.receivedEnd = modified;
            r.end = r.receivedEnd >= r.start ? r.receivedEnd : r.start;
        }
        r.active = false;
        decoded.recordings.append(r);
    }
    QMap<QString, qint64> sizes;
    for (const auto &r : std::as_const(decoded.recordings)) sizes.insert(r.id, r.bytes);
    QSet<QString> firstBoundary;
    for (qsizetype i = std::max<qsizetype>(0, savedBoundaries.size() - 4096); i < savedBoundaries.size(); ++i) {
        const auto object = savedBoundaries[i].toObject(); RecordingBoundary b;
        b.recordingID = object.value("recordingID").toString();
        const double offset = object.value("byteOffset").toDouble(object.value("bytes").toDouble(-1));
        const bool valid = std::isfinite(offset) && offset >= 0 && std::floor(offset) == offset;
#ifdef Q_OS_WIN
        if (!valid || !seenIDs.contains(b.recordingID))
            return false;
#endif
        if (!valid || !sizes.contains(b.recordingID) || offset > double(sizes.value(b.recordingID)))
            continue;
        b.trackID = object.value("trackID").toString(); b.raw = object.value("raw").toString(object.value("title").toString()).left(4096);
        b.byteOffset = qint64(offset); b.receivedAt = date(object.value("receivedAt")); b.captureStart = object.value("captureStart").toBool(false);
        b.partialStart = object.contains("partialStart") ? object.value("partialStart").toBool() : !firstBoundary.contains(b.recordingID);
        firstBoundary.insert(b.recordingID); decoded.boundaries.append(b);
    }
    return true;
}
bool Recorder::persist() {
    if (!storageReady()) return false;
    QJsonArray array;
    for (const Recording &r : entries) {
        QJsonObject entry{{"id", r.id}, {"file", r.file}, {"station", r.station}, {"sessionID", r.sessionID}, {"ext", r.ext}, {"start", r.start.toString(Qt::ISODateWithMs)}, {"end", r.end.toString(Qt::ISODateWithMs)}, {"receivedEnd", r.receivedEnd.toString(Qt::ISODateWithMs)}, {"bytes", double(r.bytes)}, {"active", r.active}};
#ifdef Q_OS_WIN
        entry.insert("fileIdentity", storage->identities.value(r.id));
#endif
        array.append(entry);
    }
    QJsonArray markers;
    for (const auto &b : std::as_const(boundaries)) markers.append(QJsonObject{{"recordingID", b.recordingID}, {"trackID", b.trackID}, {"title", b.raw}, {"bytes", double(b.byteOffset)}, {"receivedAt", b.receivedAt.toString(Qt::ISODateWithMs)}, {"captureStart", b.captureStart}, {"partialStart", b.partialStart}});
    QJsonObject index{{"version", 1}, {"recordings", array}, {"currentBoundaries", markers}};
#ifdef Q_OS_WIN
    index.insert("format", indexFormat);
#endif
    const QByteArray bytes = QJsonDocument(index).toJson(QJsonDocument::Compact);
    if (bytes.size() > 32 * 1024 * 1024) return false;
#ifdef Q_OS_WIN
    const auto temporary = (".mucke-index-" + identifier() + ".tmp").toStdWString();
    return Ntfs::replaceDocument(storage->directory, indexName, previousIndexName, temporary,
                                 storage->index, bytes.constData(), size_t(bytes.size()));
#else
    const QByteArray temporary = QFile::encodeName("index-" + identifier() + ".tmp");
    const int fd = ::openat(rootFD, temporary.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    qint64 offset = 0;
    while (offset < bytes.size()) { const ssize_t count = ::write(fd, bytes.constData() + offset, size_t(bytes.size() - offset)); if (count <= 0) break; offset += count; }
    bool ok = offset == bytes.size() && ::fsync(fd) == 0;
    ::close(fd);
    if (ok) ok = ::renameat(rootFD, temporary.constData(), rootFD, "index.json") == 0 && ::fsync(rootFD) == 0;
    if (!ok) ::unlinkat(rootFD, temporary.constData(), 0);
    return ok;
#endif
}
void Recorder::beginSession(QString name, QString id) {
    finish(); station = name; session = id; initialAudio = true; headerRequired = false; rolloverHeaderPending = false; prefix.clear(); extension.clear(); currentTrack = {}; firstTitle = true;
    message = !indexReady ? germanOrEnglish("Aufnahmeindex nicht verfügbar; vorhandene Audiodateien bleiben erhalten", "Recording index unavailable; existing audio was preserved")
        : requested ? germanOrEnglish("Warte auf Stream-Audio", "Waiting for stream audio") : germanOrEnglish("Aufnahme aus", "Recording off");
}
void Recorder::setEnabled(bool value) {
    requested = value;
    if (!value) {
        if (!initialAudio && (extension == "ogg" || extension == "flac")) {
            headerRequired = true;
            prefix.clear();
        }
        finish(); message = germanOrEnglish("Aufnahme aus", "Recording off");
    }
    else if (!indexReady) message = germanOrEnglish("Aufnahmeindex nicht verfügbar; vorhandene Audiodateien bleiben erhalten", "Recording index unavailable; existing audio was preserved");
    else message = headerRequired ? germanOrEnglish("Aufnahme benötigt einen neuen Stream-Header; Wiedergabe neu starten", "Recording needs a fresh stream header; restart playback") : germanOrEnglish("Warte auf Stream-Audio", "Waiting for stream audio");
}
void Recorder::fail(QString reason) { finish(); message = reason; requested = false; if (changed) changed(); }
void Recorder::checkDisk() {
#ifdef Q_OS_WIN
    if (retryIndex) {
        initialize();
        if (indexReady) {
            if (message.isEmpty())
                message = requested ? germanOrEnglish("Aufnahme bereit", "Recording idle") : germanOrEnglish("Aufnahme aus", "Recording off");
        }
        if (changed) changed();
    }
#endif
    if (!requested && !active()) return;
#ifdef Q_OS_WIN
    std::uint64_t freeBytes = 0;
    const bool spaceKnown = storageReady() && storage->directory.freeBytes(freeBytes);
#else
    struct statvfs info{};
    const bool spaceKnown = storageReady() && ::fstatvfs(rootFD, &info) == 0;
    const long double freeBytes = static_cast<long double>(info.f_bavail) * info.f_frsize;
#endif
    if (!spaceKnown) { fail(germanOrEnglish("Freier Aufnahmespeicher kann nicht geprüft werden", "Cannot check free recording space")); return; }
    if (freeBytes < 10ULL * 1024 * 1024 * 1024) fail(germanOrEnglish("Aufnahme gestoppt: weniger als 10 GiB frei", "Recording stopped: less than 10 GiB free"));
    if (active()) {
        if (!persist()) fail(germanOrEnglish("Aufnahmeindex kann nicht aktualisiert werden", "Cannot update recording index"));
        else if (changed) changed();
    }
    sinceDiskCheck = 0;
}
bool Recorder::startFile(bool partialStart) {
    if (!requested || !indexReady || !storageReady() || entries.size() >= 8192) return false;
    checkDisk();
    if (!requested) return false;
    Recording r; r.id = identifier(); r.station = station; r.sessionID = session; r.ext = extension; r.start = now().toUTC(); r.active = true;
    r.file = r.start.toString("yyyyMMdd'T'HHmmss'Z'") + "-" + r.id + "." + extension;
#ifdef Q_OS_WIN
    storage->file = storage->directory.openFile(r.file.toStdWString(), GENERIC_WRITE, FILE_SHARE_READ, CREATE_NEW);
    const auto identity = fileIdentity(Ntfs::stamp(storage->file.get()));
    if (identity.isEmpty())
        storage->file.reset();
    else
        storage->identities.insert(r.id, identity);
#else
    fileFD = ::openat(rootFD, QFile::encodeName(r.file).constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
#endif
    if (!hasOpenFile()) { fail(germanOrEnglish("Aufnahmedatei kann nicht angelegt werden", "Cannot create recording file")); return false; }
    entries.append(r); activeIndex = int(entries.size() - 1);
    if (!persist()) { fail(germanOrEnglish("Aufnahmeindex kann nicht gespeichert werden; Aufnahme gestoppt", "Cannot save recording index; recording stopped")); return false; }
    pendingCapture = boundary(currentTrack, 0, true, partialStart);
    message = germanOrEnglish("Aufnahme läuft", "Recording"); if (changed) changed(); return true;
}
void Recorder::audio(const QByteArray &bytes) {
    if (bytes.isEmpty()) return;
    const bool first = initialAudio;
    if (initialAudio) {
        if (prefix.size() + bytes.size() > 256 * 1024) { initialAudio = false; headerRequired = true; message = germanOrEnglish("Stream-Header überschreiten das Aufnahmelimit", "Stream codec headers exceed the capture limit"); prefix.clear(); if (changed) changed(); return; }
        prefix.append(bytes);
        if (prefix.size() < 16) return;
        if (prefix.startsWith("OggS")) extension = "ogg";
        else if (prefix.startsWith("fLaC")) extension = "flac";
        else if (prefix.startsWith("ID3") || (static_cast<unsigned char>(prefix[0]) == 0xff && (static_cast<unsigned char>(prefix[1]) & 0xe0) == 0xe0))
            extension = static_cast<unsigned char>(prefix[0]) == 0xff && (static_cast<unsigned char>(prefix[1]) & 0xf6) == 0xf0 ? "aac" : "mp3";
        if (extension.isEmpty()) { initialAudio = false; message = germanOrEnglish("Aufnahme für dieses Stream-Format nicht verfügbar", "Recording unavailable for this stream format"); headerRequired = true; prefix.clear(); if (changed) changed(); return; }
        if (!requested) { initialAudio = false; headerRequired = extension == "ogg" || extension == "flac"; prefix.clear(); return; }
        const int complete = completeHeader(prefix, extension);
        if (complete == 0) return;
        initialAudio = false;
        if (!indexReady && (extension == "ogg" || extension == "flac")) {
            headerRequired = true;
            prefix.clear();
        }
        if (complete < 0) { headerRequired = true; message = germanOrEnglish("Ungültige Stream-Header", "Invalid stream codec headers"); prefix.clear(); if (changed) changed(); return; }
    }
    if (!requested || headerRequired || extension.isEmpty()) return;
    if (!hasOpenFile() && !startFile()) return;
    const QByteArray output = first && !prefix.isEmpty() ? prefix : bytes;
    prefix.clear();
#ifdef Q_OS_WIN
    if (!Ntfs::writeAll(storage->file.get(), output.constData(), size_t(output.size()))) {
        fail(germanOrEnglish("Aufnahmedatei kann nicht geschrieben werden", "Recording write failed")); return;
    }
#else
    qint64 offset = 0;
    while (offset < output.size()) { const ssize_t count = ::write(fileFD, output.constData() + offset, size_t(output.size() - offset)); if (count <= 0) { fail(germanOrEnglish("Aufnahmedatei kann nicht geschrieben werden", "Recording write failed")); return; } offset += count; }
#endif
    Recording &r = entries[activeIndex]; const bool firstWrite = r.bytes == 0; r.bytes += output.size(); r.receivedEnd = now(); sinceDiskCheck += output.size();
    if (firstWrite) {
        if (pendingCapture) { appendBoundary(*pendingCapture); pendingCapture.reset(); }
        if (!persist()) { fail(germanOrEnglish("Aufnahmemetadaten können nicht gespeichert werden", "Cannot save recording metadata")); return; }
        if (changed) changed();
    }
    if (sinceDiskCheck >= 8 * 1024 * 1024) checkDisk();
}
void Recorder::title(const QString &title) {
    Track track; track.id = identifier(); track.raw = title.left(4096); track.title = track.raw; track.receivedAt = now(); track.sessionID = session; track.station = station;
    this->title(track);
}
RecordingBoundary Recorder::boundary(const Track &track, qint64 offset, bool captureStart, bool partialStart) const {
    return {activeIndex >= 0 ? entries[activeIndex].id : QString(), track.id, track.raw.left(4096), offset,
            track.receivedAt.isValid() ? track.receivedAt : now(), captureStart, partialStart};
}
void Recorder::appendBoundary(RecordingBoundary value) {
    if (!boundaries.isEmpty()) {
        const auto &last = boundaries.constLast();
        if (last.recordingID == value.recordingID && !value.trackID.isEmpty() && last.trackID == value.trackID) return;
    }
    boundaries.append(std::move(value)); if (boundaries.size() > 4096) boundaries.removeFirst();
}
void Recorder::title(const Track &track) {
    currentTrack = track; const bool partial = firstTitle; firstTitle = false;
    if (!hasOpenFile() || activeIndex < 0) return;
    if (entries[activeIndex].bytes == 0) { pendingCapture = boundary(track, 0, true, partial); return; }
    appendBoundary(boundary(track, entries[activeIndex].bytes, false, partial));
    if (entries[activeIndex].start.secsTo(now()) >= 24 * 60 * 60) {
        finish();
        if (extension == "mp3" || extension == "aac") startFile(false);
        else { headerRequired = true; rolloverHeaderPending = true; message = germanOrEnglish("Neuer Aufnahmeabschnitt benötigt einen neuen Stream-Header", "Recording rollover needs a fresh stream header"); }
    } else if (!persist()) fail(germanOrEnglish("Aufnahmemetadaten können nicht gespeichert werden", "Cannot save recording metadata"));
}
void Recorder::finish() {
    pendingCapture.reset(); if (!hasOpenFile()) return;
#ifdef Q_OS_WIN
    FlushFileBuffers(storage->file.get());
    const auto actual = Ntfs::stamp(storage->file.get());
    if (actual)
        entries[activeIndex].bytes = actual.size;
    storage->file.reset();
#else
    ::fsync(fileFD); ::close(fileFD); fileFD = -1;
#endif
    Recording &r = entries[activeIndex]; r.active = false; r.end = r.receivedEnd.isValid() ? r.receivedEnd : r.start;
    activeIndex = -1; message = requested ? germanOrEnglish("Aufnahme bereit", "Recording idle") : germanOrEnglish("Aufnahme aus", "Recording off");
    persist(); if (changed) changed();
}
QString Recorder::checkedPath(QString id) const {
#ifdef Q_OS_WIN
    if (!storageReady())
        return {};
    for (const auto &r : entries) if (r.id == id && plainName(r.file)) {
        const auto handle = storage->directory.openFile(r.file.toStdWString(), FILE_READ_ATTRIBUTES,
                                                        FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING);
        if (handle && fileIdentity(Ntfs::stamp(handle.get())) == storage->identities.value(id))
            return QDir::fromNativeSeparators(QString::fromStdWString(storage->directory.childPath(r.file.toStdWString())));
    }
#else
    for (const Recording &r : entries) if (r.id == id && plainName(r.file)) {
        struct stat info{};
        if (::fstatat(rootFD, QFile::encodeName(r.file).constData(), &info, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(info.st_mode)) return QDir(root).filePath(r.file);
    }
#endif
    return {};
}
bool Recorder::remove(QString id) {
    for (qsizetype i = 0; i < entries.size(); ++i) if (entries[i].id == id && !entries[i].active) {
#ifdef Q_OS_WIN
        if (!storageReady() || !indexReady)
            return false;
        auto file = storage->directory.openFile(entries[i].file.toStdWString(), GENERIC_READ | DELETE, 0, OPEN_EXISTING);
        if (!file || fileIdentity(Ntfs::stamp(file.get())) != storage->identities.value(id) || !Ntfs::remove(file.get()))
            return false;
        file.reset();
        storage->identities.remove(id);
#else
        if (checkedPath(id).isEmpty() || ::unlinkat(rootFD, QFile::encodeName(entries[i].file).constData(), 0) != 0) return false;
#endif
        entries.removeAt(i);
        if (activeIndex > i) --activeIndex;
        boundaries.erase(std::remove_if(boundaries.begin(), boundaries.end(), [&](const auto &b) { return b.recordingID == id; }), boundaries.end());
        const bool ok = persist(); if (changed) changed(); return ok;
    }
    return false;
}
#ifdef Q_OS_WIN
Ntfs::Handle Recorder::openReadHandle(QString id, QString *path) const {
    if (path)
        path->clear();
    if (!storageReady())
        return {};
    for (const auto &r : entries) if (r.id == id && !r.active && plainName(r.file)) {
        auto handle = storage->directory.openRead(r.file.toStdWString());
        const auto info = Ntfs::stamp(handle.get());
        if (info.size <= 0 || fileIdentity(info) != storage->identities.value(id))
            return {};
        if (path)
            *path = QDir::fromNativeSeparators(QString::fromStdWString(storage->directory.childPath(r.file.toStdWString())));
        return handle;
    }
    return {};
}
#else
int Recorder::openReadFD(QString id) const {
    for (const auto &r : entries) if (r.id == id && !r.active && plainName(r.file)) {
        const int fd = ::openat(rootFD, QFile::encodeName(r.file).constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        struct stat info{};
        if (fd >= 0 && ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_nlink == 1 && info.st_size > 0) return fd;
        if (fd >= 0) ::close(fd);
    }
    return -1;
}
#endif
}
