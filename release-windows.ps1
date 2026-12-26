#requires -Version 7.2
# Lokaler Release-Build. Der private Sparkle-Schlüssel bleibt auf dem Mac.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Iscc,
    [Parameter(Mandatory)][ValidatePattern('^[0-9A-Fa-f]{40}$')][string]$CertificateThumbprint,
    [string]$Root = (Join-Path $PSScriptRoot 'build/windows'),
    [switch]$Offline,
    [ValidateRange(1,64)][int]$Jobs = 4
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
# Öffentliche Werte aus der gleichen Quelle wie beim macOS-Build übernehmen.
[xml]$plist = Get-Content "$PSScriptRoot\Resources\Info.plist" -Raw
function Get-PlistValue([string]$Name) {
    $values = $plist.SelectNodes("/plist/dict/key[.='$Name']/following-sibling::*[1][self::string]")
    if ($values.Count -ne 1) { throw "Ungültiger Plist-Eintrag: $Name" }
    return $values[0].InnerText
}
$key = [Convert]::FromBase64String((Get-PlistValue 'SUPublicEDKey'))
$feed = [uri]::new([uri](Get-PlistValue 'SUFeedURL'), 'windows-x64.json')
if ($key.Length -ne 32 -or $feed.Scheme -ne 'https') { throw 'Ungültige Sparkle-Konfiguration.' }
& "$PSScriptRoot\build-windows.ps1" -Root $Root -Jobs $Jobs -ReleaseAudio -Offline:$Offline -Iscc $Iscc `
    -FeedUrl $feed.AbsoluteUri -FeedPublicKey ([Convert]::ToHexString($key)) `
    -DownloadHosts 'github.com,release-assets.githubusercontent.com,objects.githubusercontent.com' `
    -CertificateThumbprint $CertificateThumbprint
