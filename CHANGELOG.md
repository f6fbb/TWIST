# Changelog

TWIST Console and its libraries have one version number; the
command-line decoders (twistd, operad, pi4d, cwd) each have their own
(cli/versions.h), raised only when they change. Each version of TWIST
Console has its section below, `## [version] - date`: the CI takes it as
the text of the Release and of the update offered by the program. The
changes not released yet go under `## [Unreleased]`, renamed at the
Release.

## [Unreleased]

## [1.1.0-beta.16] - 2026-12-28

A test version (not published as a Release).

### Profiles
- The callsign and the locator belong to each profile (F1HDI at home,
  F1HDI/P portable): they were the station's, one for all profiles, so
  changing them in one profile changed them in every one. A settings
  file of before gives every profile the station's; the station's in
  the file stay those of the profile in use (for older versions). The
  list of known callsigns stays common to all profiles.

## [1.1.0-beta.15] - 2026-12-28

A test version (not published as a Release).

### CW of beacons
- The network read F5ZAL's locator cut in two, "JN 12LL", every time
  (the beacon keys a plain letter gap there: measured), so its copies
  were not counted: a locator in two pieces (two letters, a space, two
  digits and two letters or not) is put back together, in the CW band
  too.
- A new real recording in the tests (F5ZAL weak, 28/12).

## [1.1.0-beta.14] - 2026-12-24

A test version (not published as a Release).

### CW of beacons
- Decoded every 3 s of audio (each pass of the receiver), was 10 s: the
  CW band follows the keying nearly live, a spot comes a few seconds
  sooner. The network only runs the new seconds and the deep decoding
  stays every 30 s: about 1 % of a core more.
- `cwd -E sec`: a decode every sec seconds of the file (default 10).

## [1.1.0-beta.13] - 2026-12-24

A test version (not published as a Release).

### CW of beacons
- A second reading by neural network: DeepCW's narrow model (e04, MIT
  licence), run in plain C in libcw (no ONNX Runtime). It reads each
  copy far better through fading, short dots and irregular keying,
  down to about -12 dB; the classic reading keeps the last word where it
  has read a character without a doubt (the network can be wrong the
  same way every time). Both vote together on CALL LOC. Off the air:
  F1ZSA with fast QSB sure at 70 s (was 90 s), F5ZZO weak with short
  dots (-9 dB) at 60 s (was never), the others unchanged.
- The CW band shows what the network reads.
- The network's readings are kept from pass to pass: only the new
  seconds of audio are run (about 20 ms of computing a second).
- `tests/cwnn_check`: the network in C against ONNX Runtime's figures;
  the installed cwd checked on the weak F5ZZO (Windows, Linux).
- `LICENSE-DeepCW.txt` shipped with the CW component.

## [1.1.0-beta.12] - 2026-12-19

A test version (not published as a Release).

### CW of beacons
- A CALL LOC read alone, sure, in two cycles (two independent readings)
  is given at once again: beta.8 made it wait for the next deep
  decoding, 30 s later - beyond the end of a 120 s recording (F1ZSA,
  not decoded). The wait stays for the results of copies added up.

## [1.1.0-beta.11] - 2026-12-19

A test version (not published as a Release).

### Interface
- The spots header: signals being received (several at once: a long
  text) covered the buttons "Ouvrir le journal CSV" and "Vider la
  liste"; the text is now cut before them.

## [1.1.0-beta.10] - 2026-12-19

A test version (not published as a Release).

### CW of beacons
- Its SNR in the convention of the OOK frames (TWIST, OPERA: average
  power over a frame, the official OPERA software's): the carrier-on
  power minus 3 dB. It was the carrier-on power: F5ZAL showed 13 dB in
  CW, 10 dB in OPERA, from the same transmitter.

## [1.1.0-beta.9] - 2026-12-19

A test version (not published as a Release).

### Radio
- Windows: a serial port typed as its number ("3") is COM3 - rigctld
  opened nothing and the radio "did not answer" (an IC-9700 tester).
- "La radio ne répond pas" says what was asked (port, speed, model) and
  the usual reasons (the CI-V port, its speed, another program holding
  it).
- No more "unobserved task" in the error log after a rigctld connection
  timed out.

## [1.1.0-beta.8] - 2026-12-19

A test version (not published as a Release).

### CW of beacons
- A false decode off the air: F5ZZO JN12AX, weak (-9 dB) with short dots,
  was given sure as "F5ZZO ON12AX" (the J's dot lost). Now:
  - the deep decoding's CALL LOC is given when sure in two decodes in a
    row (30 s apart): near the limit a decode could come out sure and
    wrong once (a Z read ME, seen in simulations), never twice;
  - the period's result is refused when its copies find it doubtful
    (margin under the threshold, was half of it);
  - the level of the elements is fitted per cycle (keyers that shorten
    their dots: 0.7 or 0.5 of the carrier's).
- A carrier found inside a stretch taken as keyed (weak signals: the CW
  before it, dense, taken in with it): kept, the CW given back.
- The fast reading, for a weaker signal (under 18 dB over the noise in
  its window): windows of 0.7 unit (a dot's), glitches up to 0.4 unit.
- New real recording in the tests (F5ZZO weak: nothing wrong given).

## [1.1.0-beta.7] - 2026-12-19

A test version (not published as a Release).

### CW of beacons
- A carrier between the callsign and the locator ("VVV BEACON F5ZVJ
  <tune> JN24GB PONT DU GARD 30", F5ZVJ off the air) no longer hides
  the pair: the locator after a carrier that follows the callsign is
  taken (each word then checked on its own).
- A new real recording in the tests (F5ZVJ, FSK).

## [1.1.0-beta.6] - 2026-12-19

A test version (not published as a Release).

### Memories
- A new profile copied from another one leaves its memories out, unless
  "with its memories" is ticked (another band, another radio, usually).

## [1.1.0-beta.5] - 2026-12-19

A test version (not published as a Release).

### Memories
- Each profile has a list of memories (a name, the radio's dial
  frequency), in the title bar next to the profile. One chosen tunes the
  radio by CAT (rigctld "F"); without CAT it sets the frequency of the
  spots (the radio tuned by hand). Not while transmitting or a cycle runs.
- Added and changed in place: "+" memorises the frequency now (the name
  offered: the last callsign received), "✎" renames, moves, deletes or
  takes the radio's frequency for the memory chosen.
- A spot whose frame started before a change of frequency keeps the
  frequency before (fbbspots, MQTT, CSV).

## [1.1.0-beta.4] - 2026-12-19

A test version (not published as a Release).

### CW of beacons
- The copies read are kept, not only the audio: each pass of the fast
  reading adds the copies of CALL LOC it reads (characters not read:
  '?') to those of the passes before, and CALL LOC is rebuilt from them
  character by character, as one listening does: given when each
  character has been read the same twice, with nothing against (or once
  without a doubt). Two copies each partly read can make one sure.
- A CW band above the spots (CW searched): what is read live (a carrier
  shown ▬) and CALL LOC being rebuilt, each character in colour when
  sure, amber when read once, red when read differently, · when never
  read; the tone and the number of copies.
- A letter cut by a stretch too weak to read, or by the start or the end
  of the audio, is '?' (it was read as what was left of it).
- `libcw`: `cwl_live` (what the last decode read, and the rebuilding);
  `cwd -L` prints it after each decode. cwd decodes every 10 s of the
  file, as the application does.

## [1.1.0-beta.3] - 2026-12-19

A test version (not published as a Release).

### CW of beacons
- A fast reading, as the ear does, for a signal heard well (8 dB and more
  over the noise in the Morse's band): each copy of the message read
  alone, no carriers needed, the unit measured on the copy itself (any
  keyer's weighting). Accepted: the same CALL LOC read whole twice, or
  once without a doubt (every element and gap of its class, steady
  level, 15 dB over the noise) with nothing else read. The spot comes
  10 to 20 s after the end of the first copy (F1ZXK, F1ZSA off the air),
  where it took 1.5 to 3 minutes. The deep decoding stays for weak
  signals.
- The application decodes every 10 s of audio, from 10 s (was 30 s, from
  60 s); the deep decoding every 30 s.
- Another frequency on the radio (CAT or typed, 1 kHz away or more): the
  CW decoding starts afresh (it went on with the audio of the beacon
  before).
- F5ZAL's CW, sent after each OPERA frame, is now read (it was taken for
  part of the digital frame).

## [1.1.0-beta.2] - 2026-12-19

A test version (not published as a Release).

### CW of beacons
- Fading (QSB, fast, deep): the decoder took an element gone in a fade
  for a sure silence, and one faded copy of the message outweighed the
  good ones - F1ZSA IN95VO was given as "F1Z IN95EI", "F1ZSA EN95VO",
  "N1ZSA" (off the air, 144.4865 MHz). The level is now followed along
  the cycle (strong signals): in a fade a unit is "unknown", no longer
  "off". The check that a carrier is not keyed CW follows it too (a
  fading carrier stays a carrier).
- Not sure, and no longer given: a result whose decoding passes do not
  settle on one text (F1ZSA, JZ3SA, F1ZSA...); words read in a cycle
  found not Morse; a callsign with a one-letter suffix (F1Z: special
  event stations, not beacons).
- Short carriers (5 s in a cycle of 40, F1ZXK), weak: the keyed CW
  around them was taken as part of the carriers, and nothing decoded.
  The carriers' level is now taken higher (90th percentile) and the
  thresholds raised.
- New real recordings in the tests (F1ZSA with QSB, F1ZXK).

## [1.1.0-beta.1] - 2026-12-18

A test version (not published as a Release): the CW of beacons.

### CW of beacons
- A new protocol: the CW message of beacons that also send a long
  carrier ("tune", 3 s or more) in each cycle, as the TWIST-Keyer and
  FbBalise do - alone, or with TWIST, OPERA, PI4 frames; the CW on its
  own tone (FSK beacon) or on the carrier's (OOK beacon). The copies of
  the message are added up over several cycles before decoding, then the
  callsign and the locator are given only when sure (every character,
  and the cycles agreeing). In simulations, at 15 wpm: right at -16 dB
  (2500 Hz) with 8 cycles (about 8 minutes), often at -18 dB, at -14 dB
  with 2 to 4, where a classic CW decoder needs about -10 dB; no false
  decode accepted. Keyers not exactly timed (letters 4 or 5 units apart,
  dashes a little short) and messages starting with "VVV" or "DE" are
  read too (F1ZSA off the air). Digital frames (TWIST, OPERA) between
  carriers are recognised as not Morse and give nothing. The CW is
  searched in its own zone (FSK beacons, 800 Hz) and in the OOK zone
  (where an OOK beacon keys it, on its carrier); the status bar shows
  where it is (minutes of audio, next decode, what it reads). Its SNR:
  the carrier's level over the noise beside it, measured while the
  carrier is steady (receivers' noise is seldom white).
  Telemetry, which changes from one cycle to the next, is decoded from
  its own cycle and goes to the journal.
- `libcw` (`core/libcw.h`, `cwl_`): the decoder, with its own settings
  (the tone of the CW, 800 Hz by default, and the width of its search);
  it keeps the audio itself (10 minutes). `TWL_PROTO_CW` in twltypes.h.
- `cwd` 1.0.0: the command-line decoder of WAV files.
- TWIST Console: CW in Réception, in the toolbar and in Réglages ›
  Décodage (off by default; tone and width); its spots in the list, the
  journal and fbbspots / MQTT (mode "CW"), one per beacon every
  10 minutes at most.
- Windows installer: CW is a component, checked by default; the update
  brings it to an installation made before it existed.
- CI: the installers and the command-line tools of a pull request are
  kept as artifacts too (to try a branch before it is merged).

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
