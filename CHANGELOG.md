# Changelog

TWIST Console and its libraries have one version number; the
command-line decoders (twistd, operad, pi4d) each have their own
(cli/versions.h), raised only when they change. Each version of TWIST
Console has its section below, `## [version] - date`: the CI takes it as
the text of the Release and of the update offered by the program. The
changes not released yet go under `## [Unreleased]`, renamed at the
Release.

## [Unreleased]

### Distribution
- Linux: a Debian/Ubuntu package, `TWIST-Console-<version>-linux-amd64.deb`,
  in each Release (Ubuntu 22.04, Debian 12, Mint 21 and later): `sudo
  apt install ./TWIST-Console-<version>-linux-amd64.deb` installs it with
  its dependencies (FFTW, PortAudio, ICU; Hamlib recommended), in
  /opt/twist-console, with the `twist-console` command and the menu
  entry; `sudo apt remove twist-console` removes it. The .tar.gz stays,
  for the other distributions. Tried by the CI on clean Ubuntu 22.04,
  24.04, Debian 12 and 13.

### Decoders
- Each command-line decoder has its own version, raised only when it
  changes (cli/versions.h): twistd 1.0.1, operad 1.0.1, pi4d 1.6.0 (its
  own line, from the pi4d project). `-v` shows the version of TWIST
  Console too: "operad 1.0.1 (TWIST Console 1.0.0) - F6FBB 2026". The CI
  warns of a decoder changed without a new version
  (tools/check-versions.sh).

## [1.0.0] - 2026-12-17

The first stable version of TWIST Console: the release candidate
1.0.0-rc.1 unchanged, without a reported problem.

### Distribution
- Windows: the installers are signed, certificate *Open Source Developer
  Jean-Paul Roubelat* (Certum); Windows SmartScreen may still warn
  during the first versions, until the certificate has a reputation.
  macOS: not signed by Apple.
- Linux (x86-64): an archive `TWIST-Console-<version>-linux-x64.tar.gz`
  in each Release, the application with .NET, the libraries and the
  decoders; `install.sh` installs it for the user (menu entry,
  `twist-console` command) or for all (`sudo`), tells which system
  packages are missing (FFTW, PortAudio, ICU, Hamlib) and removes it
  (`--uninstall`). Built on Ubuntu 22.04: runs on Ubuntu 22.04, Debian
  12 and later.
- README (en, fr): "Security warnings at installation", what to do with
  the browser, SmartScreen, Smart App Control, antivirus, macOS; the
  author's name.

## [1.0.0-rc.1] - 2026-11-27

The first public version of TWIST Console, after the private test
versions of TWIST-OOK (0.x).

### TWIST Console (the application)
- Reception and transmission of the TWIST S and TWIST L beacon frames,
  of OPERA (Op05) and of PI4: continuous decoding of the sound card or
  of a WAV file, waterfall, spots list and CSV journal, publication
  (MQTT, fbbspots), radio through Hamlib, beacon sequences (frames, CW,
  carrier, pauses) on their second, Tune, recordings, update check.
- OPERA and PI4 are optional components of the installer, checked by
  default; the protocols whose library is not installed are not shown.
- Formerly TWIST-OOK: installed over it (same settings, same folder),
  its shortcuts replaced.
- Réglages: an **Appliquer** button saves and applies the settings
  without closing the window (to try one audio input after another).

### Distribution
- Windows: the installer; macOS (Intel): a .dmg, added to each Release
  by its own workflow; Linux: built from the sources. README in English
  and in French (README.fr.md).

### Libraries
- The engine is four libraries: `libtwcore` (audio, transmission,
  keying detector, arbitration; no protocol), `libtwist` (TWIST S,
  TWIST L), `libopera` (the classic frame) and `libpi4` (PI4). The
  three protocol libraries depend on no other (`docs/LIBTWIST.md`).

### Decoders
- `twistd` (TWIST S, TWIST L), `operad` (OPERA, with the deep search
  for known callsigns) and `pi4d` (PI4: the program of the pi4d
  project, same options and output), installed with TWIST Console in
  its `outils` folder.
