import Foundation

@main
enum ReviewHarness {
    // async, damit der echte Produktionspfad PlaylistResolver.resolve gegen
    // lokale HTTP-Fixtures laufen kann (nicht nur der Parser firstMediaURL).
    static func main() async throws {
        try testRecordingDeletionInTemporaryDirectory()
        try testRecordingIndexSafety()
        try testRecordingDeletionSkipsDirectories()
        try testRecordingLifecycle()
        try testPersistenceRecovery()
        try testHistoryWriteFailure()
        try testHistorySessionIdentity()
        try testHistoryContinuity()
        try testHistoryFiltering()
        testURLPolicyAndIdentity()
        testLatestRequestWins()
        testPreviewSwitchDoesNotStopReplacement()
        testTerminalTransitionAllowsRestart()
        testPlayerEventsBelongToInstalledMedium()
        testNeedsResolutionClassifiesByPath()
        testXMLPlaylists()
        await testXMLResponseEncoding()
        await testResolveAgainstLocalFixtures()
        print("ReviewHarness: OK")
    }

    private static func check(
        _ condition: @autoclosure () -> Bool,
        _ message: String
    ) {
        guard condition() else {
            FileHandle.standardError.write(Data("FEHLER: \(message)\n".utf8))
            exit(1)
        }
    }

    @MainActor
    private static func testHistoryWriteFailure() throws {
        let files = FileManager.default
        let root = files.temporaryDirectory.appendingPathComponent("MuckeBaby-History-\(UUID().uuidString)")
        try files.createDirectory(at: root, withIntermediateDirectories: true)
        defer {
            try? files.setAttributes([.posixPermissions: 0o755], ofItemAtPath: root.path)
            try? files.removeItem(at: root)
        }
        let path = root.appendingPathComponent("verlauf.json")
        let history = SongHistory(directory: root)
        let start = Date(timeIntervalSince1970: 1_800_000_000)
        history.note(station: "Fixture", raw: "Erster Titel", at: start)
        history.closeCurrent(at: start.addingTimeInterval(30))
        let persisted = try Data(contentsOf: path)
        let oldEntries = history.entries

        try files.setAttributes([.posixPermissions: 0o555], ofItemAtPath: root.path)
        check(!history.clear(), "Löschen meldet Erfolg trotz verweigertem Schreibzugriff")
        check(!history.remove(olderThan: start.addingTimeInterval(60)), "Altersbereinigung meldet trotz Schreibfehler Erfolg")
        check(history.entries == oldEntries && history.persistenceFailure == .write,
              "Fehlgeschlagene Löschungen ändern den Verlauf oder lassen die Warnung aus")
        history.note(station: "Fixture", raw: "Vorübergehender Titel", at: start.addingTimeInterval(60))
        check(history.entries.count == 2 && history.persistenceFailure == .write,
              "Ein nur vorübergehend verfügbarer Titel muss von der Speicherwarnung begleitet werden")
        let afterFailure = try Data(contentsOf: path)
        check(afterFailure == persisted, "Fehlgeschlagener Schreibzugriff verändert die Verlaufsdatei")

        try files.setAttributes([.posixPermissions: 0o755], ofItemAtPath: root.path)
        check(history.clear() && history.entries.isEmpty && history.persistenceFailure == nil,
              "Erneutes Löschen muss Datei und Ansicht leeren und die Warnung entfernen")
        check(SongHistory(directory: root).entries.isEmpty, "Gelöschter Verlauf erscheint nach Neustart wieder")

        let damaged = Data("recoverable partial history".utf8)
        try damaged.write(to: path)
        try files.setAttributes([.posixPermissions: 0o555], ofItemAtPath: root.path)
        let locked = SongHistory(directory: root)
        check(locked.persistenceFailure == .load && !locked.showRecoveryNotice,
              "Fehlgeschlagene Sicherung darf nur den Ladefehler melden")
        try files.setAttributes([.posixPermissions: 0o755], ofItemAtPath: root.path)
        locked.note(station: "Fixture", raw: "Nur im Speicher", at: start)
        check(!locked.clear() && locked.entries.count == 1 && locked.persistenceFailure == .load,
              "Nach Ladefehler muss die alte Datei auch nach Aufheben der Sperre geschützt bleiben")
        let retained = try Data(contentsOf: path)
        check(retained == damaged, "Nach misslungener Sicherung wurde die beschädigte Datei überschrieben")
    }

    @MainActor
    private static func testHistorySessionIdentity() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let history = SongHistory(directory: root)
        let sessionID = UUID()
        let start = Date(timeIntervalSince1970: 1_700_000_000)
        history.beginSession(station: "Fixture", at: start, sessionID: sessionID)
        history.note(station: "Fixture", raw: "Song", at: start.addingTimeInterval(30), sessionID: sessionID)
        history.closeCurrent(at: start.addingTimeInterval(60))
        check(history.entries.count == 2 && history.entries.allSatisfy { $0.sessionID == sessionID },
              "Verlauf übernimmt Sessionbindung nicht")
        let restored = SongHistory(directory: root)
        check(restored.entries == history.entries, "Verlauf verliert persistierte Sessionbindung")
    }

    @MainActor
    private static func testHistoryContinuity() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let history = SongHistory(directory: root)
        let station = "DLF"
        let title = "Nachrichten"
        let sessionID = UUID()
        let nextSessionID = UUID()
        let start = Date(timeIntervalSince1970: 1_700_000_000)
        history.note(station: station, raw: title, at: start, sessionID: sessionID)
        let firstID = history.entries.first?.id
        history.note(station: station, raw: "Jingle", at: start.addingTimeInterval(30), sessionID: sessionID)
        history.note(station: station, raw: title, at: start.addingTimeInterval(33), sessionID: sessionID)
        history.note(station: station, raw: title, at: start.addingTimeInterval(60), sessionID: nextSessionID)
        history.closeCurrent(at: start.addingTimeInterval(90))
        check(history.entries.map(\.sessionID) == [sessionID, nextSessionID],
              "Nur die Aufnahmegrenze darf den gleichlautenden Titel teilen")
        check(history.entries.first?.id == firstID && history.entries.first?.start == start &&
              history.entries.first?.end == start.addingTimeInterval(60), "Der fortgesetzte Titel behält seine Kennung und Startzeit")

        let legacyStart = start.addingTimeInterval(100)
        let legacy = SongEntry(station: station, raw: title, start: legacyStart, end: legacyStart.addingTimeInterval(25))
        let continued = SongEntry(station: station, raw: title, start: legacyStart.addingTimeInterval(28),
                                  end: legacyStart.addingTimeInterval(55))
        let placeholder = SongEntry(station: station, raw: title, start: legacyStart.addingTimeInterval(55),
                                    end: legacyStart.addingTimeInterval(80), placeholder: true)
        let shortSession = UUID()
        let shortStart = legacyStart.addingTimeInterval(100)
        var first = SongEntry(station: station, raw: title, start: shortStart,
                              end: shortStart.addingTimeInterval(30), sessionID: shortSession)
        let jingle = SongEntry(station: station, raw: "Jingle", start: shortStart.addingTimeInterval(30),
                               end: shortStart.addingTimeInterval(40), sessionID: shortSession)
        let reprise = SongEntry(station: station, raw: title, start: shortStart.addingTimeInterval(40),
                                end: shortStart.addingTimeInterval(50), sessionID: shortSession)
        let fixture = history.entries + [legacy, continued, placeholder, first, jingle, reprise]
        let file = root.appendingPathComponent("verlauf.json")
        try JSONEncoder.isoPretty.encode(fixture).write(to: file)
        first.end = reprise.end
        let expected = history.entries + [legacy, continued, placeholder, first]
        check(SongHistory(directory: root).entries == expected, "Altbestand verliert Zeilen, Aufnahmegrenzen oder Platzhalter")
        let saved = try JSONDecoder.iso.decode([SongEntry].self, from: Data(contentsOf: file))
        check(saved == expected, "Zusammengeführte Zeitspanne wurde nicht gespeichert")
    }

    private static func testHistoryFiltering() throws {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "Europe/Berlin")!
        let now = calendar.date(from: DateComponents(year: 2026, month: 3, day: 29, hour: 12))!
        let start = calendar.startOfDay(for: now)
        let tomorrow = calendar.date(byAdding: .day, value: 1, to: start)!
        let first = SongEntry(station: "Fixture A", raw: "Original Radio Text", artist: "Björk", title: "Grüße (Live Mix)",
                              start: start.addingTimeInterval(60), end: start.addingTimeInterval(300))
        let second = SongEntry(station: "Fixture B", raw: "夜の曲", title: "夜の曲",
                               start: start.addingTimeInterval(600), end: start.addingTimeInterval(900))
        let ongoing = SongEntry(station: "Fixture A", raw: "Mitschnitt", start: start.addingTimeInterval(-60), placeholder: true)
        let endingAtStart = SongEntry(station: "Fixture A", raw: "Earlier", start: start.addingTimeInterval(-120), end: start)
        let nextDay = SongEntry(station: "Fixture A", raw: "Tomorrow", start: tomorrow, end: tomorrow.addingTimeInterval(60))
        let entries = [endingAtStart, ongoing, first, second, nextDay]
        let original = try JSONEncoder.isoPretty.encode(entries)
        var filter = HistoryFilter()
        check(filter.apply(to: entries) == entries && !filter.isActive, "Inaktiver Filter verändert den Verlauf")
        filter.query = "  BJORK\n grusse  "
        check(filter.apply(to: entries).map(\.id) == [first.id], "Suche ignoriert Akzente/Schreibweise oder Wortkombination nicht")
        filter.query = "bjork missing-word"
        check(filter.apply(to: entries).isEmpty, "Ein fehlendes Suchwort darf nicht durch einen anderen Treffer ersetzt werden")
        filter.query = "ｂｊｏｒｋ live"
        check(filter.apply(to: entries).map(\.id) == [first.id], "Suche behandelt volle Zeichenbreite nicht")
        filter.query = "original"
        check(filter.apply(to: entries).map(\.id) == [first.id], "Rohtext wird nicht durchsucht")
        filter.query = "夜 曲"
        check(filter.apply(to: entries).map(\.id) == [second.id], "Japanische Suchwörter werden nicht kombiniert")
        filter.station = "Fixture A"
        check(filter.apply(to: entries).isEmpty, "Senderfilter wird nicht mit der Suche kombiniert")
        filter.query = "Mitschnitt"
        check(filter.apply(to: entries).map(\.id) == [ongoing.id], "Mitschnitt-Platzhalter ist nicht auffindbar")
        filter.query = " \n "
        filter.station = nil
        check(!filter.isActive, "Reine Leerzeichen aktivieren den Filter")
        filter.period = .today
        check(filter.apply(to: entries, now: now, calendar: calendar).map(\.id) == [ongoing.id, first.id, second.id],
              "Kalendertage, Überschneidung oder laufender Titel werden falsch abgegrenzt")
        let range = filter.dateRange(now: now, calendar: calendar)!
        check(range.duration == 23 * 3600, "Sommerzeit-Tag muss 23 echte Stunden umfassen")
        let point = SongEntry(station: "Fixture A", raw: "Zeitpunkt", start: start, end: start)
        let nextPoint = SongEntry(station: "Fixture A", raw: "Nächster Tag", start: tomorrow, end: tomorrow)
        check(filter.apply(to: [point, nextPoint], now: now, calendar: calendar).map(\.id) == [point.id],
              "Ein Eintrag ohne Dauer gehört nur zu seinem eigenen Kalendertag")
        let autumn = calendar.date(from: DateComponents(year: 2026, month: 10, day: 25, hour: 12))!
        check(filter.dateRange(now: autumn, calendar: calendar)!.duration == 25 * 3600,
              "Winterzeit-Tag muss 25 echte Stunden umfassen")
        filter.period = .week
        let week = filter.dateRange(now: now, calendar: calendar)!
        check(calendar.dateComponents([.day], from: week.start, to: week.end).day == 7, "Wochenfilter umfasst nicht sieben Kalendertage")
        filter.period = .month
        let month = filter.dateRange(now: now, calendar: calendar)!
        check(calendar.dateComponents([.day], from: month.start, to: month.end).day == 30, "Monatsfilter umfasst nicht 30 Kalendertage")
        filter.period = .custom
        filter.firstDay = tomorrow
        filter.lastDay = now
        check(filter.apply(to: entries, now: now, calendar: calendar).map(\.id) == [ongoing.id, first.id, second.id, nextDay.id],
              "Eigener Zeitraum schließt Endtag nicht ein oder behandelt umgekehrte Grenzen falsch")
        let unchanged = try JSONEncoder.isoPretty.encode(entries)
        check(unchanged == original, "Filter hat gespeicherte Einträge verändert")
        check(HistoryFilter.stations(in: entries) == ["Fixture A", "Fixture B"], "Senderauswahl enthält Dubletten")
        check(HistoryFilter.retainedAnchor(first.id, entries: entries, visible: [first, second]) == first.id,
              "Sichtbare Lesestelle wird nicht erhalten")
        check(HistoryFilter.retainedAnchor(first.id, entries: entries, visible: [second]) == second.id,
              "Entfernte Lesestelle wechselt nicht zum nächsten Treffer")
        check(HistoryFilter.retainedAnchor(second.id, entries: entries, visible: [first]) == first.id,
              "Nach dem letzten Treffer fehlt eine erhaltene Lesestelle")
        check(HistoryFilter.retainedAnchor(first.id, entries: entries, visible: []) == nil, "Leeres Ergebnis erhält ungültige Lesestelle")
        let large = (0..<10_000).map { index in
            SongEntry(station: index.isMultiple(of: 2) ? "Fixture A" : "Fixture B", raw: "Björk - Track \(index)",
                      artist: "Björk", title: "Track \(index)", start: now, end: now.addingTimeInterval(60))
        }
        filter = HistoryFilter(query: "bjork track", station: "Fixture A")
        let began = ProcessInfo.processInfo.systemUptime
        check(filter.apply(to: large).count == 5_000, "Großer Verlauf liefert unvollständige Treffer")
        print(String(format: "HistoryFilter: 10000 Einträge in %.1f ms", (ProcessInfo.processInfo.systemUptime - began) * 1000))
    }

    @MainActor
    private static func testPersistenceRecovery() throws {
        let fm = FileManager.default
        let root = fm.temporaryDirectory.appendingPathComponent("MuckeBaby-Recovery-\(UUID().uuidString)")
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: root) }
        let damaged = Data("recoverable partial JSON".utf8)
        for name in ["recordings-index.json", "verlauf.json"] {
            try damaged.write(to: root.appendingPathComponent(name))
        }
        let audio = root.appendingPathComponent("previous.mp3")
        try Data([9, 8, 7]).write(to: audio)
        let recorder = Recorder(directory: root, minimumFreeBytes: -1)
        recorder.begin(station: "Fixture", contentType: "audio/mpeg")
        recorder.write(Data([1, 2, 3])); recorder.end(); recorder.flush()
        let history = SongHistory(directory: root)
        check(history.entries.isEmpty && history.showRecoveryNotice && history.persistenceFailure == nil,
              "Erfolgreiche Quarantäne muss den leeren Neustand melden und Schreiben erlauben")
        let start = Date(timeIntervalSince1970: 1_800_000_000)
        history.note(station: "Fixture", raw: "New song", at: start)
        history.closeCurrent(at: start.addingTimeInterval(30))
        check(history.showRecoveryNotice, "Neue Titel dürfen die noch ungelesene Sicherungswarnung nicht schließen")
        let reopened = SongHistory(directory: root)
        check(reopened.entries == history.entries && !reopened.showRecoveryNotice,
              "Neu gespeicherter Verlauf muss ohne erneute Sicherungswarnung laden")
        let backups = try fm.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)
            .filter { $0.lastPathComponent.contains(".broken-") }
        check(backups.count == 2, "Index und Verlauf wurden ohne Sicherung ersetzt")
        for backup in backups {
            let saved = try Data(contentsOf: backup)
            check(saved == damaged, "Sicherung hat beschädigte Originaldaten verändert")
        }
        let originalAudio = try Data(contentsOf: audio)
        check(originalAudio == Data([9, 8, 7]), "Index-Recovery hat alte Aufnahme verändert")

        let blocked = root.appendingPathComponent("blocked")
        try fm.createDirectory(at: blocked, withIntermediateDirectories: true)
        let index = blocked.appendingPathComponent("recordings-index.json")
        try damaged.write(to: index)
        try fm.setAttributes([.posixPermissions: 0o555], ofItemAtPath: blocked.path)
        let locked = Recorder(directory: blocked, minimumFreeBytes: -1)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: blocked.path)
        locked.begin(station: "Must not start", contentType: "audio/mpeg")
        locked.write(Data([4])); locked.end(); locked.flush()
        check(locked.snapshot().isEmpty, "Sicherungsfehler muss neue Aufnahme verhindern")
        let retained = try Data(contentsOf: index)
        check(retained == damaged, "Sicherungsfehler hat alten Index überschrieben")

        let failedIndexRoot = root.appendingPathComponent("index-write-failure")
        let failedIndex = Recorder(directory: failedIndexRoot, minimumFreeBytes: -1)
        try fm.createDirectory(at: failedIndexRoot.appendingPathComponent("recordings-index.json"),
                               withIntermediateDirectories: true)
        failedIndex.begin(station: "Fixture", contentType: "audio/mpeg")
        failedIndex.write(Data([1, 2, 3])); failedIndex.end(); failedIndex.flush()
        check(failedIndex.snapshot().isEmpty, "Index-Schreibfehler ließ neue Aufnahme im Speicher")
        let files = try fm.contentsOfDirectory(atPath: failedIndexRoot.path)
        check(files == ["recordings-index.json"], "Index-Schreibfehler hinterließ verwaiste Aufnahme")
    }

    private static func testRecordingLifecycle() throws {
        let fm = FileManager.default
        let directory = fm.temporaryDirectory.appendingPathComponent("MuckeBaby-Lifecycle-\(UUID().uuidString)")
        defer { try? fm.removeItem(at: directory) }
        let capacity = FixtureCapacity()
        let recorder = Recorder(directory: directory, availableCapacity: { capacity.read() })
        let start = Date(timeIntervalSince1970: 1_700_000_000)
        recorder.begin(station: "../Fixture:\0", contentType: "audio/mpeg", at: start)
        recorder.write(Data([1, 2, 3]))
        recorder.flush()
        let first = recorder.snapshot()[0]
        recorder.songBoundary(at: start.addingTimeInterval(24 * 3600))
        recorder.flush()
        check(recorder.snapshot().count == 1, "Rollover schon vor Überschreiten von 24 h")
        let boundary = start.addingTimeInterval(24 * 3600 + 1)
        recorder.songBoundary(at: boundary)
        recorder.flush()
        check(recorder.snapshot().count == 2, "Rollover am nächsten Songwechsel fehlt")
        recorder.write(Data([7, 8, 9]))
        recorder.flush()
        let selected = recorder.clip(covering: boundary)
        check(selected?.file == recorder.snapshot()[1].file, "Songgrenze gehört zum neuen Clip")
        check(selected?.start == boundary, "Rollover-Export muss ohne alten Datei-Offset beginnen")
        let boundaryBytes = try Data(contentsOf: directory.appendingPathComponent(selected!.file))
        check(boundaryBytes == Data([7, 8, 9]),
              "Songgrenze liest die falschen Audio-Bytes")
        recorder.end(at: start.addingTimeInterval(24 * 3600 + 2))
        recorder.begin(station: "../Fixture:\0", contentType: "audio/mpeg", at: start)
        recorder.write(Data([4]))
        recorder.end(at: start.addingTimeInterval(10))
        recorder.flush()
        let clips = recorder.snapshot()
        check(Set(clips.map(\.file)).count == clips.count, "Dateikollision im selben Sekundenstempel")
        check(clips.allSatisfy { Recorder.isSafeClipFileName($0.file) }, "Recorder-Dateiname enthält Pfad")
        let bytes = try Data(contentsOf: directory.appendingPathComponent(first.file))
        check(bytes == Data([1, 2, 3]), "Rollover/Kollision hat erste Aufnahme überschrieben")

        capacity.set(Recorder.minFreeBytes - 1)
        recorder.begin(station: "Low disk", contentType: "audio/aac")
        recorder.flush()
        check(recorder.snapshot().count == clips.count, "Aufnahme unter Disk-Grenze begann")
        capacity.set(Recorder.minFreeBytes + 1)
        recorder.begin(station: "Periodic", contentType: "audio/aac", at: start)
        recorder.flush()
        capacity.set(Recorder.minFreeBytes - 1)
        recorder.write(Data(repeating: 7, count: 8 * 1024 * 1024 + 1))
        recorder.flush()
        check(recorder.snapshot().last?.end != nil, "periodische Disk-Prüfung schloss Aufnahme nicht")

        // Ein offener Indexeintrag nach Crash bekommt die echte Datei-mtime,
        // nicht end=start; weder Audio noch Song-Zuordnung dürfen verloren gehen.
        capacity.set(Recorder.minFreeBytes + 1)
        let recoveryDirectory = directory.appendingPathComponent("Recovery")
        let interrupted = Recorder(directory: recoveryDirectory, minimumFreeBytes: -1)
        interrupted.begin(station: "Recovery", contentType: "audio/ogg", at: start)
        interrupted.write(Data([9, 8, 7]))
        interrupted.flush()
        let open = interrupted.snapshot().last!
        let url = recoveryDirectory.appendingPathComponent(open.file)
        try fm.setAttributes([.modificationDate: start.addingTimeInterval(30)], ofItemAtPath: url.path)
        let recovered = Recorder(directory: recoveryDirectory)
        check(recovered.snapshot().last?.end == start.addingTimeInterval(30), "Recovery kollabierte Zeitspanne")
        check(recovered.clip(covering: start.addingTimeInterval(20)) != nil, "Recovery verlor Song-Zuordnung")
        var entry = SongEntry(station: "Recovery", raw: "Song", start: start.addingTimeInterval(10),
                              end: start.addingTimeInterval(300))
        let export = recovered.exportSource(for: entry)
        check(export?.offset == 10 && export?.duration == 20, "Export überschreitet Ende des geborgenen Clips")
        entry.end = nil
        check(recovered.exportSource(for: entry, now: start.addingTimeInterval(600))?.duration == 20,
              "Laufender Verlauf überschreitet Ende des aufgenommenen Clips")
        entry.start = start.addingTimeInterval(29.75)
        check(recovered.exportSource(for: entry) == nil, "Zu kurzer Rest wird exportiert")
        let recoveredBytes = try Data(contentsOf: url)
        check(recoveredBytes == Data([9, 8, 7]), "Recovery veränderte Aufnahmebytes")
        interrupted.end(at: start.addingTimeInterval(30))
        interrupted.flush()
    }

    private static func testRecordingDeletionInTemporaryDirectory() throws {
        let directory = FileManager.default.temporaryDirectory
            .appendingPathComponent("MuckeBaby-Review-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }

        // minimumFreeBytes -1 statt 0: hasSpace() verlangt strikt `free > minimum`,
        // und in eingeschraenkten (CI-/Agenten-)Umgebungen darf die gemeldete
        // Kapazitaet zulaessigerweise 0 sein — mit 0 waere der Test dort rot,
        // obwohl der Recorder korrekt arbeitet.
        let recorder = Recorder(directory: directory, minimumFreeBytes: -1)
        let start = Date(timeIntervalSince1970: 1_700_000_000)
        recorder.begin(station: "Test", contentType: "audio/mpeg", at: start)
        recorder.write(Data([0x01, 0x02, 0x03]))
        recorder.end(at: start.addingTimeInterval(10))
        recorder.flush()

        let completed = recorder.snapshot()
        check(completed.count == 1 && completed[0].end != nil,
              "abgeschlossene Testaufnahme fehlt")
        let completedURL = directory.appendingPathComponent(completed[0].file)
        check(FileManager.default.fileExists(atPath: completedURL.path),
              "Testaufnahme wurde nicht angelegt")

        recorder.deleteAllCompleted()
        recorder.flush()
        check(recorder.snapshot().isEmpty, "abgeschlossene Aufnahme blieb im Index")
        check(!FileManager.default.fileExists(atPath: completedURL.path),
              "abgeschlossene Aufnahme blieb auf dem Datentraeger")

        recorder.begin(station: "Laufend", contentType: "audio/aac", at: start)
        recorder.write(Data([0x04]))
        recorder.flush()
        let active = recorder.snapshot()
        check(active.count == 1 && active[0].end == nil,
              "laufende Testaufnahme fehlt")
        let activeURL = directory.appendingPathComponent(active[0].file)

        recorder.deleteAllCompleted()
        recorder.flush()
        check(recorder.snapshot().count == 1 && recorder.snapshot()[0].end == nil,
              "laufende Aufnahme wurde aus dem Index geloescht")
        check(FileManager.default.fileExists(atPath: activeURL.path),
              "laufende Aufnahme-Datei wurde geloescht")
        recorder.end(at: start.addingTimeInterval(10))
        recorder.flush()
    }

    // Regression zu zwei Review-Funden am Index (recordings-index.json ist von
    // aussen editier-/restaurierbar): 1. Ein "../"-Dateiname darf "Alle
    // Aufnahmen loeschen" nie aus dem Aufnahmeordner herausfuehren. 2. Ein
    // fehlgeschlagenes Loeschen darf den Eintrag nicht aus dem Index werfen
    // (die Datei waere sonst verwaist und ueber die App nicht mehr erreichbar).
    private static func testRecordingIndexSafety() throws {
        let fm = FileManager.default
        let sandbox = fm.temporaryDirectory
            .appendingPathComponent("MuckeBaby-Review-\(UUID().uuidString)", isDirectory: true)
        let recDir = sandbox.appendingPathComponent("Aufnahmen", isDirectory: true)
        try fm.createDirectory(at: recDir, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: sandbox) }

        // 1. Traversal: Opferdatei liegt AUSSERHALB des Aufnahmeordners (aber
        //    noch in unserer Test-Sandbox), der Index zeigt per "../" darauf.
        let victim = sandbox.appendingPathComponent("victim.txt")
        try Data("wichtig".utf8).write(to: victim)
        let indexJSON = """
        [{"id":"11111111-1111-1111-1111-111111111111","file":"../victim.txt",\
        "station":"Manipuliert","start":"2023-11-14T22:13:20Z",\
        "end":"2023-11-14T22:13:30Z","ext":"mp3"}]
        """
        try Data(indexJSON.utf8).write(to: recDir.appendingPathComponent("recordings-index.json"))

        let recorder = Recorder(directory: recDir, minimumFreeBytes: -1)
        check(recorder.snapshot().isEmpty,
              "Indexeintrag mit Pfad-Traversal wurde nicht beim Laden verworfen")
        recorder.deleteAllCompleted()
        recorder.flush()
        check(fm.fileExists(atPath: victim.path),
              "Loeschen folgte einem ../-Indexeintrag aus dem Aufnahmeordner hinaus")

        // 2. Fehlgeschlagenes Loeschen: Ordner voruebergehend schreibschuetzen.
        let start = Date(timeIntervalSince1970: 1_700_000_000)
        recorder.begin(station: "Gesperrt", contentType: "audio/mpeg", at: start)
        recorder.write(Data([0x0A]))
        recorder.end(at: start.addingTimeInterval(5))
        recorder.flush()
        let lockedClips = recorder.snapshot()
        check(lockedClips.count == 1 && lockedClips[0].end != nil, "Testaufnahme fehlt")
        let lockedURL = recDir.appendingPathComponent(lockedClips[0].file)

        try fm.setAttributes([.posixPermissions: 0o555], ofItemAtPath: recDir.path)
        recorder.deleteAllCompleted()
        recorder.flush()
        // Rechte sofort zuruecksetzen, damit das Sandbox-Cleanup immer klappt.
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: recDir.path)
        check(recorder.snapshot().count == 1,
              "nicht loeschbare Aufnahme verschwand trotzdem aus dem Index")
        check(fm.fileExists(atPath: lockedURL.path),
              "Datei fehlt, obwohl das Loeschen scheitern sollte")

        // Nach Freigabe klappt das Loeschen und der Index wird leer.
        recorder.deleteAllCompleted()
        recorder.flush()
        check(recorder.snapshot().isEmpty, "Aufnahme blieb nach Freigabe im Index")
        check(!fm.fileExists(atPath: lockedURL.path), "Datei blieb nach Freigabe liegen")

        // 3. Bereits fehlende Datei zaehlt als geloescht: Eintrag darf raus.
        recorder.begin(station: "Weg", contentType: "audio/mpeg", at: start)
        recorder.write(Data([0x0B]))
        recorder.end(at: start.addingTimeInterval(5))
        recorder.flush()
        let goneClips = recorder.snapshot()
        check(goneClips.count == 1, "zweite Testaufnahme fehlt")
        try fm.removeItem(at: recDir.appendingPathComponent(goneClips[0].file))
        recorder.deleteAllCompleted()
        recorder.flush()
        check(recorder.snapshot().isEmpty,
              "Eintrag ohne Datei blieb nach dem Loeschen im Index")
    }

    // Regression zum Review-Fund "Unterordner statt Aufnahme": Ein schlichter Name
    // ohne "/" besteht die Namenspruefung, kann im Aufnahmeordner aber ein
    // Verzeichnis sein — removeItem loescht das mitsamt Inhalt. "Alle Aufnahmen
    // loeschen" darf nur regulaere Dateien anfassen.
    private static func testRecordingDeletionSkipsDirectories() throws {
        let fm = FileManager.default
        let recDir = fm.temporaryDirectory
            .appendingPathComponent("MuckeBaby-Review-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: recDir, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: recDir) }

        // Unterordner mit Nutzerdaten, auf den ein manipulierter Index zeigt.
        let folder = recDir.appendingPathComponent("Eigene Mitschnitte", isDirectory: true)
        try fm.createDirectory(at: folder, withIntermediateDirectories: true)
        let inside = folder.appendingPathComponent("wichtig.mp3")
        try Data("wichtig".utf8).write(to: inside)
        let indexJSON = """
        [{"id":"22222222-2222-2222-2222-222222222222","file":"Eigene Mitschnitte",\
        "station":"Manipuliert","start":"2023-11-14T22:13:20Z",\
        "end":"2023-11-14T22:13:30Z","ext":"mp3"}]
        """
        try Data(indexJSON.utf8).write(to: recDir.appendingPathComponent("recordings-index.json"))

        let recorder = Recorder(directory: recDir, minimumFreeBytes: -1)
        recorder.deleteAllCompleted()
        recorder.flush()
        check(fm.fileExists(atPath: inside.path),
              "Loeschen hat einen Unterordner samt Inhalt entfernt")
        check(recorder.snapshot().count == 1,
              "abgewiesener Verzeichnis-Eintrag verschwand aus dem Index statt zur Diagnose zu bleiben")
    }

    private static func testURLPolicyAndIdentity() {
        check(StreamURLPolicy.validatedURL("https://Example.COM/Stream?Token=AbC") != nil,
              "gueltige HTTPS-URL abgewiesen")
        check(StreamURLPolicy.validatedURL("http://example.com:80/")?.absoluteString
              == "http://example.com/", "HTTP-Defaultport nicht kanonisiert")
        for invalid in ["file:///etc/passwd", "ftp://example.com/a", "javascript:alert(1)",
                        "https:///ohne-host", "example.com/ohne-schema"] {
            check(StreamURLPolicy.validatedURL(invalid) == nil,
                  "unsichere URL akzeptiert: \(invalid)")
        }

        check(PlaylistResolver.firstMediaURL(in: "[playlist]\nFile1=file:///etc/passwd") == nil,
              "Playlist liess lokales Ziel durch")
        check(PlaylistResolver.firstMediaURL(
            in: "[playlist]\nFile1=https://Example.COM/Stream?Token=AbC"
        )?.absoluteString == "https://example.com/Stream?Token=AbC",
        "Playlist veraenderte case-sensitiven Pfad oder Query")

        // Log-Redaktion: Benutzerinfo, Query, Fragment UND Pfad muessen raus —
        // nur Schema/Host/Port bleiben. Ein ausgelassener Pfad wird angedeutet.
        if let secretURL = URL(string: "https://user:pass@example.com/stream?token=SECRET#frag") {
            let redacted = StreamURLPolicy.redactedForLog(secretURL)
            check(redacted == "https://example.com/…",
                  "Log-Redaktion liess Benutzerinfo/Query/Pfad durch: \(redacted)")
            check(!redacted.contains("SECRET") && !redacted.contains("pass"),
                  "Log-Redaktion enthaelt weiterhin Geheimnisse")
        } else {
            check(false, "Redaktions-Test-URL unparsebar")
        }
        // Manche Anbieter tragen den Zugangstoken IM PFAD. Auch der darf nicht ins
        // Unified Log (dort steht die Zeile dauerhaft und mit privacy: .public).
        if let pathTokenURL = URL(string: "https://example.com:8000/token/GEHEIM/stream.mp3") {
            let redacted = StreamURLPolicy.redactedForLog(pathTokenURL)
            check(redacted == "https://example.com:8000/…",
                  "Log-Redaktion liess den Pfad durch: \(redacted)")
            check(!redacted.contains("GEHEIM"), "Token im Pfad blieb im Log stehen")
        } else {
            check(false, "Pfad-Token-Test-URL unparsebar")
        }
        // Ohne Pfad kein irrefuehrendes "/…".
        if let bareURL = URL(string: "https://example.com/") {
            check(StreamURLPolicy.redactedForLog(bareURL) == "https://example.com",
                  "Root-URL erhielt einen Pfad-Hinweis, obwohl es keinen Pfad gibt")
        } else {
            check(false, "Root-Test-URL unparsebar")
        }

        check(StationURLIdentity("HTTPS://Example.COM/Stream?Token=AbC")
              == StationURLIdentity("https://example.com:443/Stream?Token=AbC"),
              "Schema-/Host-Case oder Defaultport erzeugt falsche Dublette")
        check(StationURLIdentity("https://example.com/Stream")
              != StationURLIdentity("https://example.com/stream"),
              "Pfad wurde faelschlich casefolded")
        check(StationURLIdentity("https://example.com/a?Token=AbC")
              != StationURLIdentity("https://example.com/a?token=AbC"),
              "Query wurde faelschlich casefolded")
        check(StationURLIdentity("http://example.com/a")
              != StationURLIdentity("https://example.com/a"),
              "verschiedene Schemas wurden zusammengelegt")
    }

    private static func testLatestRequestWins() {
        var requests = LatestRequestGeneration()
        let first = requests.begin()
        let second = requests.begin()
        check(!requests.accepts(first), "alter Request blieb schreibberechtigt")
        check(requests.accepts(second), "neuester Request wurde abgewiesen")
        requests.invalidate()
        check(!requests.accepts(second), "abgebrochener Request blieb schreibberechtigt")
    }

    // Regression zum Review-Fund "`.m3u8` irgendwo in der URL umgeht die
    // Playlist-Erkennung": Die Einstufung darf NUR auf dem URL-Pfad beruhen —
    // Query und Host sind bei fremden Katalog-URLs freie Texte.
    private static func testNeedsResolutionClassifiesByPath() {
        func needs(_ s: String) -> Bool {
            guard let url = URL(string: s) else {
                check(false, "Test-URL unparsebar: \(s)")
                return false
            }
            return PlaylistResolver.needsResolution(url)
        }
        // Echte HLS-Pfade gehen direkt an VLC (kein Fetch).
        check(!needs("https://host/master.m3u8"), "HLS-Pfad wurde faelschlich gefetcht")
        check(!needs("https://host/master.m3u8?fallback=.pls"),
              "HLS-Pfad mit .pls-Query wurde faelschlich als Playlist eingestuft")
        // Der Bypass aus dem Review: .pls-Pfad mit ".m3u8" im Query-Koeder.
        check(needs("https://host/list.pls?hint=.m3u8"),
              ".pls-Playlist mit .m3u8-Query umging die Aufloesung")
        check(needs("https://host/list.m3u?x=.m3u8"),
              ".m3u-Playlist mit .m3u8-Query umging die Aufloesung")
        // Playlist-Marker ausserhalb des Pfads duerfen NICHT als Playlist gelten.
        check(!needs("https://radio.pls.example.com/stream"),
              "'.pls' im Hostnamen wurde als Playlist eingestuft")
        check(!needs("https://host/stream?list=.pls"),
              "'.pls' im Query wurde als Playlist eingestuft")
        // Bestehende Faelle bleiben erhalten.
        check(!needs("https://host/tunein-aac-hd-pls"),
              "Direktstream mit 'pls' im Namen wurde als Playlist eingestuft")
        check(needs("https://host/Tune.ashx?id=1"), "Tune.ashx wurde nicht aufgeloest")
        check(needs("https://host/pls/station"), "/pls-Pfad wurde nicht aufgeloest")
        check(needs("https://host/radio.m3u"), ".m3u-Endung wurde nicht aufgeloest")
        check(needs("https://host/radio.asx"), ".asx-Endung wurde nicht aufgeloest")
        check(needs("https://host/radio.xspf"), ".xspf-Endung wurde nicht aufgeloest")
    }

    private static func testXMLPlaylists() {
        let expected = "https://example.com/stream?user=x&token=y"
        for xml in [
            "<playlist xmlns=\"http://xspf.org/ns/0/\"><trackList><track><location>https://example.com/stream?user=x&amp;token=y</location></track></trackList></playlist>",
            "<ASX><ENTRY><REF HREF='https://example.com/stream?user=x&#38;token=y'/></ENTRY></ASX>",
            "<ASX VERSION='3.0'><REPEAT COUNT='2'><ENTRY><REF HREF='https://example.com/stream?user=x&#38;token=y'/></ENTRY></REPEAT></ASX>",
            "\u{FEFF}<asx><entry><ref href='https://example.com/stream?user=x&amp;token=y'/></entry></asx>",
            "<playlist><trackList><track><location><![CDATA[https://example.com/stream?user=x&token=y]]></location></track></trackList></playlist>"
        ] {
            check(PlaylistResolver.firstMediaURL(in: xml)?.absoluteString == expected,
                  "XML-Playlist verändert Stream-Query")
        }
        for xml in [
            "<playlist xmlns='http://xspf.org/ns/0/' xmlns:v='https://vendor.example/'><extension><v:location>https://example.com/metadata</v:location></extension><trackList><track><location>https://example.com/audio.mp3</location></track></trackList></playlist>",
            "<playlist xmlns='http://xspf.org/ns/0/'><location>https://example.com/source.xspf</location><trackList><track><location>https://example.com/audio.mp3</location></track></trackList></playlist>"
        ] {
            check(PlaylistResolver.firstMediaURL(in: xml)?.absoluteString == "https://example.com/audio.mp3", "XSPF-Metadaten wurden als Track verwendet")
        }
        check(PlaylistResolver.firstMediaURL(in: "<playlist xmlns='http://xspf.org/ns/0/'><trackList><track><location xmlns='https://vendor.example/'>https://example.com/not-a-track</location></track></trackList></playlist>") == nil, "Fremder Namespace wurde als XSPF-Media akzeptiert")
        check(PlaylistResolver.firstMediaURL(in: "<asx><ref href='https://example.com/metadata'/></asx>") == nil, "ASX-REF außerhalb ENTRY wurde als Media akzeptiert")
        for xml in ["<asx><repeat><ref href='https://example.com/metadata'/></repeat></asx>",
                    "<asx><repeat><entry xmlns='https://vendor.example/'><ref href='https://example.com/metadata'/></entry></repeat></asx>"] {
            check(PlaylistResolver.firstMediaURL(in: xml) == nil, "Ungültiger ASX-REPEAT-Pfad akzeptiert")
        }
        for encoding in [String.Encoding.utf16, .utf16BigEndian, .utf16LittleEndian, .utf32] {
            let unsafe = "<!DOCTYPE asx [<!ENTITY x 'https://example.com/stream'>]><asx><entry><ref href='&x;'/></entry></asx>"
            check(PlaylistResolver.firstMediaURL(in: unsafe.data(using: encoding)!) == nil,
                  "DTD-Sperre greift bei UTF-16/32 nicht")
        }
        check(PlaylistResolver.firstMediaURL(in: "<asx><ref href='file:///tmp/secret'/></asx>") == nil,
              "XML umgeht URL-Policy")
        check(PlaylistResolver.firstMediaURL(in: "<html><a href='https://example.com/'>Link</a></html>") == nil,
              "Beliebiger XML-Link wird als Stream verwendet")
        check(PlaylistResolver.firstMediaURL(in: "<!DOCTYPE playlist [<!ENTITY x SYSTEM 'file:///tmp/secret'>]><playlist><location>&x;</location></playlist>") == nil,
              "XML-Playlist erlaubt fremde Entity-Inhalte")
    }

    private static func testXMLResponseEncoding() async {
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [XMLResponseProtocol.self]
        let session = URLSession(configuration: config)
        defer { session.invalidateAndCancel() }
        for encoding in ["latin1", "utf8", "utf16", "utf16be", "utf16le"] {
            let resolved = await PlaylistResolver.resolve("https://fixture.invalid/\(encoding).asx", session: session)
            check(resolved?.absoluteString == "https://example.com/caf%C3%A9", "XML-Response wurde doppelt dekodiert: \(encoding)")
        }
    }

    // Der asynchrone Produktionspfad resolve() gegen lokale HTTP-Fixtures:
    // Klassifikation, Rekursion, Redirect, fail-closed bei unsicheren Zielen,
    // Binaerinhalt, Schleifen und Fetch-Fehlern. Kein Kontakt nach aussen.
    private static func testResolveAgainstLocalFixtures() async {
        guard let server = FixtureServer() else {
            check(false, "Fixture-Server startete nicht")
            return
        }
        defer { server.stop() }
        let base = "http://127.0.0.1:\(server.port)"
        let direct = "\(base)/direct.mp3"
        server.responses = [
            // Der Review-Bypass: .pls-Pfad, ".m3u8" nur im Query.
            "/list.pls?hint=.m3u8": .init(body: "[playlist]\nFile1=\(direct)\n"),
            "/plain.pls": .init(body: "[playlist]\nFile1=\(direct)\n"),
            "/nested.m3u": .init(body: "\(base)/plain.pls\n"),
            "/redirect.pls": .init(status: "302 Found",
                                   headers: ["Location: \(base)/plain.pls"], body: ""),
            "/missing.pls": .init(status: "404 Not Found", body: "\(direct)\n"),
            "/unavailable.pls": .init(status: "503 Service Unavailable", body: "[playlist]\nFile1=\(direct)\n"),
            "/partial.pls": .init(status: "206 Partial Content", body: "[playlist]\nFile1=\(direct)\n"),
            "/evil.pls": .init(body: "[playlist]\nFile1=file:///etc/passwd\n"),
            "/binary.pls": .init(body: "\u{01}\u{02}\u{03}kein-playlist-inhalt"),
            "/loop.m3u": .init(body: "\(base)/loop.m3u\n"),
            // Verschachtelungskette a->b->c->d->e (Tiefenlimit 3 muss greifen).
            "/a.m3u": .init(body: "\(base)/b.m3u\n"),
            "/b.m3u": .init(body: "\(base)/c.m3u\n"),
            "/c.m3u": .init(body: "\(base)/d.m3u\n"),
            "/d.m3u": .init(body: "\(base)/e.m3u\n"),
            "/e.m3u": .init(body: "\(direct)\n"),
            "/live.pls": .init(body: String(repeating: "x", count: 65536), continuesUntilCancelled: true),
        ]

        // check() nimmt eine synchrone Autoclosure -> Ergebnisse zuerst awaiten.
        let bypass = await PlaylistResolver.resolve("\(base)/list.pls?hint=.m3u8")
        check(bypass?.absoluteString == direct,
              ".pls mit .m3u8-Query wurde nicht zur Stream-URL aufgeloest (Bypass)")
        let plain = await PlaylistResolver.resolve("\(base)/plain.pls")
        check(plain?.absoluteString == direct, "einfache PLS-Playlist wurde nicht aufgeloest")
        let nested = await PlaylistResolver.resolve("\(base)/nested.m3u")
        check(nested?.absoluteString == direct,
              "verschachtelte Playlist wurde nicht rekursiv aufgeloest")
        let redirected = await PlaylistResolver.resolve("\(base)/redirect.pls")
        check(redirected?.absoluteString == direct, "Redirect auf Playlist wurde nicht verfolgt")
        for path in ["/missing.pls", "/unavailable.pls"] {
            let failed = await PlaylistResolver.resolve(base + path)
            check(failed == nil, "HTTP-Fehlerantwort wurde als gültige Playlist verwendet: \(path)")
        }
        let partial = await PlaylistResolver.resolve("\(base)/partial.pls")
        check(partial?.absoluteString == direct, "HTTP 206 wurde trotz gültiger Playlist verworfen")
        let directStream = await PlaylistResolver.resolve("\(base)/direct.mp3")
        check(directStream?.absoluteString == direct,
              "Direktstream ohne Playlist-Endung wurde nicht durchgereicht")
        let evil = await PlaylistResolver.resolve("\(base)/evil.pls")
        check(evil == nil, "Playlist mit lokalem file:-Ziel wurde nicht fail-closed verworfen")
        let binary = await PlaylistResolver.resolve("\(base)/binary.pls")
        check(binary == nil, "Binaerinhalt unter Playlist-Endung wurde nicht verworfen")
        let loop = await PlaylistResolver.resolve("\(base)/loop.m3u")
        check(loop == nil, "selbstreferenzielle Playlist wurde nicht verworfen")
        let tooDeep = await PlaylistResolver.resolve("\(base)/a.m3u")
        check(tooDeep == nil, "Verschachtelungstiefe > 3 wurde nicht verworfen")
        // Fetch-Fehler (Port 1 lehnt Verbindungen ab) => fail closed.
        let unreachable = await PlaylistResolver.resolve("http://127.0.0.1:1/x.pls")
        check(unreachable == nil, "Fetch-Fehler lieferte trotzdem eine URL")
        let limited = await PlaylistResolver.fetchHead(URL(string: "\(base)/live.pls")!)
        check(limited?.count == 65536, "Playlist-Limit überschritten")
        let closed = server.streamClosed
        let streamClosed = await withCheckedContinuation { continuation in
            DispatchQueue.global().async {
                continuation.resume(returning: closed.wait(timeout: .now() + 3) == .success)
            }
        }
        check(streamClosed,
              "Playlist-Verbindung läuft nach Erreichen des Limits weiter")
    }

    private static func testPreviewSwitchDoesNotStopReplacement() {
        var preview = PreviewSwitchCoordinator()
        guard case let .replace(first) = preview.toggle(stationID: "A") else {
            check(false, "erste Vorschau war kein Replace")
            return
        }
        guard case let .replace(second) = preview.toggle(stationID: "B") else {
            check(false, "Wechsel A -> B loeste Stop statt Replace aus")
            return
        }
        check(!preview.accepts(first, stationID: "A"), "spaete A-Antwort blieb gueltig")
        check(preview.accepts(second, stationID: "B"), "aktuelle B-Antwort wurde abgewiesen")
        guard case .stop = preview.toggle(stationID: "B") else {
            check(false, "zweiter Klick auf B stoppte die Vorschau nicht")
            return
        }
    }

    // Ablauf "Start, Stream endet von selbst, erneuter Start desselben Senders":
    // Nach dem Terminaluebergang muss der naechste Klick auf denselben Sender
    // wieder .replace liefern (frueher blieb der Koordinator auf dem beendeten
    // Sender stehen und der erste Klick lieferte .stop). Geprueft wird genau die
    // Methode, die PreviewPlayer.handleState() bei .ended/.stopped aufruft —
    // ein direkter stop() im Test wuerde die Verdrahtung nicht absichern.
    private static func testTerminalTransitionAllowsRestart() {
        var preview = PreviewSwitchCoordinator()
        guard case let .replace(generation) = preview.toggle(stationID: "A") else {
            check(false, "Start der Vorschau war kein Replace")
            return
        }
        // Bevor das Medium installiert ist, gehoert ein Terminalereignis noch zum alten Medium.
        check(!preview.finishTerminal(),
              "Terminalereignis vor Medieninstallation raeumte die laufende Vorschau ab")
        preview.mediaInstalled(generation: generation, stationID: "A")
        check(preview.finishTerminal(),
              "Streamende raeumte die installierte Vorschau nicht ab")
        check(!preview.finishTerminal(),
              "zweites Terminalereignis meldete erneut einen Aufraeumbedarf")
        guard case .replace = preview.toggle(stationID: "A") else {
            check(false, "Neustart desselben Senders nach Streamende lieferte kein Replace")
            return
        }

        // Wechsel A -> B: Altes Terminalereignis waehrend B noch laedt darf B nicht invalidieren.
        preview.mediaInstalled(generation: generation, stationID: "A")
        guard case let .replace(secondGen) = preview.toggle(stationID: "B") else {
            check(false, "Wechsel A -> B war kein Replace")
            return
        }
        check(!preview.finishTerminal(),
              "spaetes Terminalereignis waehrend B laedt invalidierte B")
        check(preview.accepts(secondGen, stationID: "B"),
              "Generation von B wurde durch spaetes Terminalereignis zerstoert")
    }

    // Regression zum Review-Fund "spaeter Fehler von A trifft B": Beim Wechsel
    // A -> B haengt A bis zur fertigen Aufloesung von B im gemeinsamen Player.
    // Erst wenn das Medium von B wirklich installiert ist, gehoeren Player-
    // Ereignisse zu B — sonst wuerde ein Fehler von A den Nachfolger als
    // gescheitert markieren und dessen Start verhindern.
    private static func testPlayerEventsBelongToInstalledMedium() {
        var preview = PreviewSwitchCoordinator()
        guard case let .replace(first) = preview.toggle(stationID: "A") else {
            check(false, "Start der Vorschau war kein Replace")
            return
        }
        preview.mediaInstalled(generation: first, stationID: "A")
        check(preview.hasInstalledMedia, "installiertes Medium wurde nicht vermerkt")

        guard case let .replace(second) = preview.toggle(stationID: "B") else {
            check(false, "Wechsel A -> B war kein Replace")
            return
        }
        check(!preview.hasInstalledMedia,
              "waehrend der Aufloesung von B galten Player-Ereignisse schon als B")
        // Spaete Installationsmeldung der ueberholten Generation von A: wirkungslos.
        check(!preview.mediaInstalled(generation: first, stationID: "A"),
              "ueberholte Generation durfte das Medium installieren")
        check(!preview.hasInstalledMedia, "ueberholte Generation setzte hasInstalledMedia")

        preview.mediaInstalled(generation: second, stationID: "B")
        check(preview.hasInstalledMedia, "Medium von B wurde nicht vermerkt")
    }
}

// Mini-HTTP-Server fuer die Playlist-Aufloesungs-Tests: liefert vorbereitete
// Antworten ausschliesslich auf 127.0.0.1 (kein Netz nach aussen). Die Tests
// fragen seriell an — eine einfache accept-Schleife auf einer Hintergrund-Queue
// genuegt. `responses` wird VOR der ersten Anfrage einmalig gesetzt.
final class FixtureServer: @unchecked Sendable {
    struct Response {
        var status = "200 OK"
        var headers: [String] = []
        var body = ""
        var continuesUntilCancelled = false
    }

    var responses: [String: Response] = [:]
    let port: UInt16
    let streamClosed = DispatchSemaphore(value: 0)

    private let fd: Int32
    private let queue = DispatchQueue(label: "review-harness.fixture-server")

    init?() {
        // Lokale Variable statt self.fd: In Closures darf self erst nach
        // vollstaendiger Initialisierung aller Member benutzt werden.
        let sock = socket(AF_INET, SOCK_STREAM, 0)
        guard sock >= 0 else { return nil }
        var yes: Int32 = 1
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, socklen_t(MemoryLayout<Int32>.size))
        var addr = sockaddr_in()
        addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        addr.sin_family = sa_family_t(AF_INET)
        addr.sin_port = 0                       // Port 0 = System waehlt freien Port
        addr.sin_addr.s_addr = inet_addr("127.0.0.1")
        let bound = withUnsafePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                bind(sock, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
            }
        }
        guard bound == 0, listen(sock, 16) == 0 else { close(sock); return nil }
        // Tatsaechlich zugewiesenen Port auslesen.
        var actual = sockaddr_in()
        var len = socklen_t(MemoryLayout<sockaddr_in>.size)
        let got = withUnsafeMutablePointer(to: &actual) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { getsockname(sock, $0, &len) }
        }
        guard got == 0 else { close(sock); return nil }
        fd = sock
        port = UInt16(bigEndian: actual.sin_port)
        queue.async { [self] in acceptLoop() }
    }

    func stop() { close(fd) }

    private func acceptLoop() {
        while true {
            let client = accept(fd, nil, nil)
            if client < 0 { return }            // Socket geschlossen -> Server-Ende
            handle(client)
        }
    }

    private func handle(_ client: Int32) {
        defer { close(client) }
        var noSignal: Int32 = 1
        setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &noSignal, socklen_t(MemoryLayout<Int32>.size))
        // Timeout, damit eine Verbindung ohne (vollstaendige) Anfrage die serielle
        // accept-Schleife nicht dauerhaft blockiert.
        var timeout = timeval(tv_sec: 5, tv_usec: 0)
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, socklen_t(MemoryLayout<timeval>.size))
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, socklen_t(MemoryLayout<timeval>.size))

        // Bis zum Ende der Request-Header lesen: TCP garantiert nicht, dass ein
        // einzelnes read() schon die ganze Request-Zeile liefert — ein Teil-Lesen
        // haette sonst sporadisch eine 404-Antwort erzeugt.
        let headerEnd = Data("\r\n\r\n".utf8)
        var raw = Data()
        var buf = [UInt8](repeating: 0, count: 4096)
        while raw.range(of: headerEnd) == nil && raw.count < 64 * 1024 {
            let n = read(client, &buf, buf.count)
            if n <= 0 { break }
            raw.append(contentsOf: buf[0..<n])
        }
        guard !raw.isEmpty,
              let request = String(data: raw, encoding: .utf8),
              let line = request.split(separator: "\r\n").first else { return }
        // Request-Line: "GET /pfad?query HTTP/1.1" -> Ziel inkl. Query matchen.
        let parts = line.split(separator: " ")
        let target = parts.count > 1 ? String(parts[1]) : ""
        let resp = responses[target]
            ?? Response(status: "404 Not Found", headers: [], body: "not found")
        var out = "HTTP/1.1 \(resp.status)\r\n"
        if !resp.continuesUntilCancelled { out += "Content-Length: \(resp.body.utf8.count)\r\n" }
        out += "Connection: close\r\n"
        for header in resp.headers { out += header + "\r\n" }
        out += "\r\n" + resp.body
        // Antwort in einer Schleife schreiben: write() darf weniger Bytes annehmen
        // als angeboten. Ein Teil-Schreiben haette die Playlist abgeschnitten
        // ausgeliefert und den Resolver-Test sporadisch rot gemacht.
        let bytes = Array(out.utf8)
        var sent = 0
        while sent < bytes.count {
            let written = bytes.withUnsafeBufferPointer {
                write(client, $0.baseAddress! + sent, bytes.count - sent)
            }
            if written <= 0 { break }
            sent += written
        }
        if resp.continuesUntilCancelled {
            let more = [UInt8](repeating: 120, count: 4096)
            let deadline = Date(timeIntervalSinceNow: 4)
            while Date() < deadline {
                if more.withUnsafeBytes({ write(client, $0.baseAddress!, $0.count) }) <= 0 {
                    streamClosed.signal()
                    return
                }
                Thread.sleep(forTimeInterval: 0.01)
            }
        }
    }
}

private final class FixtureCapacity: @unchecked Sendable {
    private let lock = NSLock()
    private var bytes = Recorder.minFreeBytes + 1
    func read() -> Int64 {
        lock.lock(); defer { lock.unlock() }
        return bytes
    }
    func set(_ value: Int64) {
        lock.lock(); defer { lock.unlock() }
        bytes = value
    }
}

private final class XMLResponseProtocol: URLProtocol {
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func startLoading() {
        let name = request.url!.deletingPathExtension().lastPathComponent
        let (encoding, byteEncoding): (String, String.Encoding)
        switch name {
        case "latin1": (encoding, byteEncoding) = ("ISO-8859-1", .isoLatin1)
        case "utf16": (encoding, byteEncoding) = ("UTF-16", .utf16)
        case "utf16be": (encoding, byteEncoding) = ("UTF-16BE", .utf16BigEndian)
        case "utf16le": (encoding, byteEncoding) = ("UTF-16LE", .utf16LittleEndian)
        default: (encoding, byteEncoding) = ("UTF-8", .utf8)
        }
        let xml = "<?xml version='1.0' encoding='\(encoding)'?><asx><entry><ref href='https://example.com/café'/></entry></asx>"
        let response = HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil,
                                      headerFields: ["Content-Type": "video/x-ms-asf"])!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        client?.urlProtocol(self, didLoad: xml.data(using: byteEncoding)!)
        client?.urlProtocolDidFinishLoading(self)
    }
    override func stopLoading() {}
}
