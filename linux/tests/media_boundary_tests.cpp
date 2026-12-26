#include "../src/media/recorder.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <iostream>
#include <cstdlib>
#ifndef Q_OS_WIN
#include <unistd.h>
#endif
using namespace Mucke;
using namespace Mucke::MediaPrivate;
static void check(bool value, const char *message) { if (!value) { std::cerr << message << '\n'; std::exit(1); } }
static Track track(QString id, QString raw, QDateTime date) { Track t; t.id = id; t.raw = raw; t.title = raw; t.sessionID = "session"; t.receivedAt = date; return t; }
static QByteArray oggPage(QByteArray packet) {
    QByteArray page(27, '\0'); page.replace(0, 4, "OggS"); page[26] = 1; page.append(char(packet.size())); page.append(packet); return page;
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv); QTemporaryDir directory;
    QDateTime time = QDateTime::fromString("2028-02-28T23:59:50.000Z", Qt::ISODateWithMs);
    QString firstID, secondID;
    QByteArray mp3 = QByteArray::fromHex("fffb") + QByteArray(32766, 'a');
    {
        QTemporaryDir shared;
        Recorder first(shared.path()); first.initialize(); first.beginSession("Fixture", "session");
        first.setEnabled(true); first.audio(mp3);
        QFile index(shared.filePath("index.json")); check(index.open(QIODevice::ReadOnly), "First index readable");
        const auto before = index.readAll(); index.close();
        {
            Recorder second(shared.path()); second.initialize();
            check(second.list().isEmpty(), "Second instance cannot recover the live recording");
            second.beginSession("Other", "other-session"); second.setEnabled(true); second.audio(mp3); second.finish();
            check(!second.active() && !second.remove(first.list().first().id), "Second instance cannot write or delete shared audio");
        }
        check(index.open(QIODevice::ReadOnly) && index.readAll() == before, "Second instance preserves the first index");
        first.audio(mp3); first.finish();
        check(first.list().first().bytes == 2 * mp3.size(), "Owner continues recording under exclusive directory lock");
    }
    {
        Recorder recorder(directory.path(), [&] { return time; }); recorder.initialize(); recorder.beginSession("Fixture", "session");
        const Track a = track("track-a", "Artist - First", time); recorder.title(a); recorder.setEnabled(true); recorder.audio(mp3);
        check(recorder.active(), "Initial recording active after bytes"); firstID = recorder.list().first().id;
        auto boundaries = recorder.songBoundaries();
        check(boundaries.size() == 1 && boundaries[0].recordingID == firstID && boundaries[0].trackID == a.id && boundaries[0].byteOffset == 0 && boundaries[0].captureStart && boundaries[0].partialStart, "Mid-song capture begins at byte0 and remains partial");
        time = time.addSecs(86401); recorder.audio(mp3);
        check(recorder.list().size() == 1, "24h waits for song boundary");
        const Track b = track("track-b", "Artist - Second", time); recorder.title(b);
        check(recorder.list().size() == 2 && !recorder.active() && recorder.list()[1].active && recorder.list()[1].bytes == 0, "Rollover does not advertise empty new file active");
        check(recorder.list()[1].file.startsWith("20280229T"), "Rollover filename uses correct leap-day calendar"); secondID = recorder.list()[1].id;
        boundaries = recorder.songBoundaries();
        check(boundaries.size() == 2 && boundaries[1].recordingID == firstID && boundaries[1].trackID == b.id && boundaries[1].byteOffset == 2 * mp3.size(), "Old file receives terminal next-title boundary at EOF");
        recorder.audio(mp3); boundaries = recorder.songBoundaries();
        check(recorder.active() && boundaries.size() == 3 && boundaries[2].recordingID == secondID && boundaries[2].trackID == b.id && boundaries[2].byteOffset == 0 && boundaries[2].captureStart && !boundaries[2].partialStart, "New song byte0 anchor is committed only after successful write");
#ifdef Q_OS_WIN
        check(!recorder.openReadHandle(secondID), "Active source cannot be pinned for export");
#else
        check(recorder.openReadFD(secondID) < 0, "Active source cannot be pinned for export");
#endif
        time = time.addSecs(30); const Track c = track("track-c", "Artist - Third", time); recorder.title(c); recorder.finish();
#ifdef Q_OS_WIN
        check(bool(recorder.openReadHandle(secondID)), "Completed source can be pinned");
#else
        const int descriptor = recorder.openReadFD(secondID); check(descriptor >= 0, "Completed source can be pinned"); ::close(descriptor);
#endif
    }
    {
        Recorder recovered(directory.path()); recovered.initialize(); const auto boundaries = recovered.songBoundaries();
        check(boundaries.size() == 4 && boundaries[0].trackID == "track-a" && boundaries[2].trackID == "track-b" && boundaries[3].trackID == "track-c", "Typed track IDs and boundaries recover unchanged");
        check(recovered.remove(firstID) && recovered.songBoundaries().size() == 2, "Recording deletion removes only its own boundaries");
    }
    {
        QTemporaryDir temporary;
        Recorder recorder(temporary.path()); recorder.initialize(); recorder.beginSession("Fixture", "first");
        recorder.setEnabled(true); recorder.audio(mp3); recorder.finish();
        const QString completedID = recorder.list().first().id;
        recorder.beginSession("Fixture", "second"); recorder.audio(mp3);
        const QString activeID = recorder.list().last().id;
        check(recorder.remove(completedID), "Completed recording can be removed while another records");
        check(recorder.active(), "Deleting an earlier recording preserves the active recording");
        recorder.audio(mp3); recorder.finish();
        const auto recordings = recorder.list();
        check(recordings.size() == 1 && recordings.first().id == activeID
            && recordings.first().bytes == 2 * mp3.size() && !recordings.first().active,
            "Writing and finishing after deletion update the surviving recording");
        QFile audio(recorder.checkedPath(activeID));
        check(audio.open(QIODevice::ReadOnly) && audio.readAll() == mp3 + mp3,
            "Deleting completed audio preserves all bytes of the ongoing recording");
    }
    const QByteArray flac = QByteArray("fLaC") + QByteArray::fromHex("80000022") + QByteArray(34, '\0') + QByteArray(32, 'a');
    QByteArray opusHead("OpusHead"); opusHead.append(QByteArray(11, '\0')); opusHead[8] = 1; opusHead[9] = 2;
    const QByteArray ogg = oggPage(opusHead) + oggPage(QByteArray("OpusTags") + QByteArray(8, '\0'));
    for (const QByteArray &header : {flac, ogg}) {
        QTemporaryDir temporary; time = QDateTime::fromString("2026-10-01T00:00:00.000Z", Qt::ISODateWithMs);
        Recorder recorder(temporary.path(), [&] { return time; }); recorder.initialize(); recorder.beginSession("Fixture", "session"); recorder.setEnabled(true); recorder.audio(header);
        check(recorder.active(), "Complete FLAC/Ogg headers start capture");
        time = time.addSecs(86401); recorder.title(track("changed", "Next song", time));
        check(!recorder.active() && recorder.rolloverNeedsHeader() && recorder.needsFreshHeader() && recorder.list().size() == 1, "FLAC/Ogg rollover requests fresh receiver header");
        recorder.audio(header); check(recorder.list().size() == 1, "Midstream header cannot silently append a new container");
        recorder.beginSession("Fixture", "fresh-receiver"); recorder.audio(header);
        check(recorder.active() && !recorder.rolloverNeedsHeader() && recorder.list().size() == 2, "Fresh receiver starts next FLAC/Ogg file without altering prior data");
        recorder.setEnabled(false);
        check(recorder.needsFreshHeader(), "Disabling container capture requires fresh headers before reuse");
        recorder.setEnabled(true); recorder.audio(QByteArray(128, 'x'));
        check(!recorder.active() && recorder.list().size() == 2,
            "Re-enabling Ogg/FLAC cannot create a headerless midstream file");
        recorder.beginSession("Fixture", "enabled-again"); recorder.audio(header);
        check(recorder.active() && recorder.list().size() == 3,
            "Fresh receiver resumes Ogg/FLAC recording after off/on");
    }
    std::cout << "media boundaries: track IDs, capture/partial flags, leap-day24h rollover, deferred first write, FLAC/Ogg header restart passed\n";
}
