# Integrationstest für den Windows-Updatedialog

Der Test verwendet den normalen Qt-Dialog und die produktiven Feed-, HTTPS-,
Download- und Dateiprüfungen. Das Testziel ersetzt nur den fest eingebauten
Feed-Endpunkt und öffentlichen Schlüssel durch Loopback und einen je Lauf
erzeugten Ed25519-Schlüssel. Der Testprozess vertraut der kurzlebigen
TLS-Test-CA über seine eigene Qt-Konfiguration mit aktiver Peerprüfung.
Der Windows-Zertifikatsspeicher wird nicht verändert.

Die Probe benötigt die Windows-x64-Testziele als QtTest-Anwendung und
MSVC-Markerprogramm. Beide verwenden den normalen C++17-Build.
`updatedialog_integration.cpp` lädt den echten Dialog aus
`../updatedialog.cpp`, das Testziel linkt `updatefeed_fixture.cpp` und
`../../packaging/installstate.cpp`. Qt braucht Core, Widgets, Network, Test,
die Schannel- und Offscreen-Plugins sowie libsodium. Das Markerprogramm ist
eine in sich geschlossene Win32-Konsolenanwendung.

Der Server bindet ausschließlich `127.0.0.1:443`. Für den Test muss dieser
Port frei sein, weil der Dialog HTTPS mit Standardport verlangt. Python
verwendet nur die Standardbibliothek und ruft das vorhandene OpenSSL auf.

```powershell
python windows/update/tests/run-local-dialog.py `
    --dialog C:\build\windows_update_dialog_test.exe `
    --marker C:\build\windows_update_setup_marker.exe `
    --qt-bin C:\Qt\6.12.1\msvc2022_64\bin `
    --qt-plugins C:\Qt\6.12.1\msvc2022_64\plugins `
    --openssl 'C:\Program Files\Git\usr\bin\openssl.exe'
```

Der Test prüft die Anzeige eines signierten Feeds, „Später“ ohne Download,
den Download über eine erlaubte Weiterleitung und den Aufruf des geprüften
Installers mit den vorgesehenen Argumenten. Das Markerprogramm bestätigt
die gewünschte Version nur in der temporären Einrichtungsstruktur. Eine
falsche Signatur und eine fehlende vertrauenswürdige CA verhindern bereits
das Angebot. Ein Installationspaket gleicher Länge mit verändertem SHA-256
wird heruntergeladen und verworfen. Die Probe wertet den Dialogstatus,
den Installationszustand, die Markerdatei und die HTTP-Aufrufe aus.

Ein Prozessabbruch mitten im Download prüft, dass der nächste Updatecheck
die unvollständige Datei wieder entfernt.

Der Test startet auch Setup, beendet den Qt-Prozess und lässt erst danach
das Markerprogramm fortfahren. Ein zweiter Appstart muss dessen
Installationszustand erkennen und den zurückgelassenen Download entfernen.
