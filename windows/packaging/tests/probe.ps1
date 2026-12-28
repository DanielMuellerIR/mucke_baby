param(
    [Parameter(Mandatory)][string]$LauncherExe,
    [Parameter(Mandatory)][string]$Iscc,
    [string]$Cl = 'cl.exe'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$launcher = (Resolve-Path -LiteralPath $LauncherExe).Path
$isccExe = (Get-Command $Iscc).Source
$probeSource = Join-Path $PSScriptRoot 'probe.cpp'
$startupSource = Join-Path $PSScriptRoot '../../update/startup.cpp'
$iss = Join-Path $PSScriptRoot '../MuckeBaby.iss'
$id = 'MuckeBaby-AB-' + [Guid]::NewGuid().ToString('N').Substring(0, 10)
$root = Join-Path ([System.IO.Path]::GetTempPath()) $id
$install = Join-Path $root 'install'
$data = Join-Path $root 'data'
New-Item -ItemType Directory -Path $data -Force | Out-Null
$env:MUCKE_FIXTURE_DIR = $data
$uninstaller = Join-Path $install 'unins000.exe'
$flags = @('/SP-', '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART')
$installedLauncher = Join-Path $install 'MuckeBabyLauncher.exe'
$a = $null

function Require([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw $Message }
}

function Wait-Until([scriptblock]$Condition, [string]$Message) {
    $timer = [System.Diagnostics.Stopwatch]::StartNew()
    while (!( & $Condition)) {
        if ($timer.ElapsedMilliseconds -gt 15000) { throw $Message }
        Start-Sleep -Milliseconds 100
    }
}

function Build-Probe([int]$Number) {
    $runtime = Join-Path $root "runtime-$Number"
    New-Item -ItemType Directory -Path $runtime | Out-Null
    Push-Location $runtime
    try {
        $arguments = @('/nologo', '/std:c++17', '/EHsc', '/utf-8', '/MT', "/DPROBE_VERSION=$Number",
                       $probeSource, $startupSource, '/Fe:MuckeBaby.exe', '/link', '/SUBSYSTEM:WINDOWS', 'shell32.lib')
        & $Cl @arguments | Out-Host
        Require ($LASTEXITCODE -eq 0) "MSVC exit $LASTEXITCODE."
        Remove-Item -LiteralPath (Join-Path $runtime 'probe.obj'), (Join-Path $runtime 'startup.obj')
        Set-Content -LiteralPath (Join-Path $runtime 'locked.dll') -Value "runtime-$Number"
    } finally { Pop-Location }

    $probeLauncher = Join-Path $root "launcher-$Number.exe"
    Copy-Item -LiteralPath $launcher -Destination $probeLauncher
    $stream = [IO.File]::Open($probeLauncher, 'Append')
    try { $stream.WriteByte([byte]$Number) } finally { $stream.Dispose() }
    $version = "1.0.$Number"
    $inventory = Join-Path $root "runtime-$Number.inventory"
    $inventoryHash = & "$PSScriptRoot/../inventory.ps1" -Runtime $runtime -Launcher $probeLauncher `
        -Version $version -Destination $inventory
    $arguments = @("/DBuildVersion=$version", "/DRuntimeDir=$runtime", "/DLauncherExe=$probeLauncher",
                   "/DInventoryFile=$inventory", "/DInventoryHash=$inventoryHash",
                   "/DOutputDir=$root", "/DInstallName=$id", "/DDisplayName=$id", $iss)
    & $isccExe @arguments | Out-Host
    Require ($LASTEXITCODE -eq 0) "ISCC exit $LASTEXITCODE."
    return (Join-Path $root "$id-$version-windows-x64.exe")
}

function Install-Probe([string]$Installer, [int]$ExpectedCode = 0) {
    # Nur Setup abwarten. Der Starterhelfer muss bis nach dem App-Ende laufen.
    $result = Start-Process -FilePath $Installer -ArgumentList ($flags + ('/DIR="' + $install + '"')) -PassThru
    Require ($result.WaitForExit(60000)) 'Setup-Zeitlimit überschritten.'
    Require ($result.ExitCode -eq $ExpectedCode) "Installation exit $($result.ExitCode), expected $ExpectedCode."
}

function Installed-State() {
    return @(Get-Content -LiteralPath (Join-Path $install 'mucke-install.state'))
}

try {
    $installerA = Build-Probe 1
    $installerB = Build-Probe 2
    $installerC = Build-Probe 3
    # Ein absichtlich ungültiger Fingerabdruck scheitert vor jeder Signatur.
    # Unter dem endgültigen Namen darf dabei kein Setup zurückbleiben.
    $output = Join-Path $root 'publication'
    $parameters = @{
        RuntimeDir = Join-Path $root 'runtime-1'
        LauncherExe = $launcher
        OutputDir = $output
        Iscc = $isccExe
    }
    $builder = Join-Path $PSScriptRoot '../build-installer.ps1'
    $failed = $false
    try { & $builder @parameters -CertificateThumbprint 'invalid' | Out-Null }
    catch [System.Management.Automation.ParameterBindingException] { $failed = $true }
    Require ($failed -and !(Get-ChildItem -LiteralPath $output -Force)) 'Ungeprüftes Setup blieb nach Signierfehler zurück.'
    & $builder @parameters | Out-Null
    Require (@(Get-ChildItem -LiteralPath $output -Filter '*.exe').Count -eq 1) 'Erneuter Setup-Build fehlgeschlagen.'
    Install-Probe $installerA
    $slow = Join-Path $data 'slow-first-start'
    New-Item -ItemType File -Path $slow | Out-Null
    $first = Start-Process -FilePath $installedLauncher -PassThru
    Require ($first.WaitForExit(60000) -and $first.ExitCode -eq 42) 'Langsamer Erststart wurde unterbrochen.'
    Require ((Installed-State)[2] -eq '1.0.1' -and !(Installed-State)[1]) 'Erststart ohne Bestätigung verlor A.'
    Remove-Item -LiteralPath $slow
    $cli = Start-Process -FilePath $installedLauncher -ArgumentList 'find --name --data-dir' -PassThru -Wait
    Require ($cli.ExitCode -eq 0) 'Der Starter deutete den Suchtext als Pfadoption.'
    Install-Probe $installerA
    Require ((Installed-State)[2] -eq '1.0.1-retry-1') 'Dasselbe Setup reparierte den Erststart nicht in einem neuen Ordner.'
    # Ein unterscheidbarer, weiterhin ausführbarer voriger Starter.
    $stream = [IO.File]::Open($installedLauncher, 'Append')
    try { $stream.WriteByte(0) } finally { $stream.Dispose() }
    $originalLauncher = (Get-FileHash $installedLauncher).Hash
    $a = Start-Process -FilePath $installedLauncher -PassThru
    $recording = Join-Path $data 'recording.sample'
    $recordingStarted = { (Test-Path -LiteralPath $recording) -and (Installed-State)[1] -eq '1.0.1-retry-1' }
    Wait-Until $recordingStarted 'A wurde nicht bestätigt oder zeichnet nicht auf.'
    $before = (Get-Item -LiteralPath $recording).Length
    $stageLock = [System.IO.File]::Open((Join-Path $install 'mucke-install.lock'), 'Open', 'ReadWrite', 'None')
    try {
        Install-Probe $installerB 23
    } finally { $stageLock.Dispose() }
    $failedPackage = Join-Path $install 'versions\1.0.2\MuckeBaby.exe'
    Require (Test-Path -LiteralPath $failedPackage) 'Der präparierte Stage-Fehler hinterließ kein B-Paket.'
    $failedHash = (Get-FileHash -LiteralPath $failedPackage).Hash
    Require ((Installed-State)[1] -eq '1.0.1-retry-1' -and !(Installed-State)[2]) 'Fehlgeschlagenes B wurde vorbereitet.'
    Install-Probe $installerB
    Install-Probe $installerB 7
    Require ((Get-FileHash -LiteralPath $failedPackage).Hash -eq $failedHash) 'Der Neuversuch hat das erste B-Paket überschrieben.'
    Wait-Until { (Get-Item -LiteralPath $recording).Length -gt $before } 'Aufnahme A wurde unterbrochen.'
    $pendingB = !$a.HasExited -and (Installed-State)[1] -eq '1.0.1-retry-1' -and (Installed-State)[2] -eq '1.0.2-retry-1'
    Require $pendingB 'B ist noch nicht für die nächste Sitzung vorbereitet.'
    Start-Process -FilePath $installedLauncher -Wait
    Wait-Until { Test-Path -LiteralPath (Join-Path $data '1-raised') } 'Zweitstart erreichte A nicht.'
    Require (!(Test-Path -LiteralPath (Join-Path $data '2-started'))) 'B lief trotz laufendem A.'
    $blocked = Start-Process -FilePath $uninstaller -ArgumentList $flags -Wait -PassThru
    Require ($blocked.ExitCode -ne 0) 'Deinstallation wurde während A nicht blockiert.'

    Require ((Get-FileHash $installedLauncher).Hash -eq $originalLauncher) 'Laufender Starter wurde ersetzt.'
    New-Item -ItemType File -Path (Join-Path $data 'stop-recording') | Out-Null
    Require ($a.WaitForExit(15000)) 'A beendet sich nicht.'
    $original = (Get-FileHash -LiteralPath $recording).Hash
    Wait-Until { (Get-FileHash $installedLauncher).Hash -eq (Get-FileHash (Join-Path $root 'launcher-2.exe')).Hash } 'Starter B blieb veraltet.'
    $query = Start-Process -FilePath $installedLauncher -ArgumentList '--version' -Wait -PassThru
    Require ($query.ExitCode -eq 0 -and (Installed-State)[2] -eq '1.0.2-retry-1') 'Versionsabfrage verwarf B.'
    $oldA = Join-Path $install 'versions\1.0.1-retry-1'
    $receipt = Get-ChildItem (Join-Path $install 'versions') -Filter '1.0.1-retry-1-*.inventory'
    Require (@($receipt).Count -eq 1) 'Setup A hat kein eindeutiges Inventar hinterlegt.'
    $legacy = Join-Path $install 'versions\1.0.0'
    Copy-Item -LiteralPath $oldA -Destination $legacy -Recurse
    $protected = @()
    foreach ($number in 2..6) {
        $copy = Join-Path $install "versions\1.0.1-retry-$number"
        Copy-Item -LiteralPath $oldA -Destination $copy -Recurse
        $copyReceipt = Join-Path $receipt.DirectoryName $receipt.Name.Replace('1.0.1-retry-1-', "1.0.1-retry-$number-")
        Copy-Item -LiteralPath $receipt.FullName -Destination $copyReceipt
        $protected += $copy
        switch ($number) {
            2 { Set-Content -LiteralPath (Join-Path $copy 'foreign.txt') -Value 'fremd' }
            3 { Set-Content -LiteralPath (Join-Path $copy 'locked.dll') -Value 'verändert' }
            4 {
                Remove-Item -LiteralPath (Join-Path $copy 'locked.dll')
                New-Item -ItemType HardLink -Path (Join-Path $copy 'locked.dll') `
                    -Target (Join-Path $legacy 'locked.dll') | Out-Null
            }
            5 {
                Remove-Item -LiteralPath $copy -Recurse
                New-Item -ItemType Junction -Path $copy -Target $legacy | Out-Null
            }
            6 { Add-Content -LiteralPath $copyReceipt -Value 'verändert' }
        }
    }
    $mapped = Join-Path $install "versions\1.0.1-retry-7"
    Copy-Item -LiteralPath $oldA -Destination $mapped -Recurse
    Copy-Item -LiteralPath $receipt.FullName -Destination (Join-Path $receipt.DirectoryName $receipt.Name.Replace('1.0.1-retry-1-', '1.0.1-retry-7-'))
    $image = Start-Process -FilePath (Join-Path $mapped 'MuckeBaby.exe') -ArgumentList '--hold-mapped-image' -PassThru
    try {
        Wait-Until { Test-Path -LiteralPath (Join-Path $data 'mapped-image-ready') } 'Prüfprogramm hält kein ausführbares Abbild geöffnet.'
        $held = [IO.File]::Open((Join-Path $oldA 'locked.dll'), 'Open', 'Read', 'None')
        try {
            $b = Start-Process -FilePath $installedLauncher -Wait -PassThru
            Require ($b.ExitCode -eq 0 -and (Installed-State)[1] -eq '1.0.2-retry-1') 'B wurde nicht aktiviert.'
            Require (Test-Path -LiteralPath (Join-Path $oldA 'MuckeBaby.exe')) 'Belegtes A wurde teilweise entfernt.'
            Require ((Test-Path -LiteralPath (Join-Path $mapped 'locked.dll')) -and !$image.HasExited) 'Paket mit laufendem Programm wurde verändert.'
        } finally { $held.Dispose() }
    } finally {
        New-Item -ItemType File -Path (Join-Path $data 'release-mapped-image') -Force | Out-Null
        Require ($image.WaitForExit(15000)) 'Das Prüfprogramm für das offene Abbild wurde nicht beendet.'
    }
    Install-Probe $installerA 7
    Install-Probe $installerB 7

    $partial = Join-Path $install 'versions\1.0.3'
    New-Item -ItemType Directory -Path $partial | Out-Null
    $unknown = Join-Path $partial 'MuckeBaby.exe'
    Set-Content -LiteralPath $unknown -Value 'unowned fixture'
    $stream = [IO.File]::Open($installedLauncher, 'Append')
    try { $stream.WriteByte(1) } finally { $stream.Dispose() }
    $hold = Join-Path $data 'hold-second'
    New-Item -ItemType File -Path $hold | Out-Null
    $liveB = Start-Process -FilePath $installedLauncher -PassThru
    try {
        Wait-Until { Test-Path -LiteralPath (Join-Path $data 'second-ready') } 'B ist nicht bereit.'
        Install-Probe $installerC
    } finally {
        Remove-Item -LiteralPath $hold
        Require ($liveB.WaitForExit(15000)) 'B beendet sich nicht.'
    }
    Require (!(Test-Path -LiteralPath $oldA) -and !(Test-Path -LiteralPath $mapped)) 'Unverändertes und unbenutztes A blieb beim erneuten Versuch zurück.'
    Require (!(Test-Path -LiteralPath $receipt.FullName)) 'Inventar des entfernten Pakets blieb zurück.'
    Require (Test-Path -LiteralPath (Join-Path $legacy 'MuckeBaby.exe')) 'Altes Paket ohne Inventar wurde entfernt.'
    foreach ($folder in $protected) {
        Require (Test-Path -LiteralPath (Join-Path $folder 'MuckeBaby.exe')) "Geschütztes Paket wurde verändert: $folder"
    }
    Wait-Until { (Get-FileHash $installedLauncher).Hash -eq (Get-FileHash (Join-Path $root 'launcher-3.exe')).Hash } 'Starter C blieb veraltet.'
    Require ((Installed-State)[2] -eq '1.0.3-retry-1') 'Der abgebrochene Versuch blockierte C.'
    Require ((Get-Content -LiteralPath $unknown) -eq 'unowned fixture') 'Fremder Paketpfad wurde überschrieben.'
    $fallback = Start-Process -FilePath $installedLauncher -ArgumentList '--no-autoplay' -Wait -PassThru
    Require ($fallback.ExitCode -eq 0 -and (Installed-State)[1] -eq '1.0.2-retry-1') 'Rückfall auf B ist fehlgeschlagen.'
    Require ((Get-Item -LiteralPath (Join-Path $data '3-started')).Length -eq 1) 'C wurde nicht einmalig versucht.'
    Require ((Get-Item -LiteralPath (Join-Path $data '2-started')).Length -eq 3) 'B wurde nach C nicht neu gestartet.'
    Require ((Get-FileHash -LiteralPath $recording).Hash -eq $original) 'Update oder Rückfall hat die Aufnahme verändert.'

    New-Item -ItemType Directory -Path $oldA | Out-Null
    $recreated = Join-Path $oldA 'MuckeBaby.exe'
    Set-Content -LiteralPath $recreated -Value 'wiederbelegter Paketpfad'
    $foreign = Join-Path $install 'foreign.txt'
    Set-Content -LiteralPath $foreign -Value 'unowned'
    $result = Start-Process -FilePath $uninstaller -ArgumentList $flags -Wait -PassThru
    Require ($result.ExitCode -eq 0) 'Deinstallation fehlgeschlagen.'
    Require (!(Test-Path -LiteralPath $installedLauncher)) 'Starter blieb nach der Deinstallation zurück.'
    $preserved = (Test-Path -LiteralPath $foreign) -and (Get-Content -LiteralPath $unknown) -eq 'unowned fixture'
    $preserved = $preserved -and (Get-FileHash -LiteralPath $recording).Hash -eq $original
    Require (!(Test-Path -LiteralPath (Join-Path $install 'versions\1.0.2-retry-1'))) 'Das deinstallierte B blieb zurück.'
    Require ($preserved -and (Get-Content -LiteralPath $recreated) -eq 'wiederbelegter Paketpfad') 'Deinstallation hat fremde Dateien oder Aufnahmen verändert.'

    # Beide Helfer warten gleichzeitig. B darf C nach Ende von A nicht ersetzen.
    Install-Probe $installerA
    Remove-Item -LiteralPath (Join-Path $data 'stop-recording')
    $a = Start-Process -FilePath $installedLauncher -PassThru
    Wait-Until { (Installed-State)[1] -like '1.0.1*' } 'Neuer Testlauf A wurde nicht bestätigt.'
    Install-Probe $installerB
    Install-Probe $installerC
    New-Item -ItemType File -Path (Join-Path $data 'restart-when-stopped') | Out-Null
    New-Item -ItemType File -Path (Join-Path $data 'stop-recording') | Out-Null
    Require ($a.WaitForExit(15000) -and $a.ExitCode -eq 0) 'A konnte den Neustart nicht vorbereiten.'
    Wait-Until { Test-Path -LiteralPath (Join-Path $data 'restart-reached') } 'Neustart erreichte den Starter nach dem Tausch nicht.'
    Require ((Get-FileHash $installedLauncher).Hash -eq (Get-FileHash (Join-Path $root 'launcher-3.exe')).Hash) 'B hat den registrierten Starter C verdrängt.'
    Wait-Until { !(Get-Process MuckeBabyLauncher -ErrorAction SilentlyContinue | Where-Object Path -eq $installedLauncher) } 'Der Neustartstarter wurde nicht beendet.'
    $result = Start-Process -FilePath $uninstaller -ArgumentList $flags -Wait -PassThru
    Require ($result.ExitCode -eq 0 -and !(Test-Path -LiteralPath $installedLauncher)) 'Deinstallation nach überlappendem Starterwechsel fehlgeschlagen.'
    Write-Output 'A/B-Paketwechsel, sichere Versionsbereinigung, laufende Aufnahme, Wiederholung, Zweitstart, Rückfall und Deinstallation erfolgreich.'
} finally {
    if ($a -and !$a.HasExited) {
        New-Item -ItemType File -Path (Join-Path $data 'stop-recording') -Force | Out-Null
        $a.WaitForExit(15000) | Out-Null
    }
    if (Test-Path -LiteralPath $uninstaller) {
        Start-Process -FilePath $uninstaller -ArgumentList $flags -Wait
    }
    Remove-Item Env:MUCKE_FIXTURE_DIR -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $root -Recurse -Force
}
