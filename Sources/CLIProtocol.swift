import CoreFoundation
import Foundation

struct CLIRequest: Codable {
    enum Operation: String, Codable { case name, group, play, currentTitle }
    let operation: Operation
    let value: String?

    var isValid: Bool {
        switch operation {
        case .name, .group: return value.map { !$0.isEmpty && $0.utf8.count <= 4096 } ?? false
        case .play: return value.flatMap(UUID.init(uuidString:)) != nil
        case .currentTitle: return value == nil
        }
    }
}

enum CLIPort {
    static var name: String { "de.danielmuller.macradio.cli.v1.\(geteuid())" }
    static let messageID: Int32 = 1
    static let requestLimit = 8192
    static let replyLimit = 4 * 1024 * 1024
}


enum CLITransportError: String, Error {
    case appUnavailable = "app_unavailable"
    case controlUnavailable = "control_unavailable"
}

extension CLIPort {
    static func send(_ bytes: Data, to name: String = CLIPort.name) throws -> Data {
        guard let port = CFMessagePortCreateRemote(nil, name as CFString) else { throw CLITransportError.appUnavailable }
        var reply: Unmanaged<CFData>?
        let result = CFMessagePortSendRequest(port, messageID, bytes as CFData, 1, 3, CFRunLoopMode.defaultMode.rawValue, &reply)
        guard result == kCFMessagePortSuccess, let response = reply?.takeRetainedValue(), CFDataGetLength(response) <= replyLimit else {
            throw CLITransportError.controlUnavailable
        }
        return response as Data
    }
}
