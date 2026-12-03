import Foundation

let usage = """
Usage: mucke-baby find --name QUERY
       mucke-baby find --group QUERY
       mucke-baby play STATION_ID
       mucke-baby current-title
"""

func write(_ data: Data, to output: FileHandle) {
    do { try output.write(contentsOf: data + Data([10])) }
    catch { exit(1) }
}

func fail(_ reason: String, status: Int32) -> Never {
    let data = try! JSONSerialization.data(withJSONObject: ["error": reason])
    try? FileHandle.standardError.write(contentsOf: data + Data([10]))
    exit(status)
}

// Geschlossene Pipes als Schreibfehler behandeln.
signal(SIGPIPE, SIG_IGN)
let args = Array(CommandLine.arguments.dropFirst())
let request: CLIRequest
switch args.first {
case "--help" where args.count == 1, "-h" where args.count == 1:
    write(Data(usage.utf8), to: .standardOutput)
    exit(0)
case "find" where args.count == 3 && ["--name", "--group"].contains(args[1]):
    request = CLIRequest(operation: args[1] == "--name" ? .name : .group, value: args[2])
case "play" where args.count == 2:
    request = CLIRequest(operation: .play, value: args[1])
case "current-title" where args.count == 1:
    request = CLIRequest(operation: .currentTitle, value: nil)
default:
    fail("invalid_arguments", status: 2)
}
guard request.isValid, let encoded = try? JSONEncoder().encode(request), encoded.count <= CLIPort.requestLimit else {
    fail("invalid_arguments", status: 2)
}
let bytes: Data
do { bytes = try CLIPort.send(encoded) }
catch let error as CLITransportError { fail(error.rawValue, status: 1) }
catch { fail(CLITransportError.controlUnavailable.rawValue, status: 1) }
guard let object = (try? JSONSerialization.jsonObject(with: bytes)) as? [String: Any] else {
    fail(CLITransportError.controlUnavailable.rawValue, status: 1)
}
if let error = object["error"] as? String { fail(error, status: 1) }
write(bytes, to: .standardOutput)
