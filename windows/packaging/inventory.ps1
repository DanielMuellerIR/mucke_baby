param(
    [Parameter(Mandatory)][string]$Runtime,
    [Parameter(Mandatory)][string]$Launcher,
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$Destination
)
$ErrorActionPreference = 'Stop'

# Das Inventar entsteht nach dem Signieren der Programmdateien. Inno legt es
# getrennt vom Paket ab und bindet seinen Hash an den exakten Versionsordner.
$lines = @("mucke-package-v1 $Version")
foreach ($entry in Get-ChildItem -LiteralPath $Runtime -Recurse -Force) {
    $relative = [IO.Path]::GetRelativePath($Runtime, $entry.FullName).Replace('\', '/')
    if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint -or $relative -match '[\r\n]' -or
        $relative -ieq 'MuckeLauncherUpdate.exe') {
        throw "Nicht unterstützter Eintrag im Laufzeitpaket: $relative"
    }
    $kind = if ($entry.PSIsContainer) { 'D' } else { (Get-FileHash -LiteralPath $entry.FullName -Algorithm SHA256).Hash }
    $lines += "$kind $relative"
}
$lines += "$((Get-FileHash -LiteralPath $Launcher -Algorithm SHA256).Hash) MuckeLauncherUpdate.exe"
[IO.File]::WriteAllText($Destination, ($lines -join "`n") + "`n", [Text.UTF8Encoding]::new($false))
(Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash
