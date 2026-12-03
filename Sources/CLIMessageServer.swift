import CoreFoundation
import Foundation

@MainActor
final class CLIMessageServer {
    private let port: CFMessagePort

    init?(name: String = CLIPort.name, handler: @escaping @MainActor @Sendable (CLIRequest) -> [String: Any]) {
        let context = Handler(handler)
        // Der C-Aufruf übernimmt den Handler erst über den retain-Callback.
        defer { withExtendedLifetime(context) {} }
        var portContext = CFMessagePortContext(version: 0,
            info: Unmanaged.passUnretained(context).toOpaque(),
            retain: { info in
                guard let info else { return nil }
                _ = Unmanaged<Handler>.fromOpaque(info).retain()
                return info
            }, release: { info in
                if let info { Unmanaged<Handler>.fromOpaque(info).release() }
            }, copyDescription: nil)
        var shouldFreeInfo: DarwinBoolean = false
        guard let port = CFMessagePortCreateLocal(nil, name as CFString, { _, messageID, data, info in
            guard let data, let info, messageID == CLIPort.messageID, CFDataGetLength(data) <= CLIPort.requestLimit else { return nil }
            let callback = Unmanaged<Handler>.fromOpaque(info).takeUnretainedValue()
            let request = try? JSONDecoder().decode(CLIRequest.self, from: data as Data)
            // Der Port wird ausschließlich im Main Run Loop bedient.
            let reply = MainActor.assumeIsolated {
                let object: [String: Any] = if let request, request.isValid {
                    callback.handle(request)
                } else {
                    ["error": "invalid_request"]
                }
                return try? JSONSerialization.data(withJSONObject: object)
            }
            guard let reply else { return nil }
            let boundedReply = reply.count <= CLIPort.replyLimit ? reply : Data(#"{"error":"result_too_large"}"#.utf8)
            return Unmanaged.passRetained(boundedReply as CFData)
        }, &portContext, &shouldFreeInfo), !shouldFreeInfo.boolValue else { return nil }
        guard let source = CFMessagePortCreateRunLoopSource(nil, port, 0) else {
            CFMessagePortInvalidate(port)
            return nil
        }
        self.port = port
        CFRunLoopAddSource(CFRunLoopGetMain(), source, .commonModes)
    }

    func stop() { CFMessagePortInvalidate(port) }

    isolated deinit { CFMessagePortInvalidate(port) }

    private final class Handler: Sendable {
        let handle: @MainActor @Sendable (CLIRequest) -> [String: Any]
        init(_ handle: @escaping @MainActor @Sendable (CLIRequest) -> [String: Any]) { self.handle = handle }
    }
}
