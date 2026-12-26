[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Application,
    [Parameter(Mandatory)][string]$Output,
    [ValidateSet(100, 125, 150, 200)][int[]]$Scale = @(100, 150),
    [ValidateSet("de", "en")][string]$Language = "en",
    [ValidateRange(-3, 5)][int]$Zoom = 0,
    [switch]$UseSystemScale
)
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
if ($UseSystemScale -and $Scale.Count -ne 1) {
    throw "Pass one expected Windows display scale with -UseSystemScale -Scale."
}
$applicationPath = (Resolve-Path -LiteralPath $Application).ProviderPath
$outputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
New-Item -ItemType Directory -Path $outputPath | Out-Null
$settings = @{
    autostart = "none"; updateChecks = $false; recordingEnabled = $false
    timeshiftEnabled = $false; language = $Language; uiZoom = $Zoom
} | ConvertTo-Json
$themes = @("schlicht-light", "schlicht-dark", "acid", "retro", "fanzine", "stack", "danish", "midi")
$views = @("normal", "narrow", "mini", "fullscreen", "779", "780", "1920", "history-hidden")
$envNames = @("MUCKE_SHOT_MATRIX", "MUCKE_SHOT_EXTRA", "QT_SCALE_FACTOR")
$previousEnv = @{}
foreach ($name in $envNames) {
    $previousEnv[$name] = [Environment]::GetEnvironmentVariable($name, "Process")
}
try {
    $env:MUCKE_SHOT_MATRIX = "1"
    $env:MUCKE_SHOT_EXTRA = "1"
    foreach ($percent in $Scale) {
        $profile = Join-Path ([IO.Path]::GetTempPath()) ("mucke-visual-" + [Guid]::NewGuid().ToString("N"))
        $data = Join-Path $profile "data"
        $cache = Join-Path $profile "cache"
        $recordings = Join-Path $profile "recordings"
        $shots = Join-Path $outputPath ([string]$percent)
        $ratio = $percent / 100.0
        if ($UseSystemScale) {
            Remove-Item Env:QT_SCALE_FACTOR -ErrorAction SilentlyContinue
        } else {
            $env:QT_SCALE_FACTOR = $ratio.ToString([Globalization.CultureInfo]::InvariantCulture)
        }
        try {
            New-Item -ItemType Directory -Path $data | Out-Null
            [IO.File]::WriteAllText((Join-Path $data "settings.json"), $settings)
            $arguments = '--data-dir "{0}" --cache-dir "{1}" --recordings-dir "{2}" --no-autoplay --screenshots "{3}"'
            $argumentLine = $arguments -f $data, $cache, $recordings, $shots
            $process = Start-Process -FilePath $applicationPath -PassThru -ArgumentList $argumentLine
            try {
                if (-not $process.WaitForExit(120000)) {
                    $process.Kill()
                    $process.WaitForExit()
                    throw "Screenshot capture timed out at $percent%."
                }
                if ($process.ExitCode -ne 0) {
                    throw "Screenshot capture failed at $percent% with exit code $($process.ExitCode)."
                }
            } finally {
                $process.Dispose()
            }
        } finally {
            if (Test-Path -LiteralPath $profile) {
                Remove-Item -LiteralPath $profile -Recurse -Force
            }
        }
        $manifest = Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $shots "manifest.json") |
            ConvertFrom-Json
        if ($manifest.uiZoom -ne $Zoom -or $manifest.language -notlike "$Language*") {
            throw "Unexpected text zoom or language at $percent%."
        }
        $byFile = @{}
        foreach ($image in $manifest.images) {
            $byFile.Add($image.file, $image)
        }
        if ($byFile.Count -ne ($themes.Count * $views.Count)) {
            throw "Unexpected number of images at $percent%."
        }
        foreach ($theme in $themes) {
            foreach ($view in $views) {
                $file = "$theme-$view.png"
                $image = $byFile[$file]
                if ($null -eq $image -or -not (Test-Path -LiteralPath (Join-Path $shots $file) -PathType Leaf)) {
                    throw "Missing $file at $percent%."
                }
                if ([Math]::Abs($image.devicePixelRatio - $ratio) -gt 0.01) {
                    throw "$file has device-pixel ratio $($image.devicePixelRatio). Check the Windows display scale."
                }
                if ([Math]::Abs($image.pixelWidth - $image.width * $ratio) -gt 1 -or
                    [Math]::Abs($image.pixelHeight - $image.height * $ratio) -gt 1) {
                    throw "Logical and pixel sizes disagree for $file at $percent%."
                }
                switch ($view) {
                    "normal" { $expected = @(940, 620, 300) }
                    "narrow" { $expected = @(620, 420, 0) }
                    "mini" { $expected = @(420, 240, $null) }
                    "779" { $expected = @(779, 420, 0) }
                    "780" { $expected = @(780, 420, 300) }
                    "1920" { $expected = @(1920, 420, 520) }
                    "history-hidden" { $expected = @(780, 420, 300) }
                    default { $expected = $null }
                }
                if ($null -ne $expected -and ($image.width -ne $expected[0] -or $image.height -ne $expected[1] -or
                    ($null -ne $expected[2] -and $image.stageWidth -ne $expected[2]))) {
                    throw "Unexpected geometry for $file at $percent%."
                }
                if ($view -eq "history-hidden" -and ($image.historyVisible -or $image.historyWidth -ne 0)) {
                    throw "History remains visible in $file at $percent%."
                }
            }
        }
        Write-Output ("{0}%: {1} captures verified at {2}" -f $percent, $byFile.Count, $shots)
    }
} finally {
    foreach ($name in $envNames) {
        [Environment]::SetEnvironmentVariable($name, $previousEnv[$name], "Process")
    }
}
