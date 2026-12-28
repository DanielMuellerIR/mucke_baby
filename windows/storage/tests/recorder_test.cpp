#include "../../../linux/src/media/recorder.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <iostream>

using Mucke::MediaPrivate::Recorder;
using namespace Mucke::Ntfs;

namespace {
const QByteArray audio("\xff\xfb\x90\x64" "synthetisch", 16);

bool check(bool result, const char *description) {
    std::cout << (result ? "PASS " : "FAIL ") << description << '\n';
    return result;
}

bool sameAudio(Recorder &recorder, const QString &id, const QByteArray &expected) {
    auto handle = recorder.openReadHandle(id);
    const auto info = stamp(handle.get());
    QByteArray observed(expected.size(), Qt::Uninitialized);
    return info && info.size == expected.size()
        && readAll(handle.get(), observed.data(), size_t(observed.size())) && expected == observed;
}

bool regularLifecycle(const QString &path) {
    auto now = QDateTime::fromString("2026-12-26T10:11:12Z", Qt::ISODate);
    Recorder recorder(path, [&] { return now; });
    recorder.initialize();
    recorder.beginSession("Test", "session");
    recorder.audio(audio);
    bool ok = check(recorder.list().isEmpty(), "recording opt-in defaults off");
    recorder.setEnabled(true);
    recorder.audio(audio);
    if (!check(recorder.list().size() == 1 && recorder.active(), "raw audio opens one recording"))
        return false;
    const auto first = recorder.list().first();
    ok &= check(!recorder.openReadHandle(first.id), "unfinished recording cannot be opened for playback or export");
    {
        Recorder second(path);
        second.initialize();
        second.beginSession("Conflict", "other");
        second.setEnabled(true);
        second.audio(audio);
        ok &= check(second.list().isEmpty() && !second.active(), "second recorder cannot write the same index");
    }

    now = now.addDays(1).addSecs(1);
    recorder.audio(audio);
    ok &= check(recorder.list().size() == 1, "24 hour boundary waits for a new title");
    recorder.title(QStringLiteral("Nächster Titel"));
    recorder.audio(audio);
    recorder.finish();
    ok &= check(recorder.list().size() == 2 && !recorder.active(), "title change creates a new section");
    ok &= check(sameAudio(recorder, first.id, audio + audio), "first section contains unchanged source bytes");

    QString source;
    auto read = recorder.openReadHandle(first.id, &source);
    ok &= check(read && !source.isEmpty() && !recorder.remove(first.id), "held preview source refuses deletion");
    read.reset();

    const auto displaced = source + ".displaced";
    if (!check(QFile::rename(source, displaced), "fixture moves the completed original aside"))
        return false;
    QFile unrelated(source);
    if (!check(unrelated.open(QIODevice::WriteOnly | QIODevice::NewOnly)
               && unrelated.write("foreign") == 7, "fixture puts an unrelated file at the old name"))
        return false;
    unrelated.close();
    ok &= check(!recorder.openReadHandle(first.id) && !recorder.remove(first.id),
                "recording metadata refuses a substituted file");
    ok &= check(unrelated.open(QIODevice::ReadOnly) && unrelated.readAll() == "foreign",
                "replacement file is untouched");
    unrelated.close();
    ok &= check(QFile::remove(source) && QFile::rename(displaced, source)
                    && recorder.remove(first.id), "confirmed deletion of the original works after its return");
    return ok;
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

bool record(Recorder &recorder, const QString &name) {
    recorder.beginSession(name, name);
    recorder.setEnabled(true);
    recorder.audio(audio);
    const bool active = recorder.active();
    recorder.finish();
    return active;
}

struct Generations {
    QString current, previous, firstID, secondID, secondFile;
    QByteArray older;
};

bool createGenerations(const QString &path, Generations &generations) {
    const QDir directory(path);
    generations.current = directory.filePath("index.json");
    generations.previous = directory.filePath(".mucke-index.previous.json");
    {
        Recorder writer(path);
        writer.initialize();
        if (!record(writer, "first") || writer.list().size() != 1)
            return false;
        generations.firstID = writer.list().first().id;
        generations.older = readFile(generations.current);
        if (generations.older.isEmpty() || !record(writer, "second") || writer.list().size() != 2)
            return false;
        generations.secondID = writer.list().last().id;
        generations.secondFile = directory.filePath(writer.list().last().file);
    }
    return writeFile(generations.previous, generations.older);
}

bool lockedAudio(const QString &path) {
    Generations generations;
    if (!createGenerations(path, generations)) return false;
    const auto before = readFile(generations.current);
    const auto directory = Directory::open(path.toStdWString());
    auto writer = directory.openFile(QFileInfo(generations.secondFile).fileName().toStdWString(),
                                     GENERIC_WRITE, FILE_SHARE_READ, OPEN_EXISTING);
    if (!check(bool(writer), "hold recording for writing")) return false;
    Recorder recorder(path);
    recorder.initialize();
    if (!check(recorder.list().size() == 1 && sameAudio(recorder, generations.firstID, audio),
               "checked recordings stay readable while another recording is locked")) return false;
    if (!check(!record(recorder, "blocked") && !recorder.remove(generations.firstID)
                   && readFile(generations.current) == before && readFile(generations.previous) == generations.older,
               "a sharing violation preserves both index generations")) return false;
    writer.reset();
    recorder.checkDisk();
    return check(recorder.list().size() == 2 && sameAudio(recorder, generations.secondID, audio)
                     && record(recorder, "after-unlock"), "same recorder recovers after unlock without losing metadata");
}

bool damagedPrevious(const QString &path) {
    Generations generations;
    if (!check(createGenerations(path, generations), "seed distinct index generations"))
        return false;
    {
        Recorder loader(path);
        loader.initialize();
        if (!check(loader.list().size() == 2, "valid current index preferred over valid previous index"))
            return false;
    }
    auto invalid = QJsonDocument::fromJson(generations.older).object();
    invalid.insert("recordings", QJsonArray{QJsonObject{}});
    const auto damaged = QJsonDocument(invalid).toJson();
    if (!check(writeFile(generations.previous, damaged), "write structurally damaged previous generation"))
        return false;
    Recorder recovered(path);
    recovered.initialize();
    bool ok = check(recovered.list().size() == 2 && sameAudio(recovered, generations.secondID, audio),
                    "valid current index remains usable when the previous generation is damaged");
    const auto archived = QDir(path).entryList({"index.previous.broken-*.json"}, QDir::Files);
    ok &= check(archived.size() == 1 && readFile(QDir(path).filePath(archived.value(0))) == damaged,
                "damaged previous generation was archived byte for byte");
    ok &= check(record(recovered, "new-after-broken-previous") && recovered.list().size() == 3,
                "new capture can rotate indexes after preserving a damaged previous generation");
    ok &= check(archived.size() == 1 && readFile(QDir(path).filePath(archived.value(0))) == damaged,
                "new generation does not overwrite the archived previous generation");
    return ok;
}

bool damagedCurrent(const QString &path) {
    Generations generations;
    const QByteArray damaged("{truncated index");
    if (!check(createGenerations(path, generations) && writeFile(generations.current, damaged),
               "seed a damaged current generation and valid previous generation"))
        return false;
    Recorder recovered(path);
    recovered.initialize();
    bool ok = check(recovered.list().size() == 1 && recovered.list().first().id == generations.firstID
                        && sameAudio(recovered, generations.firstID, audio),
                    "recorder loads the valid previous generation when the current index is damaged");
    const auto archived = QDir(path).entryList({"index.current.broken-*.json"}, QDir::Files);
    ok &= check(archived.size() == 1 && readFile(QDir(path).filePath(archived.value(0))) == damaged,
                "damaged current generation was archived byte for byte");
    ok &= check(record(recovered, "new-after-broken-current") && recovered.list().size() == 2,
                "new capture can publish after falling back to the previous index");
    ok &= check(readFile(generations.secondFile) == audio
                    && archived.size() == 1 && readFile(QDir(path).filePath(archived.value(0))) == damaged,
                "recovery retains uncatalogued audio and the archived current index");
    return ok;
}

bool unsafePrevious(const QString &path) {
    Generations generations;
    if (!check(createGenerations(path, generations), "seed indexes before blocked-backup test"))
        return false;
    const auto foreign = QDir(path).filePath("unrelated.json");
    if (!check(writeFile(foreign, "foreign index content") && QFile::remove(generations.previous)
                   && CreateHardLinkW(QDir::toNativeSeparators(generations.previous).toStdWString().c_str(),
                                      QDir::toNativeSeparators(foreign).toStdWString().c_str(), nullptr),
               "place a foreign hardlink at the previous index name"))
        return false;
    const auto before = readFile(generations.current);
    Recorder recovered(path);
    recovered.initialize();
    bool ok = check(recovered.list().size() == 2 && sameAudio(recovered, generations.firstID, audio),
                    "safe current index stays readable when the backup path cannot be opened");
    ok &= check(!recovered.remove(generations.firstID) && !record(recovered, "blocked"),
                "capture and deletion are unavailable while an untrusted backup blocks safe rotation");
    ok &= check(readFile(foreign) == "foreign index content" && readFile(generations.previous) == "foreign index content"
                    && readFile(generations.current) == before,
                "both index paths and the foreign hardlink contents remain untouched");
    return ok;
}

bool bothDamaged(const QString &path) {
    const QDir directory(path);
    const auto current = directory.filePath("index.json");
    const auto previous = directory.filePath(".mucke-index.previous.json");
    if (!check(QDir().mkpath(path) && writeFile(current, "bad current") && writeFile(previous, "bad previous"),
               "seed two unreadable indexes"))
        return false;
    Recorder recorder(path);
    recorder.initialize();
    return check(recorder.list().isEmpty() && !record(recorder, "blocked") && readFile(current) == "bad current"
                    && readFile(previous) == "bad previous" && directory.entryList({"*.broken-*.json"}, QDir::Files).isEmpty(),
                 "when neither generation validates, both original index files stay untouched");
}

bool interruptedLifecycle(const QString &path) {
    QProcess process;
    process.start(QCoreApplication::applicationFilePath(), {"--quit-without-cleanup", path});
    if (!check(process.waitForFinished(15000) && process.exitCode() == 41,
               "child exits after writing raw audio without running destructors"))
        return false;
    const auto current = QDir(path).filePath("index.json");
    if (!check(QFile::remove(current), "fixture leaves the previous index as after interrupted rotation"))
        return false;

    Recorder recovered(path);
    recovered.initialize();
    if (!check(recovered.list().size() == 1 && !recovered.active(), "recorder restored the previous index"))
        return false;
    const auto entry = recovered.list().first();
    return check(entry.end.isValid() && sameAudio(recovered, entry.id, audio),
                 "recovery reads the actual nonzero size and preserves the original bytes");
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() == 3 && args[1] == "--quit-without-cleanup") {
        Recorder recorder(args[2]);
        recorder.initialize();
        recorder.beginSession("Test", "crash");
        recorder.setEnabled(true);
        recorder.audio(audio);
        ExitProcess(recorder.active() ? 41 : 42);
    }

    QTemporaryDir fixture;
    if (!fixture.isValid())
        return 2;
    const auto root = Directory::open(fixture.path().toStdWString());
    std::uint64_t free = 0;
    if (!check(root && root.freeBytes(free) && free >= 10ULL * 1024 * 1024 * 1024, "NTFS fixture has at least 10 GiB available"))
        return 2;
    const bool regular = regularLifecycle(QDir(fixture.path()).filePath("regular"));
    const auto path = QDir(fixture.path());
    const bool interrupted = interruptedLifecycle(path.filePath("interrupted"));
    const bool previous = damagedPrevious(path.filePath("damaged-previous"));
    const bool current = damagedCurrent(path.filePath("damaged-current"));
    const bool unsafe = unsafePrevious(path.filePath("unsafe-previous"));
    const bool both = bothDamaged(path.filePath("both-damaged"));
    const bool locked = lockedAudio(path.filePath("locked-audio"));
    return locked && regular && interrupted && previous && current && unsafe && both ? 0 : 1;
}
