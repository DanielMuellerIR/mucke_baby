#include "../../../linux/src/media/mediaengine.h"
#include "../../../linux/src/media/recorder.h"
#include "../../../linux/src/ui/songexportfile_p.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <atomic>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace Mucke;

namespace {
void require(bool condition, const QString &diagnosis) {
    if (!condition)
        throw std::runtime_error(diagnosis.toStdString());
}

QString toolPath(const QString &tool) {
    const auto path = QDir(QCoreApplication::applicationDirPath()).filePath(tool + ".exe");
    require(QFileInfo(path).isFile(), "Missing bundled " + tool);
    return path;
}

QByteArray run(const QString &program, QStringList arguments) {
    QProcess process;
    process.start(program, arguments);
    require(process.waitForStarted(5000), "Cannot start " + QFileInfo(program).fileName() + ": " + process.errorString());
    if (!process.waitForFinished(20000)) {
        process.kill();
        process.waitForFinished(5000);
        throw std::runtime_error("Bundled tool timed out");
    }
    require(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
            QFileInfo(program).fileName() + ": " + QString::fromUtf8(process.readAllStandardError()).left(2000));
    return process.readAllStandardOutput();
}

QByteArray read(const QString &path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Cannot open " + QFileInfo(path).fileName() + ": " + file.errorString());
    const auto bytes = file.readAll();
    require(file.error() == QFile::NoError, "Cannot read " + QFileInfo(path).fileName());
    return bytes;
}

QJsonObject probe(const QString &ffprobe, const QString &path, const QString &entries) {
    QJsonParseError error;
    const auto result = QJsonDocument::fromJson(
        run(ffprobe, {"-v", "error", "-select_streams", "a:0", "-show_entries", entries, "-of", "json",
                      QDir::toNativeSeparators(path)}), &error);
    require(error.error == QJsonParseError::NoError && result.isObject(), "FFprobe did not return valid JSON");
    return result.object();
}

qsizetype boundary(const QJsonArray &packets, double position) {
    for (const auto &packet : packets) {
        const auto info = packet.toObject();
        bool timeOk = false, offsetOk = false;
        const double time = info["pts_time"].toString().toDouble(&timeOk);
        const auto offset = info["pos"].toString().toLongLong(&offsetOk);
        if (timeOk && offsetOk && time >= position && offset >= 0)
            return qsizetype(offset);
    }
    throw std::runtime_error("FFprobe did not find the requested AAC packet");
}

struct Fixture {
    Recording recording;
    Track song;
    QByteArray audio;
};

Fixture record(const QString &directory, const QString &sample, const QString &ffprobe) {
    Fixture fixture;
    fixture.audio = read(sample);
    const auto packets = probe(ffprobe, sample, "packet=pts_time,pos")["packets"].toArray();
    const auto start = boundary(packets, 1.0);
    const auto end = boundary(packets, 3.5);
    require(start > 16 && start < end && end < fixture.audio.size(), "Invalid synthetic track boundaries");

    const auto session = newID();
    auto now = QDateTime::fromString("2026-12-26T14:00:00Z", Qt::ISODate);
    MediaPrivate::Recorder recorder(directory, [&] { return now; });
    recorder.initialize();
    const auto station = QStringLiteral("Prüfsender 東京");
    recorder.beginSession(station, session);
    recorder.setEnabled(true);
    Track first;
    first.id = newID();
    first.sessionID = session;
    first.station = station;
    first.title = first.raw = "First track";
    first.receivedAt = now;
    recorder.title(first);
    recorder.audio(fixture.audio.first(start));
    require(recorder.active(), "Cannot record the synthetic fixture: " + recorder.status());

    now = now.addSecs(1);
    auto &song = fixture.song;
    song.id = newID();
    song.sessionID = session;
    song.station = station;
    song.artist = QStringLiteral("Àmbar");
    song.title = QStringLiteral("Übung aus 東京");
    song.raw = song.artist + " - " + song.title;
    song.receivedAt = now;
    recorder.title(song);
    recorder.audio(fixture.audio.sliced(start, end - start));
    now = now.addMSecs(2500);
    auto next = song;
    next.id = newID();
    next.title = next.raw = "Next track";
    next.receivedAt = now;
    recorder.title(next);
    recorder.audio(fixture.audio.sliced(end));
    recorder.finish();

    const auto recordings = recorder.list();
    require(recordings.size() == 1 && !recordings.first().active, "Synthetic recording did not complete");
    fixture.recording = recordings.first();
    require(read(QDir(directory).filePath(fixture.recording.file)) == fixture.audio, "Recording changed the fixture audio");
    return fixture;
}

QList<QVariant> signal(QSignalSpy &spy, const char *description) {
    require(spy.isValid(), "Cannot observe " + QString::fromLatin1(description));
    require(!spy.isEmpty() || spy.wait(15000), "Timed out waiting for " + QString::fromLatin1(description));
    require(spy.size() == 1, "Unexpected number of " + QString::fromLatin1(description) + " events");
    return spy.takeFirst();
}

void verify(const QString &path, const QString &ffprobe, const Track &song, double duration) {
    const auto data = probe(ffprobe, path, "stream=codec_name,codec_type:format=duration:format_tags=title,artist");
    const auto streams = data["streams"].toArray();
    require(streams.size() == 1 && streams.first().toObject()["codec_name"] == "aac"
                && streams.first().toObject()["codec_type"] == "audio",
            "The rendered M4A must contain one AAC audio stream");
    const auto format = data["format"].toObject();
    bool durationOk = false;
    const double measured = format["duration"].toString().toDouble(&durationOk);
    require(durationOk && std::abs(measured - duration) < 0.1, "The rendered duration differs from the adjusted cut");
    const auto tags = format["tags"].toObject();
    require(tags["title"].toString() == song.title && tags["artist"].toString() == song.artist,
            "The rendered Unicode metadata differs from the recording title");
}

void exportSong(const QString &recordings, const QString &destination, const QString &cache,
                const QString &ffprobe, const Fixture &fixture) {
    MediaEngine engine(recordings, cache);
    QSignalSpy prepared(&engine, &MediaEngine::songExportsPrepared);
    QSignalSpy finished(&engine, &MediaEngine::exportFinished);
    const auto request = newID();
    engine.prepareSongExports(request, {fixture.song});
    const auto result = signal(prepared, "prepared song");
    const auto proposals = result[1].value<QVector<SongExportProposal>>();
    require(result[0].toString() == request && proposals.size() == 1, "Unexpected FFprobe result");
    const auto proposal = proposals.first();
    require(proposal.status == SongAudioStatus::Available && proposal.recordingID == fixture.recording.id
                && !proposal.sourceRevision.isEmpty() && !proposal.partialStart && !proposal.partialEnd
                && std::abs(proposal.suggestedStart - 1.0) < 0.1 && std::abs(proposal.suggestedEnd - 3.5) < 0.1,
            "FFprobe did not resolve both AAC packet boundaries: " + proposal.explanation);

    const QString preview = QDir(destination).filePath(QStringLiteral("Vorschau été 東京.m4a"));
    constexpr double startOffset = .125, endOffset = -.125;
    engine.exportPreparedSong("render", proposal, startOffset, endOffset, .1, .2, preview);
    const auto rendered = signal(finished, "rendered export");
    require(rendered[0].toString() == "render" && rendered[1].toString() == preview && rendered[2].toString().isEmpty(),
            "MediaEngine export failed: " + rendered[2].toString());
    const auto previewBytes = read(preview);
    require(previewBytes.size() > 1000, "The real export contains no encoded audio");
    verify(preview, ffprobe, fixture.song, proposal.suggestedEnd + endOffset - proposal.suggestedStart - startOffset);

    engine.exportPreparedSong("occupied", proposal, 0, 0, 0, 0, preview);
    const auto occupied = signal(finished, "existing destination");
    require(occupied[0].toString() == "occupied" && occupied[1].toString().isEmpty()
                && !occupied[2].toString().isEmpty() && read(preview) == previewBytes,
            "Export changed an existing target");

    const auto base = QFileInfo(preview).completeBaseName();
    const std::atomic_bool canceled{false};
    const auto published = SongExportFile::publishExact(preview, destination, base, canceled);
    require(published.path == QDir(destination).filePath(base + " (2).m4a")
                && published.error.isEmpty() && !published.cancelled
                && read(published.path) == previewBytes && read(preview) == previewBytes,
            "Publishing the rendered preview did not preserve the exact bytes at a free name");
    require(read(QDir(recordings).filePath(fixture.recording.file)) == fixture.audio,
            "Probing, conversion or publication changed the recording");
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir fixture;
        require(fixture.isValid(), "Cannot create a temporary export fixture");
        const auto ffmpeg = toolPath("ffmpeg");
        const auto ffprobe = toolPath("ffprobe");
        const auto recordings = fixture.filePath(QStringLiteral("Aufnahmen für Béla 東京"));
        const auto destination = fixture.filePath(QStringLiteral("Song-Exporte Montréal 東京"));
        const auto sample = fixture.filePath(QStringLiteral("Testsignal étude 東京.aac"));
        require(QDir().mkpath(recordings) && QDir().mkpath(destination), "Cannot prepare Unicode fixture directories");
        run(ffmpeg, {"-nostdin", "-hide_banner", "-loglevel", "error", "-n", "-f", "lavfi", "-i",
                     "sine=frequency=523.25:sample_rate=48000:duration=6", "-c:a", "aac", "-b:a", "128k",
                     "-f", "adts", QDir::toNativeSeparators(sample)});
        const auto captured = record(recordings, sample, ffprobe);
        exportSong(recordings, destination, fixture.filePath("cache"), ffprobe, captured);
        std::cout << "Unicode recording, FFprobe, AAC export, metadata, collision and exact publication passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "Windows song export test failed: " << error.what() << '\n';
        return 1;
    }
}
