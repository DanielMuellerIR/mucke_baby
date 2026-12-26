#include "../../../linux/src/media/recorder.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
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
    const bool interrupted = interruptedLifecycle(QDir(fixture.path()).filePath("interrupted"));
    return regular && interrupted ? 0 : 1;
}
