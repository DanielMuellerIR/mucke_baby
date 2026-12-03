import Foundation

@MainActor
struct CLICommands {
    let radio: RadioCommands
    let groups: [StationGroup]

    func execute(_ request: CLIRequest) -> [String: Any] {
        switch request.operation {
        case .name, .group:
            guard let query = request.value, request.isValid else { return ["error": "invalid_request"] }
            var groupNames: [UUID: [String]] = [:]
            var groupMatches = Set<UUID>()
            for group in groups {
                for id in group.stationIDs { groupNames[id, default: []].append(group.name) }
                if request.operation == .group, matches(group.name, query) { groupMatches.formUnion(group.stationIDs) }
            }
            let stations = radio.target.commandStations.filter { station in
                request.operation == .name ? matches(station.name, query) : groupMatches.contains(station.id)
            }
            return ["stations": stations.map { station -> [String: Any] in
                ["id": station.id.uuidString.lowercased(), "name": station.name, "enabled": station.enabled,
                 "groups": groupNames[station.id] ?? []]
            }]
        case .play:
            guard let id = request.value.flatMap(UUID.init(uuidString:)) else { return ["error": "invalid_request"] }
            do { try radio.play(stationID: id) }
            catch RadioCommandError.stationUnavailable { return ["error": "station_unavailable"] }
            catch RadioCommandError.unsafeURL { return ["error": "unsafe_station"] }
            catch RadioCommandError.recordingEnabled { return ["error": "recording_enabled"] }
            catch { return ["error": "play_failed"] }
            return ["station_id": id.uuidString.lowercased()]
        case .currentTitle:
            let title = try? radio.currentTitle()
            return ["title": title as Any? ?? NSNull()]
        }
    }

    private func matches(_ text: String, _ query: String) -> Bool {
        text.range(of: query, options: [.caseInsensitive], locale: Locale(identifier: "en_US_POSIX")) != nil
    }
}
