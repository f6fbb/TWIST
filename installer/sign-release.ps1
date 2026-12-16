<#
  sign-release.ps1 - signs the Windows installers of a published Release
  with the Certum "Open Source Code Signing" certificate (SimplySign
  cloud), and puts them back in the Release with latest.json updated
  (their size and SHA-256 change with the signature).

  On the maintainer's Windows PC, once the CI has attached the installers
  to the Release (docs/SIGNING.md):

    1. SimplySign Desktop: connect (code of the SimplySign app on the phone);
    2. PowerShell, in the clone of the repository:
         .\installer\sign-release.ps1 -Tag v1.0.0-rc.2 -DryRun   # signs, uploads nothing
         .\installer\sign-release.ps1 -Tag v1.0.0-rc.2
    3. copy the signed installers then latest.json to update.f6fbb.org/twist/.

  Needs: gh (GitHub CLI, "gh auth login" once) and signtool.exe (Windows
  SDK, "Signing Tools for Desktop Apps"). Works in Windows PowerShell 5.1
  and in PowerShell 7.
#>
param(
    [Parameter(Mandatory)] [string]$Tag,                   # e.g. v1.0.0-rc.2
    [string]$Repo      = 'f6fbb/TWIST',
    [string]$Subject   = 'Open Source Developer',          # part of the certificate's subject
    [string]$Timestamp = 'http://time.certum.pl',          # Certum's RFC 3161 time-stamping server
    [switch]$DryRun                                        # sign in the work folder, do not upload
)
$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding($false)       # UTF-8 without BOM, as the CI writes it

function Step($text) { Write-Host "`n== $text" -ForegroundColor Cyan }

# --- the tools
Step 'Tools'
if (-not (Get-Command gh -ErrorAction SilentlyContinue)) { throw 'gh not found: winget install GitHub.cli, then gh auth login' }
$signtool = (Get-Command signtool.exe -ErrorAction SilentlyContinue).Source
if (-not $signtool) {
    $signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue |
                Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $signtool) { throw 'signtool.exe not found: install the Windows SDK, component "Signing Tools for Desktop Apps"' }
Write-Host "signtool: $signtool"

# --- the certificate: SimplySign Desktop, once connected, shows it in the
# user's personal store with its private key (kept in Certum's cloud)
$cert = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert |
        Where-Object { $_.Subject -like "*$Subject*" -and $_.NotAfter -gt (Get-Date) } |
        Sort-Object NotAfter -Descending | Select-Object -First 1
if (-not $cert) { throw "no valid code signing certificate with '$Subject': is SimplySign Desktop connected?" }
Write-Host "certificate: $($cert.Subject)"
Write-Host "             valid until $($cert.NotAfter.ToString('yyyy-MM-dd')), thumbprint $($cert.Thumbprint)"

# --- the files of the Release
Step "Release $Tag of $Repo"
$work = Join-Path $env:TEMP "twist-sign-$Tag"
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory $work | Out-Null
gh release download $Tag -R $Repo -p '*.exe' -p 'latest.json' -D $work
if ($LASTEXITCODE) { throw 'gh release download failed' }
$jsonPath = Join-Path $work 'latest.json'
$json = [IO.File]::ReadAllText($jsonPath, $utf8) | ConvertFrom-Json
if ("v$($json.version)" -ne $Tag) { throw "latest.json is for $($json.version), not $Tag" }

$entries = @('setup', 'update') | Where-Object { $json.windows.$_ } | ForEach-Object { $json.windows.$_ }
foreach ($e in $entries) {
    $p = Join-Path $work $e.file
    if (-not (Test-Path $p)) { throw "$($e.file) (in latest.json) is not in the Release" }
    $sig = Get-AuthenticodeSignature $p
    if ($sig.Status -eq 'Valid') { throw "$($e.file) is already signed ($($sig.SignerCertificate.Subject)): nothing to do" }
    # the file is the one the CI made: same SHA-256 as in its latest.json
    $h = (Get-FileHash $p -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($h -ne $e.sha256) { throw "$($e.file): SHA-256 differs from latest.json (download damaged?)" }
    Write-Host "$($e.file): $([math]::Round($e.size / 1MB, 1)) MB, checked"
}

# --- signing: SHA-256, time-stamped (the signature stays valid after the
# certificate's end), then checked against the Windows trust chain
Step 'Signing'
foreach ($e in $entries) {
    $p = Join-Path $work $e.file
    & $signtool sign /sha1 $cert.Thumbprint /fd sha256 /tr $Timestamp /td sha256 `
                     /d 'TWIST Console' /du "https://github.com/$Repo" $p
    if ($LASTEXITCODE) { throw "signtool sign failed: $($e.file)" }
    & $signtool verify /pa /q $p
    if ($LASTEXITCODE) { throw "signtool verify failed: $($e.file)" }
    $e.size   = (Get-Item $p).Length
    $e.sha256 = (Get-FileHash $p -Algorithm SHA256).Hash.ToLowerInvariant()
    Write-Host "$($e.file): signed, new SHA-256 $($e.sha256)" -ForegroundColor Green
}
[IO.File]::WriteAllText($jsonPath, ($json | ConvertTo-Json -Depth 5), $utf8)

# the text of the Release: "not signed" becomes "signed"
$name  = $cert.GetNameInfo([Security.Cryptography.X509Certificates.X509NameType]::SimpleName, $false)
$body  = gh release view $Tag -R $Repo --json body -q .body | Out-String
$body2 = $body -replace "(?m)The program(s are| is) not signed[^:]*:.*$", "The Windows installers are signed (certificate: $name, Certum)."
$notes = Join-Path $work 'notes.md'
[IO.File]::WriteAllText($notes, $body2.TrimEnd(), $utf8)

if ($DryRun) {
    Step 'Dry run: nothing uploaded'
    Write-Host "the signed files are in $work"
    exit 0
}

# --- back into the Release: the installers first, latest.json last
Step 'Upload'
# always an array (one installer alone would be a string, given character by character)
$files = @($entries | ForEach-Object { Join-Path $work $_.file })
gh release upload $Tag -R $Repo --clobber $files
if ($LASTEXITCODE) { throw 'gh release upload failed (installers)' }
gh release upload $Tag -R $Repo --clobber $jsonPath
if ($LASTEXITCODE) { throw 'gh release upload failed (latest.json)' }
if ($body2 -ne $body) { gh release edit $Tag -R $Repo --notes-file $notes | Out-Null }

Step 'Done'
Write-Host "Release $Tag : the installers are signed and latest.json updated."
Write-Host "Last step: copy to update.f6fbb.org/twist/ the installers, then latest.json"
Write-Host "(from the Release, or from $work)."
