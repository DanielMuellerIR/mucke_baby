# Visuelle Abnahme unter Windows 11

Das Prüfskript startet die gebaute Player-EXE für jede Auflösung in einem
frischen Profil. Die App rendert Beispieldaten und eine feste Folge
synthetischer Visualizer-Eingaben. Das Skript kontrolliert Bilder, logische
Größen, echte Pixelmaße und Spaltenbreiten. Es speichert die aufgelösten
Schriftfamilien und die gemessene Skalierung in `manifest.json`.

```powershell
.\windows\visual\capture.ps1 -Application C:\Pfad\mucke-baby.exe -Output C:\Pruefung\bilder
```

Der erste Lauf setzt die Windows-Anzeige auf 100 % voraus. Qt simuliert 100 %
und 150 % in getrennten Prozessen. Wähle für eine Prüfung mit der echten
Windows-Einstellung die gewünschte Skalierung in Windows und verwende
`-UseSystemScale -Scale 150`. Der Zielordner muss neu sein. Die temporären
Profile werden nach dem Lauf entfernt.

| Prüffall | Soll |
| --- | --- |
| Acht Zustände bei 100 und 150 % | Standard hell und dunkel, Acid Rave, Retro, Fanzine, GuitarAmp, Danish und Black MIDI, jeweils normales Fenster, Mindestfenster, Mini und Vollbild. Das ergibt 64 Grundbilder. |
| Grenzen bei 100, 125, 150 und 200 % | Bei 779 logischen Einheiten fehlt die Bühne, bei 780 ist sie 300 breit. Bei 1920 ist sie 520 breit. Mit ausgeblendetem Verlauf bleiben bei Breite 780 nur Sender und Bühne. |
| Systemskalierung | Auf beiden Seiten eines Monitorwechsels kontrollieren, auch von 100 zu 150 %. Fenstergröße, Schriften, Icons und Textränder beobachten. Bei 125 und 200 % die zusätzliche Windows-Textgröße in den Bedienungshilfen erhöhen und die tatsächlichen Dialoge prüfen. |
| Schrift und Sprache | Auf einem frischen PC Segoe UI für normale Schrift, Consolas für Black MIDI und Acid Rave, Georgia für Serifentitel und die mitgelieferte Zilla Slab für Fanzine prüfen. Deutsch und Englisch mit langen Sendernamen, Umlauten und Satzzeichen durchgehen. |
| Tastatur und Screenreader | Strg+K öffnet die Schnellauswahl mit Fokus im Suchfeld. Filter, Tab, Pfeiltasten, Eingabetaste und Esc bedienen. Strg+Alt+1 bis 5 starten belegte, aktive Sender. Strg+Plus oder Strg+Gleich, Strg+Minus und Strg+0 ändern die Schriftgröße und setzen sie zurück. Neustart bestätigt die gespeicherte Stufe. In Narrator und Accessibility Insights Namen, Rolle, Fokus und Aktion für Symbolschaltflächen, Listen und beide Lautstärkesteller prüfen. |
| Große Schrift | `-Zoom 5 -Language de` und zusätzlich `-Zoom -3 -Language en` aufnehmen. Bei 620 × 420 sowie beim Sprung 779 → 780 müssen Senderwahl, Transport, Verlauf und dessen Zusatzaktionen erreichbar bleiben. |
| Dialoge in 125 und 200 % | Senderkatalog, Importvorschau, EQ, Aufnahmeliste, Songexport und Update mit lokalem Testkanal öffnen. Titel, Fokusreihenfolge, Bestätigungen, Abbruch, Dialoggrößen und Bedienhinweise kontrollieren. |
| Audiozustände | Lokalen Teststream abspielen, Black MIDI und GuitarAmp beobachten. Aktive Wiedergabe, Pause, echte Stille, 0 % und Fremdton prüfen. Bewegung, Trägheit, Auslaufen und Wiederanlauf zusätzlich zum festen Vorschaubild beurteilen. |

`ui_visual_test.cpp` ist ein Qt-Test für die Schnellauswahl, deaktivierte
Schnellplätze, Zoomspeicherung, Fenstergrenzen, sichtbare Trefferflächen und
die 64 PNGs samt Manifest bei der jeweils gestarteten Skalierung. Er nutzt
temporäre Profile. Für Windows UI Automation, Monitorwechsel, Betriebssystem-
Textskalierung und Audio braucht es einen echten Windows-Lauf.

## UI Automation in der SSH-Sitzung

```powershell
powershell.exe -NoProfile -File .\windows\visual\uia-smoke.ps1 -Application C:\Pfad\mucke-baby.exe
powershell.exe -NoProfile -File .\windows\visual\uia-smoke.ps1 -Application C:\Pfad\mucke-baby.exe -Theme stack
```

Der Test prüft die installierbare App mit dem Windows-Qt-Backend in einem
temporären Profil. Er startet nur in einer unsichtbaren Window Station und
bedient Elemente ausschließlich über UI Automation im gestarteten Prozess.
Geprüft werden der Lautstärkesteller, die Schnellauswahl, Treffer und leere
Suche, Abbrechen und normales Beenden. `-Theme stack` prüft den gezeichneten
Drehregler. Fehlt der Qt-Provider im nichtinteraktiven Desktop, meldet der
Test die Stelle, an der er keine zugänglichen Elemente mehr findet.

## Vergleich mit macOS

Den Referenzlauf auf derselben Revision und in einem separaten Testkonto
durchführen. Die bestehenden Bilder unter `assets/screenshots` eignen sich
als Orientierung. Der Mac-Modus `MUCKE_SHOTS` fotografiert die Inhalte des
Hauptfensters. Seine Höhenuntergrenze bei gesetztem `MUCKE_SHOT_W` ist 620
Punkte. Für 620 × 420, Mini, Vollbild sowie die Grenzbreiten mit Höhe 420 die
Fenster im echten Lauf einstellen und deren Inhaltsflächen aufnehmen. Beim
Standardtheme sowohl Hell als auch Dunkel auswählen.

Erst Black MIDI, GuitarAmp und Standard gegenüberstellen. Gleiche
Sprache, generische Sender, Verlauf, Auswahl und Wiedergabephase verwenden.
Das Qt-Eingabemuster im Screenshot wird nur auf der Qt-Seite verwendet. Für
Instrumente mit identischen Eingaben beide Player am selben lokalen Stream
mit einer definierten PCM-Quelle und benannten Zeitpunkten vergleichen.

Spaltengrenzen, Leisten, Bedienelemente und Icons in logischen Einheiten
messen, mit einer ersten Toleranz von einer Einheit. Textgrundlinien,
Zeilenumbrüche, Farben, Texturen und Fokus separat vergleichen. Den
Fensterrahmen ausschneiden. Native Fensterknöpfe, Dateidialoge und
Textglättung dürfen abweichen. Sichtbare Restunterschiede zusammen mit
Ausschnitt, Aufwand und Auswirkung der Abnahme vorlegen. Bei abgeschnittenen
Befehlen, überlagerten Zielen oder verlorenen Bedienaktionen bleibt der Fall
offen. Nur von Daniel geprüfte Windows-Bilder als spätere Referenz verwenden.
