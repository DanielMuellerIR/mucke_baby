import Foundation
import VLCKit

@main
struct PlayerHarness {
    static func check(_ value: Bool, _ message: String) {
        guard value else { fatalError(message) }
    }
    @MainActor
    static func waitFor(_ condition: () -> Bool) async {
        let deadline = ContinuousClock.now + .seconds(3)
        while ContinuousClock.now < deadline {
            if condition() { return }
            try? await Task.sleep(for: .milliseconds(5))
        }
        fatalError("Player-Fixture wurde nicht installiert")
    }
    static func drainEvents() async {
        await withCheckedContinuation { (continuation: CheckedContinuation<Void, Never>) in
            TestEvents.queue.async { continuation.resume() }
        }
    }
    @MainActor
    static func main() async {
        let defaultSuite = "MuckePlayerFixture-" + UUID().uuidString
        let defaults = UserDefaults(suiteName: defaultSuite)!
        defer { defaults.removePersistentDomain(forName: defaultSuite) }
        let audioRadio = RadioPlayer(reconnect: PlaybackReconnect(delays: [0.01]), preferences: defaults, observations: PlaybackObservations(fixedNetworkAvailability: true), deliverEvent: TestEvents.enqueue)
        let gainA = Station(name: "Quiet correction", url: "https://fixture.invalid/gain-a")
        let gainB = Station(name: "Loud correction", url: "https://fixture.invalid/gain-b")
        var audio = AudioConfiguration()
        audio.stationGainDB[gainA.id.uuidString] = -6
        audio.stationGainDB[gainB.id.uuidString] = 6
        audioRadio.configureAudio(audio); audioRadio.setVolume(0.5)
        audioRadio.play(gainA)
        await waitFor { audioRadio.currentStreamURL?.lastPathComponent == "gain-a" }
        let firstAudio = VLCMediaPlayer.latest!
        check(firstAudio.audio?.volume == 40 && abs(audioRadio.effectiveOutputVolume - 0.064) < 0.00001 && firstAudio.equalizer == nil, "Senderkorrektur oder neutraler EQ-Pfad falsch")
        audio.equalizerEnabled = true; audio.bands[5] = 6
        audioRadio.configureAudio(audio)
        check(VLCMediaPlayer.latest === firstAudio && abs((firstAudio.equalizer?.preAmplification ?? 0) - 6.0412) < 0.001
              && firstAudio.equalizer?.bands[5].amplification == 6, "Live-EQ ersetzt Player oder verliert Headroom")
        audioRadio.play(gainB)
        await waitFor { audioRadio.currentStreamURL?.lastPathComponent == "gain-b" }
        let secondAudio = VLCMediaPlayer.latest!
        check(secondAudio !== firstAudio && secondAudio.audio?.volume == 63
              && secondAudio.equalizer?.bands[5].amplification == 6, "Neue Playerinstanz erhält falsche Audioeinstellungen")
        secondAudio.state = .error; secondAudio.stateEvent()
        await waitFor { VLCMediaPlayer.latest !== secondAudio && audioRadio.currentStreamURL != nil }
        check(VLCMediaPlayer.latest.audio?.volume == 63 && abs((VLCMediaPlayer.latest.equalizer?.preAmplification ?? 0) - 6.0412) < 0.001,
              "Retry verliert Senderkorrektur oder Equalizer")
        audioRadio.setVolume(0)
        check(VLCMediaPlayer.latest.audio?.volume == 0 && audioRadio.effectiveOutputVolume == 0, "Stumm liefert Signal")
        audioRadio.setVolume(.nan)
        check(VLCMediaPlayer.latest.audio?.volume == 0, "Ungültige globale Lautstärke ist nicht stumm")
        audio.equalizerEnabled = false; audioRadio.configureAudio(audio)
        check(VLCMediaPlayer.latest.equalizer == nil, "Deaktivierter EQ bleibt im Audiopfad")
        audioRadio.stop()

        let radio = RadioPlayer(reconnect: PlaybackReconnect(delays: []), preferences: defaults, observations: PlaybackObservations(fixedNetworkAvailability: true), deliverEvent: TestEvents.enqueue)
        radio.play(Station(name: "A", url: "https://fixture.invalid/a"))
        await waitFor { radio.currentStreamURL?.lastPathComponent == "a" }
        check(radio.recognitionContext == nil, "Noch nicht spielender Stream bietet Erkennung an")
        let old = VLCMediaPlayer.latest!
        TestEvents.queue.suspend()
        old.timeEvent()
        old.state = .error
        old.stateEvent()
        radio.play(Station(name: "B", url: "https://fixture.invalid/b"))
        await waitFor { radio.currentStreamURL?.lastPathComponent == "b" }
        check(VLCMediaPlayer.latest !== old, "B verwendet noch die VLC-Instanz von A")
        TestEvents.queue.resume()
        await drainEvents()
        check(!radio.isPlaying && radio.isLoading, "A-Ereignis hat B als spielend markiert")
        VLCMediaPlayer.latest.timeEvent()
        await waitFor { radio.isPlaying }
        check(radio.recognitionContext?.stationID == radio.currentStation?.id, "Erkennung gehört nicht zur aktuellen Wiedergabe")
        radio.stop()
        check(radio.recognitionContext == nil, "Stop behält Erkennungskontext")

        let radioStopped = VLCMediaPlayer.latest!
        radio.play(Station(name: "Failure", url: "https://fixture.invalid/failure"))
        await waitFor { VLCMediaPlayer.latest !== radioStopped && radio.currentStreamURL != nil }
        let radioFailing = VLCMediaPlayer.latest!
        TestEvents.queue.suspend()
        radioFailing.state = .error
        radioFailing.stateEvent()
        radioFailing.state = .stopped
        radioFailing.stateEvent()
        TestEvents.queue.resume()
        await drainEvents()
        check(radio.statusText == String(localized: "Verbindung fehlgeschlagen. Bitte den Sender erneut starten.") && !radio.isPlaying && !radio.isLoading,
              "Spaeter Stopp hat den Hauptplayer-Fehler verdeckt")
        radio.stop()

        let clock = ReconnectClock()
        let retryPolicy = PlaybackReconnect(schedule: clock.schedule)
        let retryRadio = RadioPlayer(reconnect: retryPolicy, preferences: defaults, observations: PlaybackObservations(fixedNetworkAvailability: true), deliverEvent: TestEvents.enqueue)
        let retryStation = Station(name: "Retry", url: "https://fixture.invalid/retry")
        retryRadio.play(retryStation)
        await waitFor { retryRadio.currentStreamURL?.lastPathComponent == "retry" }
        var current = VLCMediaPlayer.latest!
        let firstTitle = ICYMetadataReader.latest.onTitle!
        await withCheckedContinuation { continuation in
            DispatchQueue.global().async {
                firstTitle("Fixture - Old title", Date())
                continuation.resume()
            }
        }
        await drainEvents()
        check(!retryRadio.nowPlayingTitle.isEmpty, "Titelfixture fehlt")
        current.state = .error; current.stateEvent()
        await drainEvents()
        check(retryRadio.isLoading && !retryRadio.isPlaying && retryRadio.currentStreamURL == nil && retryRadio.nowPlayingTitle.isEmpty,
              "Fehler hinterlässt aktive Seitenverbindung oder keinen bedienbaren Wartezustand")
        let pending = clock.events.last!
        retryRadio.stop(); pending.action(); clock.advance(100)
        await drainEvents()
        check(VLCMediaPlayer.latest === current && !retryRadio.isLoading && retryRadio.currentStreamURL == nil,
              "Stop während Wartezeit startet später erneut")
        retryRadio.play(retryStation)
        await waitFor { retryRadio.currentStreamURL != nil }
        current = VLCMediaPlayer.latest!
        let previousDelegate = current.delegate!
        let previousTitle = ICYMetadataReader.latest.onTitle!
        current.state = .ended; current.stateEvent(); await drainEvents()
        clock.advance(2)
        await waitFor { VLCMediaPlayer.latest !== current && retryRadio.currentStreamURL != nil }
        let restarted = VLCMediaPlayer.latest!
        TestEvents.queue.suspend()
        let delayedEvent = Notification(name: Notification.Name("previous attempt"), object: current)
        previousDelegate.mediaPlayerTimeChanged(delayedEvent)
        current.state = .error
        previousDelegate.mediaPlayerStateChanged(delayedEvent)
        previousTitle("Fixture - Delayed title", Date())
        TestEvents.queue.resume(); await drainEvents()
        check(!retryRadio.isPlaying && retryRadio.isLoading, "Alte Generation verändert Wiederverbindung")
        check(retryRadio.nowPlayingTitle.isEmpty, "Alter ICY-Titel verändert Wiederverbindung")
        restarted.timeEvent(); await waitFor { retryRadio.isPlaying }
        retryRadio.stop()
        let previous = VLCMediaPlayer.latest!
        retryRadio.play(Station(name: "Unsafe", url: "file:///tmp/untrusted.mp3"))
        clock.advance(100); await drainEvents()
        check(VLCMediaPlayer.latest === previous && retryRadio.currentStreamURL == nil && !retryRadio.isLoading,
              "Ungültige URL wird automatisch wiederholt oder an VLC übergeben")
        retryRadio.stop()

        let suite = "MuckeCaptureFixture-" + UUID().uuidString
        let preferences = UserDefaults(suiteName: suite)!
        defer { preferences.removePersistentDomain(forName: suite) }
        let recordingRadio = RadioPlayer(preferences: preferences, observations: PlaybackObservations(fixedNetworkAvailability: true), deliverEvent: TestEvents.enqueue)
        check(!recordingRadio.recordingRequested, "Aufnahme ist bei neuer Installation an")
        recordingRadio.play(Station(name: "Capture", url: "https://fixture.invalid/capture"))
        await waitFor { recordingRadio.currentStreamURL != nil }
        let capturePlayer = VLCMediaPlayer.latest!
        capturePlayer.timeEvent(); await drainEvents()
        let streamURL = recordingRadio.currentStreamURL
        recordingRadio.setRecordingRequested(true)
        recordingRadio.setRecordingRequested(false)
        check(VLCMediaPlayer.latest === capturePlayer && recordingRadio.currentStreamURL == streamURL && recordingRadio.isPlaying,
              "Aufnahmeschalter startet oder stoppt den Audioplayer")
        let changes = recordingRadio.recorder.changes
        check(changes.count == 2 && changes[0].0 && !changes[1].0, "Aufnahmepräferenz erreicht die Dateisenke nicht")
        recordingRadio.recorder.onCaptureState?(RecordingState(phase: .recording, revision: changes[0].1))
        check(recordingRadio.recordingState.phase != .recording, "Verspäteter aktiver Aufnahmestatus überholt Ausschalten")
        recordingRadio.setRecordingRequested(true)
        let startedAt = Date()
        recordingRadio.history.entries = [FixtureSongEntry(start: startedAt.addingTimeInterval(1000), station: "Other", end: startedAt.addingTimeInterval(1001))]
        recordingRadio.recorder.onCaptureState?(RecordingState(phase: .recording, revision: recordingRadio.recorder.changes.last!.1,
            streamID: recordingRadio.recorder.streamID, segmentID: UUID(), startedAt: startedAt, bytes: 1))
        check(recordingRadio.history.entries.last?.start == startedAt, "Alte fremde Verlaufzeit verschiebt neuen Aufnahmebeginn")
        let metadata = ICYMetadataReader.latest!, starts = metadata.startCount
        recordingRadio.recorder.onCaptureState?(RecordingState(phase: .needsStreamHeader,
            revision: recordingRadio.recorder.changes.last!.1, streamID: recordingRadio.recorder.streamID))
        check(metadata.startCount == starts + 1 && VLCMediaPlayer.latest === capturePlayer,
              "Containerheader ersetzen die Audiowiedergabe oder erneuern die Metadatenverbindung nicht")
        recordingRadio.stop()

        let metadataClock = ReconnectClock()
        let metadataPolicy = PlaybackReconnect(schedule: metadataClock.schedule)
        let metadataRadio = RadioPlayer(preferences: defaults, metadataReconnect: metadataPolicy, observations: PlaybackObservations(fixedNetworkAvailability: true), deliverEvent: TestEvents.enqueue)
        let metadataStation = Station(name: "Metadata", url: "https://fixture.invalid/metadata")
        metadataRadio.play(metadataStation); await waitFor { metadataRadio.currentStreamURL != nil }
        let audioPlayer = VLCMediaPlayer.latest!, metadataReader = ICYMetadataReader.latest!
        audioPlayer.timeEvent(); await drainEvents()
        metadataReader.audioAt?(Data([1]), Date(), 100); await drainEvents()
        metadataReader.onTitle?("Fixture - Before loss", Date())
        await drainEvents()
        let oldCompletion = metadataReader.completion!
        oldCompletion(Date()); await drainEvents()
        check(metadataRadio.isPlaying && metadataRadio.currentStreamURL != nil && metadataRadio.nowPlayingTitle.isEmpty && metadataRadio.metadataStatus != nil,
              "ICY-Ausfall stoppt Audio oder lässt unbemerkt einen alten Titel stehen")
        let firstStarts = metadataReader.startCount
        metadataClock.advance(2); await drainEvents()
        check(metadataReader.startCount == firstStarts + 1 && VLCMediaPlayer.latest === audioPlayer,
              "Nur ICY wird nicht unabhängig wiederverbunden")
        oldCompletion(Date()); await drainEvents()
        check(metadataPolicy.phase == .connecting, "Alter ICY-Abschluss beendet neue Verbindung")
        let receivedEnd = Date(timeIntervalSince1970: 1_700_000_000)
        metadataReader.lastAudioAt = receivedEnd
        metadataRadio.stop(); metadataClock.advance(100); await drainEvents()
        check(metadataRadio.history.closedAt == receivedEnd, "Stop verlängert den Verlauf über die letzte Empfangsgrenze")
        check(metadataReader.startCount == firstStarts + 1 && metadataRadio.currentStreamURL == nil,
              "Metadaten-Retry überholt manuellen Stop")
        metadataRadio.play(metadataStation); await waitFor { metadataRadio.currentStreamURL != nil }
        metadataRadio.prepareForSleep(); metadataRadio.stop(); metadataRadio.resumeAfterWake(); metadataClock.advance(100); await drainEvents()
        check(metadataRadio.currentStreamURL == nil && !metadataRadio.isLoading, "Aufwachen reaktiviert gestoppte Wiedergabe")
        metadataRadio.play(metadataStation); await waitFor { metadataRadio.currentStreamURL != nil }
        let beforeSleep = VLCMediaPlayer.latest!
        metadataRadio.prepareForSleep(); check(metadataRadio.currentStreamURL == nil, "Ruhezustand lässt Verbindung offen")
        metadataRadio.resumeAfterWake(); await waitFor { metadataRadio.currentStreamURL != nil && VLCMediaPlayer.latest !== beforeSleep }
        let afterWake = VLCMediaPlayer.latest!
        metadataRadio.resumeAfterWake(); await drainEvents()
        check(VLCMediaPlayer.latest === afterWake, "Doppeltes Aufwachereignis startet zweimal")
        metadataRadio.stop()

        var timerNow = 0.0
        let sleepTimer = SleepTimerController(now: { timerNow })
        let timerRetryClock = ReconnectClock()
        let timerRetry = PlaybackReconnect(delays: [2], schedule: timerRetryClock.schedule)
        let timedRadio = RadioPlayer(reconnect: timerRetry, preferences: preferences, sleepTimer: sleepTimer, observations: PlaybackObservations(fixedNetworkAvailability: true), deliverEvent: TestEvents.enqueue)
        preferences.set(0.4, forKey: "volume"); timedRadio.setVolume(0.4)
        timedRadio.play(metadataStation); await waitFor { timedRadio.currentStreamURL != nil }
        VLCMediaPlayer.latest.timeEvent(); await waitFor { timedRadio.isPlaying }
        check(sleepTimer.start(duration: 60), "Timer startet nicht")
        timerNow = 55; sleepTimer.refresh()
        check(VLCMediaPlayer.latest.audio?.volume == 32 && preferences.double(forKey: "volume") == 0.4,
              "Fade verändert persönliche Lautstärke oder kubischen VLC-Pegel falsch")
        let switchedStation = Station(id: UUID(), name: "Timed second station", url: "https://fixture.invalid/timed-second")
        timedRadio.play(switchedStation); await waitFor { timedRadio.currentStreamURL != nil && timedRadio.currentStation?.id == switchedStation.id }
        check(sleepTimer.remaining == 5 && VLCMediaPlayer.latest.audio?.volume == 32, "Senderwechsel verliert laufenden Timer/Fade")
        sleepTimer.extend(minutes: 15)
        check(sleepTimer.remaining == 905 && VLCMediaPlayer.latest.audio?.volume == 40, "Verlängern stellt Ausgabe nicht wieder her")
        sleepTimer.cancel();check(VLCMediaPlayer.latest.audio?.volume == 40, "Abbruch bleibt ausgeblendet")
        check(sleepTimer.start(duration: 60), "Timer erneut starten fehlgeschlagen")
        let beforeTimerRetry = VLCMediaPlayer.latest!
        beforeTimerRetry.state = .error;beforeTimerRetry.stateEvent()
        await waitFor { timedRadio.isLoading && timedRadio.currentStreamURL == nil }
        timerNow = 116;sleepTimer.refresh();timerRetryClock.advance(100);await drainEvents()
        check(VLCMediaPlayer.latest === beforeTimerRetry && timedRadio.currentStreamURL == nil && !timedRadio.isLoading,
              "Verspäteter Retry startet nach Timerablauf")
        timedRadio.play(metadataStation);await waitFor { timedRadio.currentStreamURL != nil }
        check(VLCMediaPlayer.latest.audio?.volume == 40 && sleepTimer.remaining == nil, "Manueller Neustart behält Fade oder Timer")
        check(sleepTimer.start(duration: 60), "Timer vor künstlichem Wake fehlgeschlagen")
        let beforeTimedSleep = VLCMediaPlayer.latest!
        timedRadio.prepareForSleep();timerNow = 200;timedRadio.resumeAfterWake();await drainEvents()
        check(VLCMediaPlayer.latest === beforeTimedSleep && timedRadio.currentStreamURL == nil && !timedRadio.isLoading,
              "Künstlich übersprungene Frist startet beim Wake erneut")
        timedRadio.play(metadataStation);await waitFor { timedRadio.currentStreamURL != nil }
        check(sleepTimer.start(duration: 60), "Timer vor Stop fehlgeschlagen")
        timedRadio.stop();check(sleepTimer.remaining == nil && preferences.double(forKey: "volume") == 0.4,
              "Manueller Stop erhält Timer oder verändert Präferenz")

        let preview = PreviewPlayer(deliverEvent: TestEvents.enqueue)
        preview.toggle(RBStation(stationuuid: "A", streamURL: "https://fixture.invalid/a"), volume: 0)
        await waitFor { VLCMediaPlayer.latest.media != nil }
        let previewOld = VLCMediaPlayer.latest!
        TestEvents.queue.suspend()
        previewOld.timeEvent()
        previewOld.state = .error
        previewOld.stateEvent()
        preview.toggle(RBStation(stationuuid: "B", streamURL: "https://fixture.invalid/b"), volume: 0)
        await waitFor { VLCMediaPlayer.latest !== previewOld && VLCMediaPlayer.latest.media != nil }
        TestEvents.queue.resume()
        await drainEvents()
        check(preview.isLoading && preview.currentID == "B", "A-Ereignis hat B-Vorschau veraendert")
        VLCMediaPlayer.latest.timeEvent()
        await waitFor { !preview.isLoading }
        preview.stop()

        let previewStopped = VLCMediaPlayer.latest!
        let failureStation = RBStation(stationuuid: "failure", streamURL: "https://fixture.invalid/failure")
        preview.toggle(failureStation, volume: 0)
        await waitFor { VLCMediaPlayer.latest !== previewStopped && VLCMediaPlayer.latest.media != nil }
        let failing = VLCMediaPlayer.latest!
        TestEvents.queue.suspend()
        failing.state = .error
        failing.stateEvent()
        failing.state = .stopped
        failing.stateEvent()
        TestEvents.queue.resume()
        await drainEvents()
        check(preview.failedID == "failure" && preview.currentID == nil && !preview.isLoading,
              "Spaeter Stopp hat den Vorschaufehler verdeckt")
        preview.toggle(failureStation, volume: 0)
        await waitFor { VLCMediaPlayer.latest !== failing && VLCMediaPlayer.latest.media != nil }
        VLCMediaPlayer.latest.timeEvent()
        await waitFor { !preview.isLoading }
        check(preview.failedID == nil && preview.currentID == "failure", "Neustart behaelt den alten Fehler")
        preview.stop()
        print("PlayerHarness: OK")
    }
}
