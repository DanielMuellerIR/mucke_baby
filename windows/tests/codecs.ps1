param([Parameter(Mandatory)][string]$Decoder, [Parameter(Mandatory)][string]$FFmpeg)
$ErrorActionPreference = 'Stop'
# Lokale Töne testen die mitgelieferten VLC-Decoder ohne Netz oder Lautsprecher.
$dir = Join-Path ([IO.Path]::GetTempPath()) ("mucke-codecs-" + [guid]::NewGuid().ToString('N'))
New-Item $dir -ItemType Directory | Out-Null
try {
    foreach ($pair in @('mp3:libmp3lame','aac:aac','ogg:libvorbis','opus:libopus','flac:flac')) {
        $ext, $codec = $pair.Split(':')
        $file = "$dir\sample.$ext"
        & $FFmpeg -v error -f lavfi -i 'sine=frequency=440:sample_rate=48000:duration=2' -c:a $codec $file
        if ($LASTEXITCODE) { throw "Testdatei für $codec konnte nicht erstellt werden" }
        $log = & $Decoder $file
        if ($LASTEXITCODE) { throw "Decoderfehler bei $codec (Exit $LASTEXITCODE)" }
        "$codec $($log | Select-Object -Last 1)"
    }
} finally { Remove-Item -LiteralPath $dir -Recurse -Force }
