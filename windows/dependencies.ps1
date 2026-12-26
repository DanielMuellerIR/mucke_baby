# Nur Windows x64. Der Abhängigkeitsbaum bleibt unabhängig vom Entwickler-PATH.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Root, [switch]$Offline)
$ErrorActionPreference = 'Stop'
$Root = [IO.Path]::GetFullPath($Root)
$cache = Join-Path $Root 'cache'
New-Item $cache -ItemType Directory -Force | Out-Null
$manifest = Join-Path $PSScriptRoot 'dependencies.json'
foreach ($item in (Get-Content $manifest -Raw | ConvertFrom-Json)) {
    $file = Join-Path $cache $item.name
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) {
        if ($Offline) { throw "Archiv fehlt: $file" }
        $tmp = "$file.$PID.tmp"
        try {
            & curl.exe -fsSL --proto '=https' --proto-redir '=https' --retry 2 -o $tmp $item.url
            if ($LASTEXITCODE -or (Get-FileHash $tmp -Algorithm SHA256).Hash -ne $item.sha256) { throw "Download ungültig: $file" }
            Move-Item -LiteralPath $tmp -Destination $file
        } finally { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue }
    }
    if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $item.sha256) { throw "Prüfsumme falsch: $file" }
}
$marker = Join-Path $Root 'deps\.manifest'
$hash = (Get-FileHash $manifest -Algorithm SHA256).Hash
if ((Test-Path $marker) -and (Get-Content $marker -Raw).Trim() -eq $hash) { return }
if (Test-Path "$Root\deps") { throw "Bitte leeren Abhängigkeitsordner verwenden: $Root\deps" }
$stage = Join-Path $Root ("deps-" + [guid]::NewGuid().ToString('N'))
try {
    New-Item "$stage\qt","$stage\include\nlohmann" -ItemType Directory -Force | Out-Null
    foreach ($archive in 'vlc.7z','sodium.zip','ffmpeg.zip','qtbase.7z','qttranslations.7z') {
        $dst = if ($archive.StartsWith('qt')) { "$stage\qt" } else { $stage }
        & tar.exe -xf "$cache\$archive" -C $dst
        if ($LASTEXITCODE) { throw "Entpacken fehlgeschlagen: $archive" }
    }
    Set-Content "$stage\qt\bin\qt.conf" "[Paths]`nPrefix=.." -Encoding ascii
    Copy-Item "$cache\json.hpp" "$stage\include\nlohmann"
    Rename-Item "$stage\vlc-3.0.24" vlc
    Rename-Item "$stage\ffmpeg-n8.1.4-49-gaa9f7a5289-win64-lgpl-8.1" ffmpeg
    Set-Content "$stage\.manifest" $hash -Encoding ascii
    Move-Item -LiteralPath $stage -Destination "$Root\deps"
} finally { if (Test-Path $stage) { Remove-Item $stage -Recurse -Force } }
