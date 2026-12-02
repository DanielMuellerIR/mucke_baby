import AppKit
import AppIntents

/// Registriert Kurzbefehle und startet bei Bedarf den isolierten Screenshotlauf.
final class MuckeAppDelegate: NSObject, NSApplicationDelegate {
    private var cliServer: CLIMessageServer?

    func applicationDidFinishLaunching(_ notification: Notification) {
        try? TimeshiftSegments.cleanupAbandoned(root: TimeshiftSegments.defaultRoot)
        cliServer = CLIMessageServer { request in
            let services = RadioServices.shared
            return CLICommands(radio: services.commands, groups: services.store.groups).execute(request)
        }
        RadioShortcuts.updateAppShortcutParameters()
        ScreenshotDebug.runIfRequested()
    }
    func applicationWillTerminate(_ notification: Notification) {
        cliServer?.stop()
        ScreenshotDebug.restorePreferences()
    }
}
