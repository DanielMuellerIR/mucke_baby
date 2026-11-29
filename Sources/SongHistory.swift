import Foundation

// Ein empfangener Titel: Sender, Roh-Text (ICY), aufgeteilt in Interpret/Titel,
// plus Start/Ende. `end == nil` => laeuft gerade noch.
struct SongEntry: Identifiable, Codable, Equatable, Sendable {
    var id = UUID()
    var station: String
    var raw: String
    var artist: String?
    var title: String?
    var start: Date
    var end: Date?
    // true => Sammel-Platzhalter fuer den laufenden Mitschnitt (kein echter
    // ICY-Titel). Optional, damit eine alte verlauf.json ohne dieses Feld weiter laedt.
    var placeholder: Bool? = nil
    var sessionID: UUID? = nil
    var recognition: SongRecognition? = nil

    var isPlaceholder: Bool { placeholder == true }

    // ICY liefert meist "Interpret - Titel". Sauber auftrennen, sonst alles als Titel.
    static func split(_ s: String) -> (artist: String?, title: String?) {
        let t = s.trimmingCharacters(in: .whitespacesAndNewlines)
        if let r = t.range(of: " - ") {
            let a = String(t[..<r.lowerBound]).trimmingCharacters(in: .whitespaces)
            let b = String(t[r.upperBound...]).trimmingCharacters(in: .whitespaces)
            return (a.isEmpty ? nil : a, b.isEmpty ? nil : b)
        }
        return (nil, t.isEmpty ? nil : t)
    }
}

// Führt den Empfangsverlauf. Zeitversatz verändert weder diese Intervalle noch Dateien.
// Beim Songwechsel/Senderwechsel/Stop wird der laufende Eintrag mit Endzeit
// geschlossen. Persistiert nach Application Support, ueberlebt Neustarts.
@MainActor
final class SongHistory: ObservableObject {
    @Published private(set) var entries: [SongEntry] = []

    private let fileURL: URL
    private var canPersist = true
    private let maxEntries = 2000
    // Aufraeum-Schwellen fuer kurze Eintraege (ICY-Glitches, Jingles, kurz
    // angespielte Sender / Mitschnitte). Stand 2026-06-07.
    private let shortImmediate: TimeInterval = 5    // < 5 s: sofort beim Schliessen weg
    private let shortLaunchQuit: TimeInterval = 20  // < 20 s: bei Start und Beenden weg

    init(directory: URL? = nil) {
        let dir: URL
        if let directory { dir = directory }
        else {
            migrateLegacyAppDir(in: .applicationSupportDirectory)
            dir = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
                .appendingPathComponent("MuckeBaby", isDirectory: true)
        }
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        fileURL = dir.appendingPathComponent("verlauf.json")
        load()
    }

    // Neue Now-Playing-Info verarbeiten. Gleicher Titel/Sender wie der offene
    // Eintrag -> ignorieren. Sonst alten schliessen + neuen oeffnen.
    func note(station: String, raw: String, at date: Date = Date(), sessionID: UUID? = nil) {
        let text = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        if let last = entries.last, last.end == nil,
           last.station == station, last.raw == text, last.sessionID == sessionID {
            return  // selber Song laeuft weiter
        }
        // Offenen Eintrag schliessen und dabei alle Fragmente
        // < 5 s weg — auch einen Mitschnitt-Platzhalter, dessen erster echter Titel
        // quasi sofort kam (bei Titel-Sendern keine 0-Sekunden-"Mitschnitt"-Zeile).
        // Deckte der Platzhalter eine echte titel-lose Luecke (>= 5 s) ab, bleibt er.
        closeEnd(at: date)
        let (artist, title) = SongEntry.split(text)
        let entry = SongEntry(station: station, raw: text, artist: artist, title: title, start: date, sessionID: sessionID)
        entries.append(entry)
        removeShort(shortImmediate)
        if entries.count > maxEntries { entries.removeFirst(entries.count - maxEntries) }
        save()
    }

    // Platzhalter-Eintrag fuer eine Mitschnitt-Session oeffnen. Deckt die Zeit
    // vom Senderstart bis zum ersten echten ICY-Titel ab. Ohne ihn waere der
    // Mitschnitt von Sendern OHNE Songtitel (z.B. Hirschmilch/opus) nicht ueber den
    // Verlauf erreichbar (Export haengt am Verlauf-Eintrag). `at` deckt sich mit dem
    // Recorder-Clip-Start, damit der Export-Offset stimmt. Kommt spaeter ein echter
    // Titel, schliesst `note()` den Platzhalter und legt normale Eintraege zusaetzlich an.
    func beginSession(station: String, at date: Date = Date(), sessionID: UUID? = nil) {
        finishCurrent(at: date, pruningBelow: shortImmediate)
        entries.append(SongEntry(station: station, raw: "Mitschnitt", start: date, placeholder: true, sessionID: sessionID))
        if entries.count > maxEntries { entries.removeFirst(entries.count - maxEntries) }
        save()
    }

    // Laufenden Eintrag mit Endzeit versehen (Stop/Senderwechsel/Songwechsel) und
    // anschliessend alle geschlossenen Fragmente < 5 s entfernen ("sofort nach Ende
    // des Mitschnitts"). Laufende (offene) Eintraege bleiben unangetastet.
    func closeCurrent(at date: Date = Date()) {
        if finishCurrent(at: date, pruningBelow: shortImmediate) { save() }
    }

    @discardableResult
    private func closeEnd(at date: Date) -> Bool {
        guard let i = entries.indices.last, entries[i].end == nil else { return false }
        entries[i].end = date
        return true
    }

    @discardableResult
    private func finishCurrent(at date: Date, pruningBelow maxSeconds: TimeInterval) -> Bool {
        let closed = closeEnd(at: date)
        return removeShort(maxSeconds) || closed
    }

    // Bei Start UND Beenden aufrufen: alle geschlossenen Eintraege < 20 s entfernen
    // (raeumt auch Altbestand kurzer Mitschnitte nachtraeglich weg).
    func pruneOnLaunchOrQuit() {
        if removeShort(shortLaunchQuit) { save() }
    }

    // Geschlossene Eintraege kuerzer als `maxSeconds` aus der Liste werfen.
    // Offene (laufende) Eintraege nie. Gibt zurueck, ob etwas entfernt wurde.
    @discardableResult
    private func removeShort(_ maxSeconds: TimeInterval) -> Bool {
        func isShort(_ entry: SongEntry) -> Bool {
            guard let end = entry.end else { return false }
            return end.timeIntervalSince(entry.start) < maxSeconds
        }
        var retained: [SongEntry] = []
        retained.reserveCapacity(entries.count)
        for entry in entries {
            // Vor dem Kürzen verbinden, damit auch eine kurze Fortsetzung zählt.
            // Altzeilen ohne Session-ID können zu verschiedenen Clips gehören.
            var continuation: Int?
            if let sessionID = entry.sessionID, !entry.isPlaceholder {
                for index in retained.indices.reversed() {
                    let previous = retained[index]
                    guard previous.sessionID == sessionID, previous.station == entry.station,
                          !previous.isPlaceholder, let end = previous.end,
                          (end...end.addingTimeInterval(shortLaunchQuit)).contains(entry.start) else { break }
                    if previous.raw == entry.raw, previous.recognition == entry.recognition {
                        continuation = index
                        break
                    }
                    if !isShort(previous) { break }
                }
            }
            if let continuation {
                retained[continuation].end = entry.end
                retained.removeSubrange((continuation + 1)..<retained.count)
            } else {
                retained.append(entry)
            }
        }
        retained.removeAll(where: isShort)
        guard retained.count != entries.count else { return false }
        entries = retained
        return true
    }

    func clear() {
        entries.removeAll()
        save()
    }

    // Eintraege entfernen, deren Ende (bzw. Start) vor `cutoff` liegt.
    func remove(olderThan cutoff: Date) {
        let before = entries.count
        entries.removeAll { ($0.end ?? $0.start) < cutoff }
        if entries.count != before { save() }
    }

    // MARK: - Persistenz

    private func load() {
        do {
            entries = try JSONFileRecovery.load([SongEntry].self, from: fileURL, decoder: .iso) ?? []
        } catch {
            canPersist = false
            return
        }
        // Beim Start war evtl. ein Eintrag noch offen -> schliessen, damit kein
        // ueber Tage "laufender" Song stehen bleibt.
        if finishCurrent(at: Date(), pruningBelow: shortLaunchQuit) { save() }
    }

    private func save() {
        guard canPersist else { return }
        guard let data = try? JSONEncoder.isoPretty.encode(entries) else { return }
        try? data.write(to: fileURL, options: .atomic)
    }
}

// ISO-8601-Datums-Coder (alphabetisch sortierbar, eindeutig).
extension JSONDecoder {
    static var iso: JSONDecoder {
        let d = JSONDecoder(); d.dateDecodingStrategy = .iso8601; return d
    }
}
extension JSONEncoder {
    static var isoPretty: JSONEncoder {
        let e = JSONEncoder()
        e.dateEncodingStrategy = .iso8601
        e.outputFormatting = [.prettyPrinted, .sortedKeys]
        return e
    }
}
