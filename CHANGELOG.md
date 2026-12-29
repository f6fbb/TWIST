# Changelog

TWIST Console and its libraries have one version number; the
command-line decoders (twistd, operad, pi4d, cwd) each have their own
(cli/versions.h), raised only when they change. Each version of TWIST
Console has its section below, `## [version] - date`: the CI takes it as
the text of the Release and of the update offered by the program. The
changes not released yet go under `## [Unreleased]`, renamed at the
Release.

## [Unreleased]

## [1.1.1-beta.2] - 2026-12-29

### CW
- One CW spot per callsign *and locator* every 10 minutes: a wrong
  reading (F5ZZO ON12AX, shown doubtful and not sent) held back the
  right one (F5ZZO JN12AX, sure 10 minutes later in the status bar but
  never spotted).

### CI
- The application's tests run with `--blame`: a crash of the test host
  names the test that was running.

## [1.1.1-beta.1] - 2026-12-29

### Spots
- The RF frequency of a spot is the radio's at the end of its frame, no
  longer at its start: a frequency set a little late (the radio tuned by
  hand, then the memory or the field set during the frame) is the
  frame's. The spot of F5ZAL went to fbbspots on 144.490614 (the
  frequency before) while the list showed 144.476114. A change after the
  end of the frame still leaves the spot the frequency before; the last
  changes are all kept, not only the last one.
- The list, the spots (fbbspots, MQTT) and the CSV journal take the same
  frequency (the list took the radio's at the moment of the decode).

### Waterfall
- The frequencies of the axis in white, bolder (hard to read, in the
  light theme above all); the search zones tinted on the axis too (cyan
  for the OOK frames, green for PI4).

## [1.1.0] - 2026-12-28

The CW of beacons, memories, a callsign per profile.

### CW of beacons
- A new protocol: the CW message of beacons, alone or with their TWIST,
  OPERA, PI4 frames, on its own tone (FSK beacon) or keyed on the
  carrier (OOK beacon). The callsign and the locator are given only when
  sure; the telemetry that follows them goes to the journal.
- Three readings:
  - a fast reading, as the ear does: each copy read alone, by the
    lengths of its elements and gaps against a unit measured on the copy
    itself (any keyer's weighting), the level followed through fading;
  - a neural network, DeepCW's narrow model (e04, MIT licence), run in
    plain C in the library (no ONNX Runtime): it reads each copy far
    better through fading (QSB), short dots and irregular keying, down
    to about -12 dB (2500 Hz);
  - for weak signals, the deep decoding: the copies of several cycles
    added up, synchronised on the beacon's long carrier ("tune"). In
    simulations at 15 wpm: right at -16 dB with 8 cycles, often at
    -18 dB, at -14 dB with 2 to 4.
- The copies read are kept from pass to pass, and the callsign and
  locator rebuilt from them character by character, as one listening
  does: each character sure once read the same twice with nothing
  against; where the fast reading has read a character without a doubt
  (strong, steady, every element of its class), it decides - the network
  can be wrong the same way every time. A result of copies added up is
  given when sure in two deep decodings in a row. No false decode in the
  simulations, nor on noise, nor on digital frames.
- Off the air (recordings in tests/real): F1ZXK, F1ZSA, F5ZVJ (FSK, its
  carrier between the callsign and the locator), F5ZAL (its CW after its
  OPERA frames, on the same tone), F5ZZO weak with short dots, F1ZSA
  with fast QSB. A strong beacon gives its spot 10 to 30 s after the end
  of the first copy.
- Its SNR in the convention of the frames (TWIST, OPERA: average power
  over a frame), the carrier-on power minus 3 dB: one transmitter shows
  the same SNR in CW and in its frames.
- `libcw` (`core/libcw.h`, `cwl_`): the decoder; it keeps the audio itself
  (10 minutes) and is called every few seconds; `cwl_live` gives what is
  read and the rebuilding, for display. `TWL_PROTO_CW` in twltypes.h.
- `cwd` 1.0.0: the command-line decoder of WAV files (`-L`: what is read
  after each decode; `-E`: the decode interval).
- TWIST Console: CW in Réception, in the toolbar and in Réglages ›
  Décodage (off by default; tone and width); searched in its own zone
  (800 Hz) and in the OOK zone. A CW band above the spots shows what is
  read live and the callsign and locator being rebuilt, each character
  coloured by what it is worth. Decoded every 3 s of audio; started
  afresh when the radio's frequency changes. Its spots in the list, the
  journal and fbbspots / MQTT (mode "CW"), one per beacon every
  10 minutes at most.
- Windows installer: CW is a component, checked by default; the update
  brings it to an installation made before it existed. LICENSE-DeepCW.txt
  shipped with it.

### Memories
- Each profile has a list of memories (a name, the radio's dial
  frequency), in the title bar next to the profile. One chosen tunes the
  radio by CAT; without CAT it sets the frequency of the spots (the radio
  tuned by hand). Not while transmitting or a cycle runs.
- Added and changed in place: "+" memorises the frequency now (the name
  offered: the last callsign received), "✎" renames, moves, deletes or
  takes the radio's frequency.
- A new profile copied from another leaves its memories out, unless
  "with its memories" is ticked.
- A spot whose frame started before a change of frequency keeps the
  frequency before (fbbspots, MQTT, CSV).

### Profiles
- The callsign and the locator belong to each profile (F1HDI at home,
  F1HDI/P portable): they were the station's, one for all profiles. A
  settings file of before gives every profile the station's. The list of
  known callsigns stays common to all profiles.

### Radio
- Windows: a serial port typed as its number ("3") is COM3 (rigctld
  opened nothing and the radio "did not answer").
- "La radio ne répond pas" says what was asked (port, speed, model) and
  the usual reasons (the CI-V port, its speed, another program holding
  it).
- No more "unobserved task" in the error log after a rigctld connection
  timed out.

### Interface
- The spots header: signals being received no longer cover the buttons
  (the text cut before them).

### Distribution
- Linux: a Debian/Ubuntu package, `TWIST-Console-<version>-linux-amd64.deb`,
  in each Release (Ubuntu 22.04, Debian 12, Mint 21 and later): `sudo
  apt install ./TWIST-Console-<version>-linux-amd64.deb` installs it with
  its dependencies (FFTW, PortAudio, ICU; Hamlib recommended), in
  /opt/twist-console, with the `twist-console` command and the menu
  entry; `sudo apt remove twist-console` removes it. The .tar.gz stays,
  for the other distributions.
- CI: the installers and the command-line tools of a pull request are
  kept as artifacts too (to try a branch before it is merged).

### Decoders
- Each command-line decoder has its own version, raised only when it
  changes (cli/versions.h): twistd 1.0.1, operad 1.0.1, pi4d 1.6.0, cwd
  1.0.0. `-v` shows the version of TWIST Console too. The CI warns of a
  decoder changed without a new version (tools/check-versions.sh).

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
