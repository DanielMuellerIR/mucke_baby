#include "cli.h"
#include "cli_protocol_p.h"
#include "../data/librarystore.h"
#include "../media/mediaengine.h"
#include <QJsonArray>
#include <QSet>

namespace Mucke {
namespace {
QJsonObject error(const QString &code) { return {{"error", code}}; }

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

bool hasCurrentTitle(const PlaybackSnapshot &snapshot) {
    const auto &track = snapshot.heardTrack;
    return !snapshot.previewActive && snapshot.state != PlaybackState::Stopped &&
           snapshot.state != PlaybackState::Error && !track.placeholder && !track.raw.trimmed().isEmpty();
}
}

void executeCLI(const QJsonObject &request, LibraryStore &store, MediaEngine &engine,
                std::function<void(QJsonObject)> reply) {
    const auto operation = request.value("operation").toString();
    const auto argument = request.value("value");
    const auto value = argument.toString();
    const bool requiresValue = operation == "name" || operation == "group" || operation == "play" || operation == "volume";
    if (request.value("cli").toDouble() != 1 || request.size() != (requiresValue ? 3 : 2) ||
        request.contains("value") != requiresValue) {
        reply(error("invalid_request"));
    } else if ((operation == "name" || operation == "group") && !value.isEmpty() && value.toUtf8().size() <= 4096) {
        reply(findStations(store, operation, value));
    } else if (operation == "currentTitle") {
        const auto snapshot = engine.snapshot();
        reply({{"title", hasCurrentTitle(snapshot) ? QJsonValue(snapshot.heardTrack.raw) : QJsonValue(QJsonValue::Null)}});
    } else if (operation == "bookmarkCurrentTitle") {
        const auto snapshot = engine.snapshot();
        if (!hasCurrentTitle(snapshot)) return reply(error("no_title"));
        if (!store.bookmark(snapshot.heardTrack)) return reply(error("bookmark_failed"));
        reply({{"title", snapshot.heardTrack.raw}});
    } else if (operation == "stop") {
        engine.stop();
        reply({{"stopped", true}});
    } else if (operation == "volume" && argument.isDouble() && volumeIsValid(argument.toDouble())) {
        const int percent = qRound(argument.toDouble());
        engine.setVolume(percent);
        reply({{"volume", percent}});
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
