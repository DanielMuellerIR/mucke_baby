param(
    [Parameter(Mandatory = $true)][string]$AppExe,
    [Parameter(Mandatory = $true)][string]$CliExe
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$AppExe = (Resolve-Path -LiteralPath $AppExe).ProviderPath
$CliExe = (Resolve-Path -LiteralPath $CliExe).ProviderPath
$Utf8 = [System.Text.UTF8Encoding]::new($false, $true)
$Root = Join-Path ([System.IO.Path]::GetTempPath()) "Mucke CLI $([Guid]::NewGuid().ToString('N'))"
$Processes = [System.Collections.Generic.List[object]]::new()
$CreatedRoot = $false
$Live = '10000000-0000-4000-8000-0000000000a1'
$Disabled = '10000000-0000-4000-8000-000000000002'
$Station = "Bj$([char]0x00F6)rk Radio"
$Group = "Sp$([char]0x00E4)t"

function Assert-Test($Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}

function Start-Captured([string]$Exe, [string[]]$Arguments) {
    # ProcessStartInfo.ArgumentList fehlt im mit Windows gelieferten PowerShell 5.1.
    $Quoted = foreach ($Item in $Arguments) {
        '"' + ($Item -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
    }
    $Info = [System.Diagnostics.ProcessStartInfo]::new($Exe, ($Quoted -join ' '))
    $Info.UseShellExecute = $false
    $Info.CreateNoWindow = $true
    $Info.RedirectStandardOutput = $true
    $Info.RedirectStandardError = $true
    $Info.StandardOutputEncoding = $Utf8
    $Info.StandardErrorEncoding = $Utf8
    $Process = [System.Diagnostics.Process]::Start($Info)
    @{
        Process = $Process
        Output = $Process.StandardOutput.ReadToEndAsync()
        Error = $Process.StandardError.ReadToEndAsync()
    }
}

function Invoke-Cli([string]$DataDir, [string[]]$Command, [int]$ExitCode = 0) {
    $Call = Start-Captured -Exe $CliExe -Arguments (@('--data-dir', $DataDir) + $Command)
    try {
        Assert-Test ($Call.Process.WaitForExit(7000)) "CLI-Zeitlimit bei $($Command[0])"
        $Output = $Call.Output.Result
        $Errors = $Call.Error.Result
        Assert-Test ($Call.Process.ExitCode -eq $ExitCode) (
            "CLI $($Command[0]) Exit $($Call.Process.ExitCode) statt $ExitCode. stdout=$Output stderr=$Errors"
        )
        if ($ExitCode -eq 0) {
            Assert-Test ($Errors -eq '') "CLI $($Command[0]) schreibt trotz Erfolg auf stderr"
            return ConvertFrom-Json -InputObject $Output
        }
        Assert-Test ($Output -eq '') "CLI $($Command[0]) schreibt trotz Fehler auf stdout"
        return ConvertFrom-Json -InputObject $Errors
    } finally {
        if (-not $Call.Process.HasExited) { $Call.Process.Kill(); $Call.Process.WaitForExit() }
        $Call.Process.Dispose()
    }
}

function Start-Profile([string]$Name, [bool]$Record, [string]$StationName, [string]$Url) {
    $Data = Join-Path $Root "$Name data"
    $Cache = Join-Path $Root "$Name cache"
    $Recordings = Join-Path $Root "$Name recordings"
    $State = Join-Path $Root "$Name state.json"
    New-Item -ItemType Directory -Path $Data, $Cache, $Recordings | Out-Null
    $Library = @{
        format = 'mucke-baby-windows-library'
        formatVersion = 1
        bookmarks = @()
        stations = @(
            @{ id = $Live; name = $StationName; url = $Url; enabled = $true }
            @{ id = $Disabled; name = "$StationName Archiv"; url = "$Url/archive"; enabled = $false }
        )
        groups = @(@{ id = '20000000-0000-4000-8000-000000000001'; name = $Group; stationIDs = @($Live, $Disabled) })
    } | ConvertTo-Json -Depth 6
    [System.IO.File]::WriteAllText((Join-Path $Data 'library.json'), $Library, $Utf8)
    [System.IO.File]::WriteAllText((Join-Path $Data 'settings.json'),
        (@{ recordingEnabled = $Record; updateChecks = $false } | ConvertTo-Json), $Utf8)
    $Run = Start-Captured -Exe $AppExe -Arguments @(
        '--data-dir', $Data, '--cache-dir', $Cache, '--recordings-dir', $Recordings,
        '--no-autoplay', '--no-window', '--state-file', $State, '--quit-after', '25000'
    )
    $Processes.Add($Run)
    @{ Data = $Data; State = $State; Recordings = $Recordings; Run = $Run }
}

function Wait-State($Instance, [scriptblock]$Ready, [string]$Description) {
    $Timer = [System.Diagnostics.Stopwatch]::StartNew()
    do {
        $Run = $Instance.Run
        if ($Run.Process.HasExited) { throw "App vorzeitig beendet. stderr=$($Run.Error.Result)" }
        if (Test-Path -LiteralPath $Instance.State) {
            $State = ConvertFrom-Json -InputObject ([System.IO.File]::ReadAllText($Instance.State, $Utf8))
            if (& $Ready $State) { return }
        }
        Start-Sleep -Milliseconds 75
    } while ($Timer.ElapsedMilliseconds -lt 10000)
    throw $Description
}

$Loopback = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
try {
    New-Item -ItemType Directory -Path $Root | Out-Null
    $CreatedRoot = $true
    $Absent = Join-Path $Root 'absent'
    Assert-Test ((Invoke-Cli $Absent @('current-title') 1).error -eq 'app_unavailable') 'Fehlende App'
    Assert-Test ((Invoke-Cli $Absent @('volume', '101') 2).error -eq 'invalid_arguments') 'Ungueltige Lautstaerke'
    Assert-Test ((Invoke-Cli $Absent @('find', '--name', ('x' * 4097)) 2).error -eq 'invalid_arguments') 'Zu lange Suchanfrage'

    $Loopback.Start()
    $Url = "http://127.0.0.1:$($Loopback.LocalEndpoint.Port)/live"
    $Locked = Start-Profile -Name 'locked' -Record $true -StationName $Station -Url $Url
    $Open = Start-Profile -Name 'open' -Record $false -StationName 'Andere Station' -Url $Url
    Wait-State $Locked { param($State) $State.state -eq 'stopped' -and $State.recordRequested } 'Aufnahmeprofil startet nicht'
    Wait-State $Open { param($State) $State.state -eq 'stopped' -and -not $State.recordRequested } 'Spielprofil startet nicht'

    $LockedStations = (Invoke-Cli $Locked.Data @('find', '--name', "BJ$([char]0x00D6)RK")).stations
    $ByGroup = (Invoke-Cli $Locked.Data @('find', '--group', "SP$([char]0x00C4)T")).stations
    $OpenStations = (Invoke-Cli $Open.Data @('find', '--group', $Group)).stations
    Assert-Test ($LockedStations.Count -eq 2 -and $LockedStations[0].name -ceq $Station) 'UTF-8-Suche'
    Assert-Test ($ByGroup.Count -eq 2 -and $ByGroup[0].groups[0] -ceq $Group) 'Gruppensuche'
    Assert-Test ($OpenStations.Count -eq 2 -and $OpenStations[0].name -ceq 'Andere Station') 'Profiltrennung'
    Assert-Test ($LockedStations[0].enabled -and -not $LockedStations[1].enabled) 'Deaktivierter Sender'
    Assert-Test ((Invoke-Cli $Locked.Data @('current-title')).title -eq $null) 'Leerer Titel'
    Assert-Test ((Invoke-Cli $Locked.Data @('bookmark-current-title') 1).error -eq 'no_title') 'Merken ohne Titel'
    Assert-Test ((Invoke-Cli $Open.Data @('play', $Disabled) 1).error -eq 'station_unavailable') 'Deaktivierte Station abspielen'
    Assert-Test ((Invoke-Cli $Locked.Data @('play', $Live) 1).error -eq 'recording_enabled') 'Aufnahmesperre'
    Assert-Test (-not $Loopback.Pending()) 'Wiedergabe wurde trotz Aufnahmesperre verbunden'

    $Loopback.Stop()
    Assert-Test ((Invoke-Cli $Open.Data @('play', $Live.ToUpperInvariant())).station_id -ceq $Live) 'Wiedergabe angenommen'
    Wait-State $Open { param($State) $State.stationID -ceq $Live } 'Senderwechsel fehlt im App-Zustand'
    Assert-Test ((Invoke-Cli $Open.Data @('volume', '37.5')).volume -eq 38) 'Lautstaerke angenommen'
    Assert-Test ((Invoke-Cli $Open.Data @('stop')).stopped) 'Stop angenommen'
    Wait-State $Open { param($State) $State.state -eq 'stopped' -and $State.volume -eq 38 } 'Stop oder Lautstaerke fehlt im App-Zustand'
    Assert-Test (-not (Get-ChildItem -LiteralPath $Locked.Recordings -Recurse -File -Force | Where-Object Name -ne '.mucke-recording.lock')) 'Unerwartete Aufnahme'

    foreach ($Run in $Processes) {
        Assert-Test ($Run.Process.WaitForExit(30000)) 'App beendet sich nach --quit-after nicht'
        Assert-Test ($Run.Process.ExitCode -eq 0) "App beendet sich mit Exit $($Run.Process.ExitCode). stderr=$($Run.Error.Result)"
    }
    Assert-Test ((Invoke-Cli $Open.Data @('current-title') 1).error -eq 'app_unavailable') 'Pipe nach App-Ende'
    Write-Output 'Windows-App und Konsole: Exitcodes, UTF-8, getrennte Profile, Aufnahmesperre, Wiedergabeannahme, Lautstaerke und Stop OK.'
} finally {
    $Loopback.Stop()
    foreach ($Run in $Processes) {
        if (-not $Run.Process.HasExited) { $Run.Process.Kill(); $Run.Process.WaitForExit() }
        $Run.Process.Dispose()
    }
    if ($CreatedRoot) {
        Remove-Item -LiteralPath $Root -Recurse -Force
    }
}
