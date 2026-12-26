import Foundation

// Datenmodell eines Radiosenders.
// `id` ist stabil (wird einmal vergeben und in stations.json gespeichert),
// damit Favorit/zuletzt-gespielt zuverlaessig referenziert werden koennen.
struct Station: Identifiable, Codable, Equatable, Hashable {
    var id: UUID = UUID()
    var name: String
    var url: String
    var enabled: Bool = true   // entspricht "Show in list" (inc) aus Radio++
    var favorite: Bool = false
    var radioBrowserID: UUID?

    init(id: UUID = UUID(), name: String, url: String, enabled: Bool = true, favorite: Bool = false,
         radioBrowserID: UUID? = nil) {
        self.id = id
        self.name = name
        self.url = url
        self.enabled = enabled
        self.favorite = favorite
        self.radioBrowserID = radioBrowserID
    }

    // Toleranter Decoder: fehlende Felder in handgepflegten stations.json
    // brechen das Laden nicht ab, sondern bekommen sinnvolle Defaults.
    enum CodingKeys: String, CodingKey { case id, name, url, enabled, favorite, radioBrowserID }
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = (try? c.decode(UUID.self, forKey: .id)) ?? UUID()
        name = try c.decode(String.self, forKey: .name)
        url = try c.decode(String.self, forKey: .url)
        enabled = (try? c.decode(Bool.self, forKey: .enabled)) ?? true
        favorite = (try? c.decode(Bool.self, forKey: .favorite)) ?? false
        radioBrowserID = try? c.decode(UUID.self, forKey: .radioBrowserID)
    }
}

// Eintrag aus der gebuendelten Seed-Datei (seed-stations.json).
// Hat keine id — die wird beim erstmaligen Import vergeben.
struct SeedStation: Decodable {
    let name: String
    let url: String
    var enabled: Bool = true
    var favorite: Bool = false
    var radioBrowserID: UUID?

    enum CodingKeys: String, CodingKey { case name, url, enabled, favorite, radioBrowserID }
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        name = try c.decode(String.self, forKey: .name)
        url = try c.decode(String.self, forKey: .url)
        enabled = (try? c.decode(Bool.self, forKey: .enabled)) ?? true
        favorite = (try? c.decode(Bool.self, forKey: .favorite)) ?? false
        radioBrowserID = try? c.decode(UUID.self, forKey: .radioBrowserID)
    }

    func toStation() -> Station {
        Station(name: name, url: url, enabled: enabled, favorite: favorite, radioBrowserID: radioBrowserID)
    }
}

// App-Version an einer Stelle. Wird auch in der Info.plist gespiegelt.
enum AppInfo {
    static let version = "1.10.25"
    static let streamUserAgent = "MuckeBaby/\(version)"
}

enum JSONFileRecovery {
    // Eine fehlende Datei oder eine erfolgreiche Quarantäne erlaubt einen Neustand.
    // Lese- und Sicherungsfehler werden weitergegeben.
    static func load<Value: Decodable>(_ type: Value.Type, from url: URL,
                                       decoder: JSONDecoder = JSONDecoder(),
                                       onQuarantine: () -> Void = {}) throws -> Value? {
        try loadSnapshot(type, from: url, decoder: decoder, onQuarantine: onQuarantine)?.value
    }

    static func loadSnapshot<Value: Decodable>(_ type: Value.Type, from url: URL,
                                               decoder: JSONDecoder = JSONDecoder(),
                                               validate: (Data) throws -> Void = { _ in },
                                               onQuarantine: () -> Void = {}) throws -> (value: Value, data: Data)? {
        let data: Data
        do {
            data = try Data(contentsOf: url)
        } catch let error as CocoaError where error.code == .fileReadNoSuchFile {
            return nil
        }
        try validate(data)
        do {
            return (try decoder.decode(type, from: data), data)
        } catch {
            let date = ISO8601DateFormatter().string(from: Date()).prefix(10)
            let backup = url.appendingPathExtension("broken-\(date)-\(UUID().uuidString)")
            try FileManager.default.moveItem(at: url, to: backup)
            onQuarantine()
            return nil
        }
    }
}

/// Verschiebt einmalig den alten Daten-Ordner „MacRadio" auf den neuen Namen „MuckeBaby"
/// (im jeweiligen Basis-Verzeichnis: Application Support bzw. Music), damit beim Umbenennen
/// keine Sender/Verlauf/Aufnahmen verloren gehen. Idempotent: läuft nur, wenn der alte Ordner
/// existiert und der neue noch nicht — danach No-Op. (Bundle-ID/EXE bleiben aus Kontinuität.)
func migrateLegacyAppDir(in base: FileManager.SearchPathDirectory) {
    let fm = FileManager.default
    guard let root = fm.urls(for: base, in: .userDomainMask).first else { return }
    let oldURL = root.appendingPathComponent("MacRadio", isDirectory: true)
    let newURL = root.appendingPathComponent("MuckeBaby", isDirectory: true)
    if fm.fileExists(atPath: oldURL.path), !fm.fileExists(atPath: newURL.path) {
        try? fm.moveItem(at: oldURL, to: newURL)
    }
}
