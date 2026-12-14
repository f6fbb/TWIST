# Code signing (Windows)

The Windows installers are signed by hand, on the maintainer's PC, with a
**Certum "Open Source Code Signing" certificate in the cloud**
(SimplySign): the certificate is issued to *Open Source Developer,
Jean-Paul Roubelat*, its private key stays in Certum's cloud, opened by
a code of the SimplySign app on the phone. The CI builds the Release
unsigned as before; [`installer/sign-release.ps1`](../installer/sign-release.ps1)
then signs its installers and puts them back.

Signed: `TWIST-Console-<version>-setup.exe` and
`TWIST-Console-<version>-mise-a-jour.exe`, what is downloaded and what
SmartScreen looks at. Not signed: the programs inside (`Twist.exe`, the
decoders, the libraries), the uninstaller `unins000.exe`, and macOS.

## Once: the certificate and the tools

1. **Order** "Open Source Code Signing in the cloud" at
   [shop.certum.eu](https://shop.certum.eu/open-source-code-signing-on-simplysign.html)
   (about 49 EUR, renewed each year).
2. **Activate** it (Certum's activation guide): the names as on the
   identity document, the identity check (by the camera of the computer
   or phone with the document, or a scan of it), the address; then the
   certificate's fields, the key in the SimplySign cloud, RSA 3072 or
   more, the e-mail of the SimplySign account.
3. **SimplySign**: the app on the phone (the codes) and SimplySign
   Desktop on the PC. Once connected, the certificate shows in
   `certmgr.msc` › Personnel › Certificats.
4. **signtool.exe**: the Windows SDK installer, component *Signing Tools
   for Desktop Apps* only.
5. **gh** (GitHub CLI): `winget install GitHub.cli`, then `gh auth login`.

## Each Release

1. Publish the Release on GitHub as before; wait for the CI (the
   installers and `latest.json` attached).
2. SimplySign Desktop: connect.
3. In PowerShell, in the clone of the repository:

   ```
   .\installer\sign-release.ps1 -Tag vX.Y.Z -DryRun     # signs in %TEMP%, uploads nothing
   .\installer\sign-release.ps1 -Tag vX.Y.Z
   ```

   It downloads the installers and `latest.json`, checks that they are
   the CI's (SHA-256), signs them (SHA-256, time-stamped by
   `time.certum.pl`: the signature stays valid after the certificate's
   end), checks the signatures (`signtool verify /pa`), writes their new
   size and SHA-256 in `latest.json`, uploads the installers then
   `latest.json`, and changes "not signed" into "signed" in the text of
   the Release.
4. Copy the installers, then `latest.json` last, to
   `update.f6fbb.org/twist/` ([`WINDOWS.md`](WINDOWS.md)).

Between steps 1 and 3, the Release offers unsigned installers: sign soon
after publishing.

SmartScreen judges a certificate by its reputation: during the first
versions it may still warn, less and less as the signed installers are
downloaded; it shows the publisher's name instead of *Unknown
publisher*.

## Later: SignPath Foundation (signing in the CI)

The application to the free SignPath Foundation programme was refused in
December 2026, the project being too recent (public visibility: stars,
forks, external articles and discussions); it can be made again later.
The CI already holds the steps, skipped while the secret
`SIGNPATH_API_TOKEN` does not exist; they would sign everything,
including the programs inside the installers, without the manual step
above.

Once accepted, the Windows programs and installers would be signed through the free
**SignPath Foundation** programme for open-source projects: SignPath
keeps the certificate (issued to *SignPath Foundation*) in its hardware
module, and signs what the GitHub Actions build of this repository sends
it, after a manual approval. Nobody, the maintainer included, holds the
private key; only a build of this repository, on GitHub's runners, can
be signed.

SignPath also asks for a *Code signing policy* published with the
project (the SignPath credit line, the roles, a privacy statement); it
was in the README during the application, and is to be put back there
for a new one (see the git history of README.md, December 2026).

### What SignPath would sign

On a **published Release** only (not on the pushes and pull requests),
in two signing requests, each approved by hand on signpath.io:

| Request | CI artifact | SignPath artifact configuration | Files |
|---|---|---|---|
| 1 | `unsigned-binaries` | `binaries` ([`installer/signpath/binaries.xml`](../installer/signpath/binaries.xml)) | `Twist.exe`, `Twist.dll`, `twistd.exe`, `operad.exe`, `pi4d.exe`, `twistenc.exe`, `twistlive.exe`, `libtwcore.dll`, `libtwist.dll`, `libopera.dll`, `libpi4.dll` |
| 2 | `unsigned-installers` | `installers` ([`installer/signpath/installers.xml`](../installer/signpath/installers.xml)) | `TWIST-Console-<version>-setup.exe`, `TWIST-Console-<version>-mise-a-jour.exe` |

Request 1 comes before the installers are built, so they carry the
signed files; request 2 before `latest.json`, so its SHA-256 are those
of the signed installers. The third-party DLLs (FFTW, PortAudio, Hamlib,
.NET, Avalonia) are not ours and are not signed by us. The uninstaller
that Inno Setup writes (`unins000.exe`) is not signed.

The CI checks each signed file (`Get-AuthenticodeSignature`: *Valid*)
and stops otherwise. While the secret below does not exist, these steps
are skipped and the Release is built unsigned, as before; its text says
which.

### Setting it up (once)

1. **Apply** at <https://signpath.org/apply> (open-source project,
   GitHub repository `f6fbb/TWIST`, GPL v3, Release builds on GitHub
   Actions). Conditions: an OSI licence, no malware or "potentially
   unwanted" behaviour, the project already released, the code signing
   policy published (README), multi-factor authentication for the
   people with write access to the repository and to SignPath.
2. Once accepted, in **SignPath** (app.signpath.io):
   - the project with the slug **`twist-console`**, linked to the
     repository through the *GitHub* trusted build system;
   - two artifact configurations, slugs **`binaries`** and
     **`installers`**, from the two XML files of `installer/signpath/`;
   - the signing policy **`release-signing`** (the Foundation's
     certificate), with the maintainer as approver;
   - an API token for a CI user (*Submitter* on that policy).
3. In **GitHub**, repository *Settings › Secrets and variables ›
   Actions*:
   - secret **`SIGNPATH_API_TOKEN`**: the API token;
   - variable **`SIGNPATH_ORGANIZATION_ID`**: the organization ID shown
     in SignPath.
4. Install the *SignPath* GitHub App on the repository, if SignPath asks
   for it.

### Each Release with SignPath

Publish the Release as before. The `windows` job then waits (up to two
hours per request) for the approvals on signpath.io: request 1, then
request 2 a few minutes later. Once both are approved, the signed
installers are added to the Release.
