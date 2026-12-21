# Creates the key that signs automatic updates, once, on your own PC (Windows PowerShell 5.1 or 7):
#   powershell -ExecutionPolicy Bypass -File scripts\new-update-key.ps1
# It copies the key to the clipboard. Paste it into GitHub as the repository secret UPDATE_SIGNING_KEY
# (Settings -> Secrets and variables -> Actions -> New repository secret) and keep a copy in a password
# manager. Nothing is sent anywhere and no file is written. See docs/UPDATES.md.
#
# The key is a P-256 BCRYPT_ECCPRIVATE_BLOB in base64. The release workflow builds its public half
# into the app and signs each release's SHA256SUMS.txt with it (scripts/sign-update.py).
$ErrorActionPreference = 'Stop'
$parameters = New-Object Security.Cryptography.CngKeyCreationParameters
$parameters.ExportPolicy = [Security.Cryptography.CngExportPolicies]::AllowPlaintextExport
$key = [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::ECDsaP256, $null, $parameters)
try {
    $blob = $key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob)
} finally {
    $key.Dispose()
}
if ($blob.Length -ne 104 -or [Text.Encoding]::ASCII.GetString($blob, 0, 4) -ne 'ECS2') { throw 'Unexpected key format.' }
$text = [Convert]::ToBase64String($blob)
[Array]::Clear($blob, 0, $blob.Length)
Set-Clipboard -Value $text
$text = $null
Write-Host ''
Write-Host 'The update signing key is in the clipboard.' -ForegroundColor Green
Write-Host '1. Open https://github.com/MiraSX/Ecoflowshedule/settings/secrets/actions/new'
Write-Host '2. Name: UPDATE_SIGNING_KEY   Secret: paste (Ctrl+V)   -> Add secret'
Write-Host '3. Also paste it into a password manager: if the key is lost, installed copies cannot'
Write-Host '   update themselves any more and need one manual reinstall.'
Write-Host 'Do not send the key to anyone and do not put it into the repository.'
Start-Process 'https://github.com/MiraSX/Ecoflowshedule/settings/secrets/actions/new'
