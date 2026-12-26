# Der nicht exportierbare Authenticode-Schlüssel liegt im persönlichen
# Zertifikatsspeicher des Buildrechners. Kein Eintrag im Stammzertifikatspeicher.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[0-9A-Fa-f]{40}$')][string]$Thumbprint,
    [Parameter(Mandatory)][string[]]$Files
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$cert = Get-Item -LiteralPath "Cert:\LocalMachine\My\$Thumbprint"
if (!$cert.HasPrivateKey -or $cert.NotAfter -le (Get-Date) -or $cert.NotBefore -gt (Get-Date)) {
    throw 'Windows-Signaturschlüssel fehlt oder ist abgelaufen.'
}
$tool = Join-Path $env:WindowsSdkVerBinPath 'x64\signtool.exe'
# Windows meldet CERT_E_UNTRUSTEDROOT über den lokalisierten Systemtext.
$untrustedRoot = [ComponentModel.Win32Exception]::new(0x800B0109).Message.Trim()
foreach ($file in $Files) {
    & $tool sign /sm /s My /sha1 $Thumbprint /fd SHA256 /d 'Mucke, Baby!' $file
    if ($LASTEXITCODE) { throw "Authenticode-Signierung fehlgeschlagen: $file" }
    # Selbstsignierte Zertifikate haben erwartungsgemäß keine öffentliche
    # Vertrauenskette. Andere Fehler, insbesondere HashMismatch, nie tolerieren.
    $signature = Get-AuthenticodeSignature -LiteralPath $file
    if (!$signature.SignerCertificate -or $signature.SignerCertificate.Thumbprint -ne $Thumbprint -or
        ($signature.Status -ne 'Valid' -and
         ($signature.Status -ne 'UnknownError' -or $signature.StatusMessage.Trim() -ne $untrustedRoot))) {
        throw "Unbrauchbare Windows-Signatur: $file ($($signature.Status))"
    }
}
