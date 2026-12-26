#requires -Version 7.2
[CmdletBinding()]
param(
    [string]$Root = (Join-Path $PSScriptRoot 'build/windows'),
    [string]$Iscc,
    [string]$CertificateThumbprint,
    [switch]$Offline,
    [switch]$SkipTests,
    [switch]$ReleaseAudio,
    [string]$FeedUrl = '',
    [string]$FeedPublicKey = '',
    [string]$DownloadHosts = '',
    [ValidateRange(1,64)][int]$Jobs = 4
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if (!$IsWindows -or [Runtime.InteropServices.RuntimeInformation]::OSArchitecture -ne 'X64') {
    throw 'Dieser Build benötigt Windows x64.'
}
$Root = [IO.Path]::GetFullPath($Root)
$deps = "$Root\deps"
$build = "$Root\build"
$originalPath = $env:PATH
try {
    if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
        $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
        $vs = & $vswhere -latest -products '*' -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if (!$vs) { throw 'MSVC 2022 mit x64-Desktopwerkzeugen fehlt.' }
        $dev = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
        $lines = & cmd.exe /d /c "call `"$dev`" -no_logo -arch=x64 -host_arch=x64 && set"
        if ($LASTEXITCODE) { throw 'MSVC-Umgebung konnte nicht geladen werden.' }
        foreach ($line in $lines) {
            if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process') }
        }
    }
    & "$PSScriptRoot\windows\dependencies.ps1" -Root $Root -Offline:$Offline
    $audio = "$deps\ffmpeg"
    if ($ReleaseAudio) {
        $audio = "$Root\audio"
        $pins = Get-Content "$PSScriptRoot\windows\packaging\audio.json" -Raw | ConvertFrom-Json -AsHashtable
        foreach ($item in $pins.GetEnumerator()) {
            if ((Get-FileHash -LiteralPath "$audio\$($item.Key)" -Algorithm SHA256).Hash -ne $item.Value) {
                throw "Falsche Prüfsumme im FFmpeg-Paket: $($item.Key)"
            }
        }
    }
    $env:PATH = "$deps\qt\bin;$deps\vlc;$audio\bin;$env:PATH"
    $tests = if ($SkipTests) { 'OFF' } else { 'ON' }
    & cmake -S "$PSScriptRoot\windows" -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DMUCKE_DEPS=$deps" "-DMUCKE_AUDIO:PATH=$audio" `
        "-DMUCKE_BUILD_TESTS=$tests" -DMUCKE_PROBES_ONLY=OFF "-DMUCKE_WINDOWS_FEED_URL=$FeedUrl" `
        "-DMUCKE_WINDOWS_FEED_PUBLIC_KEY_HEX=$FeedPublicKey" "-DMUCKE_WINDOWS_DOWNLOAD_HOSTS=$DownloadHosts"
    if ($LASTEXITCODE) { throw 'CMake-Konfiguration fehlgeschlagen.' }
    & cmake --build $build -j $Jobs
    if ($LASTEXITCODE) { throw 'Kompilierung fehlgeschlagen.' }
    if (!$SkipTests) {
        & ctest --test-dir $build --output-on-failure --timeout 120
        if ($LASTEXITCODE) { throw 'Windows-Tests fehlgeschlagen.' }
    }
    & "$PSScriptRoot\windows\packaging\runtime.ps1" -Root $Root -Audio $audio -Iscc $Iscc -CertificateThumbprint $CertificateThumbprint
} finally {
    $env:PATH = $originalPath
}
