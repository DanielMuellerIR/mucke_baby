[CmdletBinding()]
param([Parameter(Mandatory)][string]$Root, [string]$Audio = "$Root\deps\ffmpeg", [string]$Iscc, [string]$CertificateThumbprint)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$Root = [IO.Path]::GetFullPath($Root)
$repo = (Resolve-Path "$PSScriptRoot\..\..").Path
$deps = "$Root\deps"
$build = "$Root\build"
# Kein Mischen neuer Dateien mit Resten eines früheren Builds.
$runtime = Join-Path $Root ("runtime-" + [Guid]::NewGuid().ToString('N'))
$licenses = "$runtime\licenses"
New-Item $licenses,"$runtime\translations" -ItemType Directory -Force | Out-Null
Copy-Item "$build\MuckeBaby.exe","$build\mucke-baby.exe" $runtime
& "$deps\qt\bin\windeployqt.exe" --release --no-compiler-runtime --no-translations --no-opengl-sw `
    --no-system-d3d-compiler --no-system-dxc-compiler --exclude-plugins qopensslbackend,qdirect2d "$runtime\MuckeBaby.exe"
if ($LASTEXITCODE) { throw 'Qt konnte nicht bereitgestellt werden.' }
Copy-Item "$deps\qt\translations\qtbase_de.qm" "$runtime\translations"
Set-Content "$runtime\qt.conf" "[Paths]`nPrefix=.`nPlugins=.`nTranslations=translations" -Encoding ascii
$crt = Join-Path $env:VCToolsRedistDir 'x64\Microsoft.VC143.CRT'
Copy-Item "$crt\*.dll" $runtime
Copy-Item "$deps\vlc\libvlc.dll","$deps\vlc\libvlccore.dll" $runtime
# Die libVLC-Plugins liegen in einem eigenen Unterordner neben der Bibliothek.
Get-ChildItem "$deps\vlc\plugins" -File -Recurse -Filter '*.dll' | ForEach-Object {
    $dir = Join-Path $runtime ([IO.Path]::GetRelativePath("$deps\vlc", $_.DirectoryName))
    New-Item $dir -ItemType Directory -Force | Out-Null
    Copy-Item -LiteralPath $_.FullName -Destination $dir
}
Copy-Item "$Audio\bin\ffmpeg.exe","$Audio\bin\ffprobe.exe" $runtime
Copy-Item "$repo\LICENSE","$repo\THIRD-PARTY.md","$repo\linux\resources\fonts\OFL.txt" $licenses
Copy-Item "$repo\linux\resources\fonts\geist\OFL.txt" "$licenses\Geist-OFL.txt"
Copy-Item "$deps\vlc\COPYING.txt" "$licenses\VLC.txt"
Copy-Item "$Audio\LICENSE.txt" "$licenses\FFmpeg.txt"
Copy-Item "$PSScriptRoot\VC-Runtime-*.txt" $licenses
if ($Audio -ne "$deps\ffmpeg") {
    $pinsPath = "$PSScriptRoot\audio.json"
    Copy-Item $pinsPath,"$PSScriptRoot\build-audio.sh" $licenses
    foreach ($name in (Get-Content $pinsPath -Raw | ConvertFrom-Json -AsHashtable).Keys) {
        if ($name -like '*.txt' -and $name -ne 'LICENSE.txt') { Copy-Item -LiteralPath "$Audio\$name" -Destination $licenses }
    }
}
Copy-Item "$deps\vlc\AUTHORS.txt","$deps\vlc\THANKS.txt" $licenses
Copy-Item "$deps\qt\sbom\*.cdx.json","$repo\windows\dependencies.json" $licenses
& "$runtime\ffmpeg.exe" -hide_banner -buildconf 2>&1 | ForEach-Object { $_.ToString() } |
    Set-Content "$licenses\FFmpeg-buildconf.txt" -Encoding utf8
if ($LASTEXITCODE) { throw 'FFmpeg-Buildoptionen fehlen.' }
if ((Get-FileHash "$runtime\Qt6Core.dll").Hash -ne (Get-FileHash "$deps\qt\bin\Qt6Core.dll").Hash) {
    throw 'Qt6Core wurde beim Paketieren verändert.'
}
foreach ($text in 'ISC-sodium.txt','MIT-json.txt','GPL-3.0.txt','LGPL-3.0.txt') {
    Copy-Item "$Root\cache\$text" $licenses
}
foreach ($file in 'platforms\qwindows.dll','tls\qschannelbackend.dll','Qt6Widgets.dll','Qt6Gui.dll',
                  'Qt6Core.dll','Qt6Network.dll','msvcp140.dll','vcruntime140.dll','plugins\codec\libavcodec_plugin.dll') {
    if (!(Test-Path -LiteralPath "$runtime\$file" -PathType Leaf)) { throw "Paketbestandteil fehlt: $file" }
}
if (Get-ChildItem $runtime -Recurse -File -Filter 'seed-stations.json') { throw 'Private Senderliste im Paket.' }
$launcher = "$build\MuckeBabyLauncher.exe"
if ($CertificateThumbprint) {
    # Nur Paketkopien signieren, nie Eingabedateien des inkrementellen Builds.
    $launcher = "$runtime-launcher.exe"
    Copy-Item "$build\MuckeBabyLauncher.exe" $launcher
    & "$PSScriptRoot\sign.ps1" -Thumbprint $CertificateThumbprint -Files @(
        "$runtime\MuckeBaby.exe", "$runtime\mucke-baby.exe", $launcher)
}
$inventory = Get-ChildItem $runtime -File -Recurse | Sort-Object FullName | ForEach-Object {
    $hash = (Get-FileHash $_.FullName -Algorithm SHA256).Hash
    "$hash  $([IO.Path]::GetRelativePath($runtime, $_.FullName))"
}
Set-Content "$runtime.sha256" $inventory -Encoding utf8
Write-Output "Laufzeitverzeichnis $runtime"
if ($Iscc) {
    & "$PSScriptRoot\build-installer.ps1" -RuntimeDir $runtime -LauncherExe $launcher `
        -OutputDir "$Root\setup" -Iscc $Iscc -CertificateThumbprint $CertificateThumbprint
}
