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
    $launcher = Start-Process -FilePath "$install\MuckeBabyLauncher.exe" -ArgumentList $argsText -PassThru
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
