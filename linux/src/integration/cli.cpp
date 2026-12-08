#include "cli.h"
#include "../data/librarystore.h"
#include "../media/mediaengine.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <csignal>
#include <cstdio>
#include <unistd.h>

namespace Mucke {
namespace {
constexpr auto requestLimit = 8192;

bool stationIDIsValid(const QString &id) {
    static const QRegularExpression uuid(QStringLiteral("\\A[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\\z"));
    return uuid.match(id).hasMatch();
}

QByteArray json(const QJsonObject &value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
QJsonObject error(const QString &code) { return {{"error", code}}; }
int printJSON(const QJsonObject &value, int status) {
    return writeCLIOutput(json(value) + '\n', status);
}

bool matches(const QString &text, const QString &query) {
    return text.normalized(QString::NormalizationForm_C).contains(query.normalized(QString::NormalizationForm_C), Qt::CaseInsensitive);
}

QJsonObject findStations(const LibraryStore &store, const QString &operation, const QString &query) {
    QHash<QString, QStringList> groupNames;
    QSet<QString> groupMatches;
    for (const auto &group : store.groups()) {
        const bool selected = operation == "group" && matches(group.name, query);
        for (const auto &id : group.stationIDs) {
            groupNames[id].append(group.name);
            if (selected) groupMatches.insert(id);
        }
    }
    QJsonArray stations;
    for (const auto &station : store.stations()) {
        if (operation == "name" ? matches(station.name, query) : groupMatches.contains(station.id)) {
            stations.append(QJsonObject{{"id", station.id}, {"name", station.name}, {"enabled", station.enabled},
                                       {"groups", QJsonArray::fromStringList(groupNames.value(station.id))}});
        }
    }
    return {{"stations", stations}};
}
}

QString controlSocketName(const QString &dataDir) {
    const auto digest = QCryptographicHash::hash(dataDir.toUtf8(), QCryptographicHash::Sha256).toHex().left(20);
    return QStringLiteral("mucke-baby-%1-%2").arg(getuid()).arg(QString::fromLatin1(digest));
}

int writeCLIOutput(const QByteArray &bytes, int status) {
    auto *output = status == 0 ? stdout : stderr;
    const auto size = size_t(bytes.size());
    const bool written = std::fwrite(bytes.constData(), 1, size, output) == size
        && std::fflush(output) == 0;
    return status == 0 && !written ? 1 : status;
}

int runCLI(int argc, char **argv) {
    std::signal(SIGPIPE, SIG_IGN);
    QCoreApplication app(argc, argv);
    const auto args = app.arguments().mid(1);
    QJsonObject request{{"cli", 1}};
    if (args.size() == 3 && args[0] == "find" && (args[1] == "--name" || args[1] == "--group") &&
        !args[2].isEmpty() && args[2].toUtf8().size() <= 4096) {
        request.insert("operation", args[1].mid(2));
        request.insert("value", args[2]);
    } else if (args.size() == 2 && args[0] == "play" && stationIDIsValid(args[1])) {
        request.insert("operation", "play");
        request.insert("value", args[1]);
    } else if (args == QStringList{"current-title"}) {
        request.insert("operation", "currentTitle");
    } else {
        return printJSON(error("invalid_arguments"), 2);
    }
    const auto bytes = json(request) + '\n';
    if (bytes.size() > requestLimit) return printJSON(error("invalid_arguments"), 2);
    const auto directory = QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/MuckeBaby");
    QLocalSocket client;
    client.setReadBufferSize(cliReplyLimit + 1);
    client.connectToServer(controlSocketName(directory));
    if (!client.waitForConnected(500)) return printJSON(error("app_unavailable"), 1);

    QDeadlineTimer deadline(3500);
    if (client.write(bytes) != bytes.size() || (client.bytesToWrite() > 0 && !client.waitForBytesWritten(1000))) {
        return printJSON(error("control_unavailable"), 1);
    }
    QByteArray response;
    while (!deadline.hasExpired()) {
        response += client.readAll();
        if (response.size() > cliReplyLimit) break;
        if (const auto end = response.indexOf('\n'); end >= 0) {
            auto reply = QJsonDocument::fromJson(response.left(end)).object();
            if (reply.take("cli").toInt() == 1) return printJSON(reply, reply.contains("error") ? 1 : 0);
            break;
        }
        if (!client.waitForReadyRead(int(deadline.remainingTime()))) break;
    }
    return printJSON(error("control_unavailable"), 1);
}

void executeCLI(const QJsonObject &request, const LibraryStore &store, MediaEngine &engine,
                std::function<void(QJsonObject)> reply) {
    const auto operation = request.value("operation").toString();
    const auto value = request.value("value").toString();
    if (request.value("cli").toInt() != 1 || request.size() != (operation == "currentTitle" ? 2 : 3)) {
        reply(error("invalid_request"));
    } else if ((operation == "name" || operation == "group") && !value.isEmpty() && value.toUtf8().size() <= 4096) {
        reply(findStations(store, operation, value));
    } else if (operation == "currentTitle") {
        const auto snapshot = engine.snapshot();
        const auto &track = snapshot.heardTrack;
        const bool hasTitle = !snapshot.previewActive && snapshot.state != PlaybackState::Stopped &&
                              snapshot.state != PlaybackState::Error && !track.placeholder && !track.raw.trimmed().isEmpty();
        reply({{"title", hasTitle ? QJsonValue(track.raw) : QJsonValue(QJsonValue::Null)}});
    } else if (operation == "play" && stationIDIsValid(value)) {
        const auto station = store.station(value.toLower());
        if (station.id.isEmpty() || !station.enabled) return reply(error("station_unavailable"));
        if (!validStreamURL(station.url)) return reply(error("unsafe_station"));
        engine.playWithoutRecording(station, [id = station.id, reply = std::move(reply)](bool accepted) {
            reply(accepted ? QJsonObject{{"station_id", id}} : error("recording_enabled"));
        });
    } else {
        reply(error("invalid_request"));
    }
}
}
