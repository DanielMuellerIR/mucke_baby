param(
    [Parameter(Mandatory)][string]$RuntimeDir,
    [Parameter(Mandatory)][string]$LauncherExe,
    [Parameter(Mandatory)][string]$OutputDir,
    [Parameter(Mandatory)][string]$Iscc,
    [string]$CertificateThumbprint
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$source = Join-Path $PSScriptRoot '../../Sources/Models.swift'
$match = Select-String -Path $source -Pattern 'static let version = "([0-9]+\.[0-9]+\.[0-9]+)"'
if (@($match).Count -ne 1) { throw 'AppInfo.version fehlt oder ist mehrdeutig.' }
$version = $match.Matches[0].Groups[1].Value
$runtime = (Resolve-Path -LiteralPath $RuntimeDir).Path
$launcher = (Resolve-Path -LiteralPath $LauncherExe).Path
if (!(Test-Path -LiteralPath (Join-Path $runtime 'MuckeBaby.exe') -PathType Leaf)) {
    throw 'Das Laufzeitpaket enthält MuckeBaby.exe nicht.'
}
$output = [System.IO.Path]::GetFullPath($OutputDir)
$setup = Join-Path $output "MuckeBaby-$version-windows-x64.exe"
if ($CertificateThumbprint -and (Test-Path -LiteralPath $setup)) { throw "Setup existiert bereits: $setup" }
& $Iscc "/DBuildVersion=$version" "/DRuntimeDir=$runtime" "/DLauncherExe=$launcher" `
    "/DOutputDir=$output" (Join-Path $PSScriptRoot 'MuckeBaby.iss')
if ($LASTEXITCODE -ne 0) { throw "ISCC ist mit Exitcode $LASTEXITCODE fehlgeschlagen." }
if ($CertificateThumbprint) {
    & "$PSScriptRoot\sign.ps1" -Thumbprint $CertificateThumbprint -Files $setup
    (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash
}
