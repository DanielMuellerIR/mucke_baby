import Foundation

@MainActor
final class CommandFixture: RadioCommandTarget {
    var commandStations: [Station] = []
    var commandStationID: UUID?
    var commandStationURL: String?
    var commandIsActive = false
    var commandRecordingRequested = false
    var commandSong: SongEntry?
    var starts: [UUID] = []
    var stops = 0
    var volume = 0.4
    var bookmarks: [SongEntry] = []
    var failWrite = false
    func commandPlay(_ station: Station) { starts.append(station.id); commandStationID = station.id; commandStationURL = station.url; commandIsActive = true }
    func commandStop() { stops += 1; commandIsActive = false }
    func commandSetVolume(_ value: Double) { volume = value }
    func commandBookmark(_ song: SongEntry) throws {
        if failWrite { throw CocoaError(.fileWriteNoPermission) }
        bookmarks.append(song)
    }
}

@main struct RadioCommandsHarness {
    @MainActor static func main() async throws {
        if CommandLine.arguments.count == 3 && CommandLine.arguments[1] == "--cli-fixture" {
            try runCLIFixture(portName: CommandLine.arguments[2])
            return
        }
        let fixture = CommandFixture(), commands = RadioCommands(target: fixture)
        let valid = Station(name: "Eigener Sender", url: "https://example.test/stream")
        var disabled = Station(name: "Ausgeblendet", url: "https://example.test/other"); disabled.enabled = false
        let unsafe = Station(name: "Altdaten", url: "file:///tmp/stream")
        fixture.commandStations = [valid, disabled, unsafe]
        func rejects(_ action: () throws -> Void) {
            do { try action(); fatalError("Ungültige Aktion wurde angenommen") } catch {}
        }
        for id in [UUID(), disabled.id, unsafe.id] { rejects { try commands.play(stationID: id) } }
        precondition(fixture.starts.isEmpty)
        fixture.commandRecordingRequested = true
        rejects { try commands.play(stationID: valid.id) }
        precondition(fixture.starts.isEmpty && fixture.commandRecordingRequested)
        fixture.commandRecordingRequested = false
        try commands.play(stationID: valid.id)
        try commands.play(stationID: valid.id)
        precondition(fixture.starts == [valid.id])
        fixture.commandRecordingRequested = true
        try commands.play(stationID: valid.id)
        precondition(fixture.starts.count == 1)
        fixture.commandStations[0].url = "https://example.test/repaired"
        rejects { try commands.play(stationID: valid.id) }
        precondition(fixture.starts.count == 1)
        fixture.commandRecordingRequested = false
        try commands.play(stationID: valid.id)
        precondition(fixture.starts.count == 2 && fixture.commandStationURL == "https://example.test/repaired")
        for value in [-1.0, 101, Double.nan, Double.infinity, -Double.infinity] {
            rejects { try commands.setVolume(percent: value) }
            precondition(fixture.volume == 0.4)
        }
        try commands.setVolume(percent: 12.5); precondition(fixture.volume == 0.125)
        try commands.setVolume(percent: 0); precondition(fixture.volume == 0)
        try commands.setVolume(percent: 100); precondition(fixture.volume == 1)
        rejects { _ = try commands.currentTitle() }
        fixture.commandSong = SongEntry(station: valid.name, raw: "Björk - Grüße 東京 (Live Mix)", artist: "Björk", title: "Grüße 東京 (Live Mix)", start: Date())
        let title = try commands.currentTitle(); precondition(title == fixture.commandSong?.raw)
        fixture.failWrite = true
        rejects { _ = try commands.bookmarkCurrentTitle() }
        precondition(fixture.bookmarks.isEmpty)
        fixture.failWrite = false
        let saved = try commands.bookmarkCurrentTitle()
        precondition(saved == title && fixture.bookmarks == [fixture.commandSong!])
        commands.stop(); precondition(fixture.stops == 1 && !fixture.commandIsActive)
        try await checkCLITransport()
        print("RadioCommands: verwaiste/deaktivierte/unsichere Sender, Aufnahmegrenze, idempotenter Start und bewusster Start reparierter URL, endliche Lautstärke, Titel und Schreibfehler OK")
    }


    @MainActor static func runCLIFixture(portName: String) throws {
        let fixture = CommandFixture()
        let valid = Station(id: UUID(uuidString: "10000000-0000-4000-8000-000000000001")!,
                            name: "Björk Radio", url: "http://127.0.0.1/stream")
        let disabled = Station(id: UUID(uuidString: "10000000-0000-4000-8000-000000000002")!,
                               name: "Björk Archiv", url: "http://127.0.0.1/archive", enabled: false)
        let other = Station(id: UUID(uuidString: "10000000-0000-4000-8000-000000000003")!,
                            name: "Anderer Sender", url: "http://127.0.0.1/other")
        fixture.commandStations = [valid, disabled, other]
        let group = StationGroup(name: "Spät", stationIDs: [valid.id, disabled.id])
        let duplicate = StationGroup(name: "Spätklassik", stationIDs: [valid.id])
        let commands = CLICommands(radio: RadioCommands(target: fixture), groups: [group, duplicate])
        precondition(commands.execute(CLIRequest(operation: .name, value: nil))["error"] as? String == "invalid_request")
        guard let server = CLIMessageServer(name: portName, handler: { request in
            let reply = commands.execute(request)
            if fixture.starts == [valid.id] {
                fixture.commandRecordingRequested = true
                fixture.commandSong = SongEntry(station: valid.name, raw: "Björk - Grüße 東京", artist: "Björk", title: "Grüße 東京", start: Date())
            }
            return reply
        }) else { throw CLITransportError.appUnavailable }
        defer { server.stop() }
        RunLoop.main.run(until: Date().addingTimeInterval(10))
    }

    static func checkCLITransport() async throws {
        let port = "\(CLIPort.name).test.\(getpid())"
        let process = Process()
        process.executableURL = URL(fileURLWithPath: CommandLine.arguments[0])
        process.arguments = ["--cli-fixture", port]
        try process.run()
        defer {
            if process.isRunning { process.terminate(); process.waitUntilExit() }
        }
        func call(_ request: CLIRequest) throws -> [String: Any] {
            let response = try CLIPort.send(JSONEncoder().encode(request), to: port)
            return try JSONSerialization.jsonObject(with: response) as! [String: Any]
        }
        for _ in 0..<100 {
            if (try? call(CLIRequest(operation: .currentTitle, value: nil))) != nil { break }
            try await Task.sleep(for: .milliseconds(20))
        }
        let empty = try call(CLIRequest(operation: .currentTitle, value: nil))
        precondition(empty["title"] is NSNull)
        let search = try call(CLIRequest(operation: .name, value: "BJÖRK"))
        let byName = search["stations"] as! [[String: Any]]
        let byGroup = try call(CLIRequest(operation: .group, value: "SPÄT"))
        precondition(NSDictionary(dictionary: search).isEqual(to: byGroup))
        precondition(byName.count == 2 && byName[0]["groups"] as? [String] == ["Spät", "Spätklassik"])
        precondition(byName[1]["enabled"] as? Bool == false)
        let disabled = try call(CLIRequest(operation: .play, value: byName[1]["id"] as? String))
        precondition(disabled["error"] as? String == "station_unavailable")
        let url = try call(CLIRequest(operation: .play, value: "http://127.0.0.1/stream"))
        precondition(url["error"] as? String == "invalid_request")
        let id = byName[0]["id"] as! String
        let played = try call(CLIRequest(operation: .play, value: id))
        precondition(played["station_id"] as? String == id)
        let title = try call(CLIRequest(operation: .currentTitle, value: nil))
        precondition(title["title"] as? String == "Björk - Grüße 東京")
        let repeated = try call(CLIRequest(operation: .play, value: id))
        precondition(repeated["station_id"] as? String == id)
        let blocked = try call(CLIRequest(operation: .play, value: "10000000-0000-4000-8000-000000000003"))
        precondition(blocked["error"] as? String == "recording_enabled")
        print("CLI: lokale Prozessgrenze, Name, Gruppe, stabile IDs, Aufnahmegrenze und Titel OK")
    }
}
