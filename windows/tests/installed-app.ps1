#requires -Version 7.2
# Nur unter einem getrennten Windows-Testkonto ohne vorhandene Installation ausführen.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Setup)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$Setup = (Resolve-Path -LiteralPath $Setup).Path
foreach ($path in @('HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\MuckeBaby.Windows_is1',
                    'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\MuckeBaby.Windows_is1',
                    "$env:LOCALAPPDATA\Programs\MuckeBaby",
                    "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\Mucke, Baby!.lnk")) {
    if (Test-Path -LiteralPath $path) { throw 'Vorhandene Installation oder Verknüpfung. Eigenes Testkonto verwenden.' }
}
$work = Join-Path ([IO.Path]::GetTempPath()) ("Mucke Test ü " + [guid]::NewGuid().ToString('N'))
$install = "$work\App"
$flags = @('/SP-', '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART')
$uninstall = "$install\unins000.exe"
$launcher = $null
$original = $env:PATH
New-Item $work -ItemType Directory | Out-Null
try {
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($name in 'QT_PLUGIN_PATH','QT_QPA_PLATFORM_PLUGIN_PATH','VLC_PLUGIN_PATH') {
        if ([Environment]::GetEnvironmentVariable($name)) { throw "Unerwartete Umgebung: $name" }
    }
    $result = Start-Process -FilePath $Setup -ArgumentList ($flags + ('/DIR="' + $install + '"')) -PassThru -Wait
    if ($result.ExitCode -ne 0 -or !(Test-Path -LiteralPath $uninstall)) { throw "Setup-Fehler $($result.ExitCode)" }
    $argsText = '--data-dir "{0}\data" --cache-dir "{0}\cache" --recordings-dir "{0}\music" --state-file "{0}\state.json" --no-autoplay --quit-after 15000' -f $work
    $starter = "$install\MuckeBabyLauncher.exe"
    $pending = [IO.File]::ReadAllLines("$install\mucke-install.state")[2]
    $query = Start-Process -FilePath $starter -ArgumentList '--version' -RedirectStandardOutput "$work\version.txt" -PassThru -Wait
    if ($query.ExitCode -or !$pending -or (Get-Content "$work\version.txt") -ne "MuckeBaby $pending" -or
        [IO.File]::ReadAllLines("$install\mucke-install.state")[2] -ne $pending) {
        throw 'Versionsausgabe fehlt oder Versionsabfrage hat den Erststart verbraucht.'
    }
    $invalid = Start-Process -FilePath $starter -ArgumentList '--volume 101' -Wait -PassThru
    if ($invalid.ExitCode -ne 2 -or [IO.File]::ReadAllLines("$install\mucke-install.state")[2] -ne $pending) {
        throw 'Ungültige Lautstärke hat den Erststart verbraucht.'
    }
    # Direkter Start über einen möglichen Taskleisten-Pin. Auch ohne Fenster
    # muss die App über den Starter laufen und die Deinstallation sperren.
    $direct = "$install\versions\$pending\MuckeBaby.exe"
    $pin = Start-Process -FilePath $direct -ArgumentList ("--no-window " + $argsText.Replace("15000", "8000")) -PassThru
    if (!$pin.WaitForExit(5000) -or $pin.ExitCode) { throw 'Direktstart erreichte den Starter nicht.' }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 150
        if ($timer.Elapsed.TotalSeconds -gt 12) { throw 'Keine Bestätigung des Starts ohne Fenster.' }
    } until ([IO.File]::ReadAllLines("$install\mucke-install.state")[1] -eq $pending -and (Test-Path "$work\state.json"))
    $hiddenApp = Get-Process -Id (Get-Content "$work\state.json" -Raw | ConvertFrom-Json).pid
    foreach ($command in '--status', '--pause', '--stop') {
        $relay = Start-Process -FilePath $starter -WorkingDirectory $work -ArgumentList "--data-dir data $command" `
            -RedirectStandardOutput "$work\reply.json" -PassThru -Wait
        if ($relay.ExitCode -or ($command -eq '--status' -and
            (Get-Content "$work\reply.json" -Raw | ConvertFrom-Json).pid -ne $hiddenApp.Id)) {
            throw "Steuerung des installierten Profils fehlgeschlagen: $command"
        }
    }
    $missing = Start-Process -FilePath $starter -WorkingDirectory $work -ArgumentList '--data-dir other --status' -PassThru -Wait
    if (!$missing.ExitCode -or (Test-Path "$work\other")) { throw 'Fremdes Profil wurde geöffnet.' }
    $info = Start-Process -FilePath $starter -WorkingDirectory $work -ArgumentList '--data-dir other --version' `
        -RedirectStandardOutput "$work\version.txt" -PassThru -Wait
    if ($info.ExitCode -or (Get-Content "$work\version.txt") -ne "MuckeBaby $pending" -or (Test-Path "$work\other")) {
        throw 'Versionsabfrage bei laufender App fehlgeschlagen.'
    }
    $blocked = Start-Process -FilePath $uninstall -ArgumentList $flags -Wait -PassThru
    if (!$blocked.ExitCode -or !$hiddenApp.WaitForExit(20000)) { throw 'Installationssperre oder Beenden fehlgeschlagen.' }
    $shots = Start-Process -FilePath $direct -WorkingDirectory $work -ArgumentList '--screenshots state.json' -PassThru -Wait
    if (!$shots.ExitCode) { throw 'Screenshot-Aufruf meldet Erfolg trotz blockiertem Ziel.' }
    Remove-Item -LiteralPath "$work\state.json"
    $launcher = Start-Process -FilePath $starter -ArgumentList $argsText -PassThru
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 200
        if ($launcher.HasExited -or $timer.Elapsed.TotalSeconds -gt 30) { throw 'Keine Startbestätigung.' }
        $state = [IO.File]::ReadAllLines("$install\mucke-install.state")
    } until ($state[1] -and (Test-Path "$work\state.json"))
    $app = Get-Content "$work\state.json" -Raw | ConvertFrom-Json
    $dir = "$install\versions\$($state[1])"
    $process = Get-Process -Id $app.pid
    if ($process.Path -ne "$dir\MuckeBaby.exe" -or $app.recordRequested -or $app.recordActive) {
        throw 'Falscher Prozess oder unerwartete Aufnahme.'
    }
    $loaded = $process.Modules
    foreach ($dll in 'Qt6Core.dll','Qt6Widgets.dll','Qt6Network.dll','qwindows.dll','libvlc.dll','libvlccore.dll') {
        $paths = @($loaded | Where-Object ModuleName -eq $dll | ForEach-Object FileName)
        if ($paths.Count -ne 1 -or !$paths[0].StartsWith("$dir\", [StringComparison]::OrdinalIgnoreCase)) {
            throw "Bibliothek fehlt oder stammt nicht aus dem Paket: $dll"
        }
    }
    $seed = Get-Content "$PSScriptRoot\..\..\Resources\seed-stations.example.json" -Raw | ConvertFrom-Json
    $library = Get-Content "$work\data\library.json" -Raw | ConvertFrom-Json
    if ($seed.Count -ne $library.stations.Count -or (Compare-Object $seed $library.stations -Property name,url)) {
        throw 'Installierte Stationen stimmen nicht mit der öffentlichen Senderliste überein.'
    }
    & "$dir\mucke-baby.exe" --data-dir "$work\data" current-title
    if ($LASTEXITCODE) { throw 'Steuerung der installierten App fehlgeschlagen.' }
    if (!$launcher.WaitForExit(30000) -or $launcher.ExitCode) { throw 'Fehler beim regulären Beenden.' }
    $result = Start-Process -FilePath $uninstall -ArgumentList $flags -Wait -PassThru
    if ($result.ExitCode -or (Test-Path "$install\MuckeBabyLauncher.exe") -or !(Test-Path "$work\data\library.json")) {
        throw 'Deinstallation oder Datenerhalt fehlgeschlagen.'
    }
    Write-Output "Installation und erster Start $($app.version), Paket-DLLs, öffentliche Liste, CLI und Deinstallation geprüft."
} finally {
    $env:PATH = $original
    if ($launcher -and !$launcher.HasExited) { [void]$launcher.WaitForExit(50000) }
    if (Test-Path -LiteralPath $uninstall) {
        Start-Process -FilePath $uninstall -ArgumentList $flags -Wait
    }
    if (!(Test-Path -LiteralPath $uninstall)) { Remove-Item -LiteralPath $work -Recurse -Force }
}
