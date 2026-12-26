# Windows-Audioprüfungen

## Prozessgrenze und Wiedergabe

In einer aktiven Windows-Audiositzung mit sichtbarem Ausgabegerät die
Isolationsprobe in einem MSVC-x64-Terminal bauen und starten. Sie spielt
leise synthetische Töne ab. Die Positivkontrolle misst den späteren
Fremdton selbst. Danach muss der private Monitor Fremdton allein
still lassen, bei gleichzeitigem Fremdton nur den eigenen Ton sehen und
einen eigenen Kindprozess erfassen.

```powershell
cl /nologo /std:c++17 /EHsc /W4 /DWIN32_LEAN_AND_MEAN /DNOMINMAX windows\audio\processloopback.cpp windows\audio\tests\process_isolation.cpp /Fe:process_isolation.exe mmdevapi.lib ole32.lib winmm.lib
.\process_isolation.exe
```

`analysis_test.cpp` ist plattformunabhängig und braucht nur C++17.
`monitor_smoke.cpp` gegen das Produktziel `mucke-media` bauen und mit
dessen Qt- und VLC-DLLs starten. Der Smoke spielt eine lokal erzeugte
WAV-Datei in libVLC ab und misst am WASAPI-Adapter Pegel bei
100/50/10/0 %, Wiederherstellung des Pegels, EQ, Pause und deaktivierte
Analyse. Die WAV-Datei liegt in einem eigenen temporären Verzeichnis.

Für die Hardwareprüfung während der Wiedergabe zwischen Lautsprecher
und Kopfhörer umschalten und Windows in den Standby schicken. Die Anzeige
muss ohne fremde Signale den neuen Ausgang verfolgen, während der
Pause und bei inaktiver Bühne ruhen und nach dem Aufwachen wieder
zum eigenen Audio passen. Dieselben Schritte für die Sendervorschau
und ein minimiertes Fenster wiederholen.

## Decoderfreigabe für Zeitversatz

`linux/tests/timeshift_pcm.cpp` gegen dasselbe `mucke-media` und
dieselbe libVLC 3 wie die Windows-App bauen. Im separaten Prüfbuild
`MUCKE_WINDOWS_PCM_PROOF_BUILD=1` für `decoderprofile.cpp` definieren.
Der Prüfbuild testet die Kandidatenprofile des Prüftreibers mit dem
Produktionspuffer. Die Test-EXE in eine
isolierte Kopie des zu prüfenden Pakets neben die Windows-App und ihre
DLLs legen. Den Hash von `libvlc.dll`, `libvlccore.dll` und den mitgelieferten
VLC-Plugins dokumentieren.

```powershell
Set-Location $PcmPackage
$files = Get-Item libvlc.dll, libvlccore.dll
$files += Get-ChildItem plugins -Recurse -File -Filter *.dll
$files | Sort-Object FullName | ForEach-Object {
    [PSCustomObject]@{
        Path = Resolve-Path -Relative $_.FullName
        SHA256 = (Get-FileHash $_.FullName -Algorithm SHA256).Hash
    }
} | ConvertTo-Json
```

Der vorhandene Prüftreiber erzeugt MP3- und AAC-LC-Fixtures mit FFmpeg
oder liest vorhandene Fixtures mit `--fixtures`. Er dekodiert jede Datei
direkt und vergleicht mit dem Produktionspuffer, vom erwarteten Sample
bis zum Ende. Die Grenzen sind dieselbe Samplezahl, maximal ein LSB
Abweichung pro Sample und gültige Zeit- und Titelgrenzen. Auch
abgelehnte Formate und der erste Einstieg in den gefüllten Livepuffer
werden geprüft.

```text
python3 linux/tests/timeshift_verify.py --no-build --binary <Test-EXE-oder-Adapter> --work <Testordner>/seek --windows-decoder-corrections --windows-cbr-only
python3 linux/tests/timeshift_verify.py --no-build --binary <Test-EXE-oder-Adapter> --work <Testordner>/initial --windows-decoder-corrections --windows-cbr-only --initial-live --target 0
```

`--windows-decoder-corrections` wählt den Windows-Kandidaten mit zwei
MP3-Korrekturframes auch bei 32 und 16 kHz. `--windows-cbr-only` verlangt
die Ablehnung von MP3-Fixtures mit wechselnder Frame-Bitrate, darunter
eine Fixture mit Bitratenwechsel nach Freigabe des Livepuffers.

Python und FFmpeg können auf einem separaten Testrechner laufen. Dann
übergibt ein lokaler Adapter `--version` oder die Argumente
`input output modus demux ...` an die Windows-EXE. Der Adapter überträgt
die Eingabedatei in einen eigenen Testordner und kopiert nach erfolgreicher
Dekodierung sowohl `output` als auch `output.json` zurück. Er reicht
den Windows-Exitcode unverändert weiter. Exitcode 11 bezeichnet vom
Produktionspuffer abgelehnte Fixtures.

Geprüft mit libVLC 3.0.24 Vetinari für Windows x64, Paketidentität siehe
`windows/vlc-profile.cmake`. Beide Durchläufe zusammen ergaben 55 erfolgreiche
PCM-Vergleiche mit höchstens einem LSB Abweichung und 18 erwartete Ablehnungen.
Freigegeben sind MP3 mit konstanter Bitrate bei 16, 22,05, 24, 32, 44,1 und
48 kHz sowie AAC-LC bei 32, 44,1 und 48 kHz. Bei geänderten Binärdateien
die komplette Matrix vor einer neuen Freigabe wiederholen.
