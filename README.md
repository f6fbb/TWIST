# TWIST Console

*English · [Français](README.fr.md)*

By **Jean-Paul Roubelat, F6FBB** ([GiPe66](https://github.com/GiPe66)).

Weak-signal beacons for VHF/UHF/SHF: the **TWIST** on/off-keyed (OOK)
beacon modes, and **TWIST Console**, a desktop application to receive
and transmit them, together with **OPERA** and **PI4**.

TWIST keeps the modulation of the OPERA beacons (on/off keying,
Manchester chips of 0.128 s in Op05, asynchronous frames) and replaces
only the coding chain with an LDPC code and a CRC-16:

| Frame | Content | Frame (Op05) | Code | Sensitivity (50 %) |
|---|---|---|---|---|
| OPERA (classic) | callsign | 239 chips, 30.6 s | 17 × [7,3] + CRC 16+3 | -21.4 dB |
| **TWIST S** | callsign | 239 chips, 30.6 s | LDPC (119, 44) + CRC-16 | **-22.2 dB** |
| **TWIST L** | callsign + locator (6 chars) | 321 chips, 41.1 s | LDPC (160, 69) + CRC-16 | **-21.4 dB** |

(carrier-on SNR in 2500 Hz, full blind receiver, white noise.) The
frames are defined in [`docs/PROTOCOL.md`](docs/PROTOCOL.md).

**PI4** (PharusIgnis4, Bo Hansen OZ2M: 4-FSK, synchronous on the
minute) is decoded too, in its own zone (carrier 800 ± 150 Hz by
default): 50 % decoded at about -23.6 dB, 100 % from -22 dB.

## Download — Windows, Linux, macOS

TWIST Console runs on the three systems; each
[Release](https://github.com/f6fbb/TWIST/releases) carries what to
install:

| System | What to install |
|---|---|
| **Windows** 10 / 11 (64 bits) | `TWIST-Console-<version>-setup.exe`: the application, its libraries, Hamlib and the decoders, no administrator rights needed. Afterwards the program offers the new versions itself. |
| **macOS** 10.15 or later (Intel; on Apple Silicon through Rosetta 2, not tested yet) | `TWIST-Console-<version>-mac-intel.dmg`: drag TWIST Console into Applications; the first time, allow it to open (see below). |
| **Linux** Debian, Ubuntu, Mint… (x86-64; Ubuntu 22.04, Debian 12 or later) | `TWIST-Console-<version>-linux-amd64.deb`: `sudo apt install ./TWIST-Console-<version>-linux-amd64.deb` installs it with what it needs (FFTW, PortAudio; Hamlib recommended); menu entry and `twist-console` command; `sudo apt remove twist-console` removes it. |
| **Linux**, other distributions (x86-64) | `TWIST-Console-<version>-linux-x64.tar.gz`: extract it, then `./install.sh` (menu entry and `twist-console` command, no root rights needed); it tells which system packages are missing and how to install them. Or built from the sources, see [Build](#build). |

The decoders `twistd`, `operad`, `pi4d` and `cwd` come with the Windows
installer and the Linux packages (`outils` folder), and are built by
`make` on Linux and macOS.
The Windows installer is signed (*Open Source Developer Jean-Paul
Roubelat*, Certum); the macOS application is not. Windows may still warn
the first time, and macOS asks to allow the application, see
[Security warnings at installation](#security-warnings-at-installation).

## TWIST Console

The application (C# .NET 8 + Avalonia; Windows 10/11, Linux, macOS)
decodes the sound card continuously (or a WAV file), shows a waterfall
and the spots, publishes them (MQTT, the spot database fbbspots),
drives the radio through Hamlib and transmits a beacon sequence (TWIST,
OPERA, PI4 frames, CW, carrier). Its user's guide (French) is
[`docs/TWIST-Console-Guide-utilisateur.pdf`](docs/TWIST-Console-Guide-utilisateur.pdf);
the sources are in [`app/`](app/README.md).

At installation, OPERA, PI4 and CW are three components, checked by
default: TWIST is always installed; the application shows only the
protocols whose library is there.

## Libraries and decoders

The engine is five C libraries, the protocols independent of each
other ([`docs/LIBTWIST.md`](docs/LIBTWIST.md)):

| Library | Header | Content |
|---|---|---|
| `libtwcore` | `core/twcore.h` | audio (PortAudio), transmission, keying detector, arbitration - no protocol |
| `libtwist` | `core/libtwist.h` | TWIST S and TWIST L: decoder and encoder |
| `libopera` | `core/twcl.h` | the classic OPERA frame: decoder (with the deep search for known callsigns) and encoder |
| `libpi4` | `core/libpi4.h` | PI4: decoder and encoder |
| `libcw` | `core/libcw.h` | the CW of beacons that also send a long carrier in each cycle (TWIST-Keyer, FbBalise): decoder, the copies added up over the cycles |

and four command-line decoders, one per protocol, reading a WAV file
(SSB audio or I/Q; `cwd`: SSB audio):

```
twistd  [options] file.wav     TWIST S, TWIST L
operad  [options] file.wav     OPERA (classic frame)
pi4d    [options] file.wav     PI4
cwd     [options] file.wav     CW of beacons (several minutes: the cycles are added up)
```

```
$ twistd -T 120000 beacon.wav
120000 -21 34.1 1520 TWIST S : F6FBB
120000 -21 66.7 1520 TWIST L : F1HDI JN18CS
$ operad -T 120000 beacon.wav
120000 -21  1.5 1520 OPERA 05 : F5ZZO
$ pi4d -T 120000 pi4.wav
120000 -11  1.4  798 : F5ZZO
$ cwd -T 120000 keyer.wav
120000 -17  78.4  800 CW+ : 11.7V
120000 -17 502.5  800 CW  : F5ZZO JN03XX
```

`-h` lists the options of each. Each decoder has its own version, raised only when it changes (`-V`; `-v` also shows the version of TWIST Console it comes with). Details: [`docs/RECEIVER.md`](docs/RECEIVER.md).

## Contents

| Path | Content |
|---|---|
| `core/` | the engine (C, FFTW3): common signal processing, the three protocols, the libraries' API |
| `cli/` | `twistd` and `operad` (one source), `pi4d`, `cwd`, `twistenc` (frame chips or symbols, `-w` audio), `twistlive` (continuous decoder and transmitter on the command line) |
| `bindings/csharp/` | C# declarations of the libraries, and a console demo |
| `app/` | TWIST Console (C# .NET 8 + Avalonia), see [`app/README.md`](app/README.md) |
| `installer/` | Windows (Inno Setup) and macOS packaging |
| `firmware/` | stand-alone C encoder of the TWIST frames for beacons (ESP32, Arduino…), no dependency |
| `tools/` | table generator (do not re-run), an independent Python reference encoder |
| `tests/` | self-checking test suite, simulators, real off-air recordings |
| `docs/` | protocol, receiver, libraries, Windows build, user's guide |

## Build

Linux:

```
sudo apt install build-essential libfftw3-dev portaudio19-dev pkg-config
make                 # twistd, operad, pi4d, cwd, twistenc, twistlive + the five libraries
make test            # self-checking suite
sudo make install    # /usr/local/bin, lib, include

sudo apt install dotnet-sdk-8.0
cd app && dotnet run --project Twist.App
```

Windows: MSYS2 UCRT64 (`pacman -S mingw-w64-ucrt-x86_64-gcc
mingw-w64-ucrt-x86_64-fftw mingw-w64-ucrt-x86_64-portaudio make`, then
`make CC=gcc`), or CMake + Visual Studio, see
[`docs/WINDOWS.md`](docs/WINDOWS.md). The CI builds the installer of
TWIST Console; each Release carries it.

## Security warnings at installation

Download TWIST Console only from the
[Releases](https://github.com/f6fbb/TWIST/releases) of this repository;
each file there shows its `sha256` fingerprint.

### Windows

The installer is signed with a code signing certificate issued by
Certum to **Open Source Developer Jean-Paul Roubelat** (from version
1.0.0-rc.1): right click on the file › Properties › **Digital
Signatures** shows it. Windows judges a new certificate by its
reputation, built as the signed installers are downloaded: during the
first versions it may still warn.

1. **The browser** may say that the file "isn't commonly downloaded":
   - Edge: the **…** next to the file › **Keep**, then **Show more** ›
     **Keep anyway**;
   - Chrome, Firefox: **Keep**.
2. **SmartScreen** may show "Windows protected your PC": check that the
   publisher shown is *Open Source Developer Jean-Paul Roubelat*, then
   **More info** › **Run anyway**.
3. **Smart App Control** (Windows 11; "Smart App Control blocked an app
   that may be unsafe", with no *Run anyway* button): it blocks the
   programs it does not know yet, and the programs inside the installer
   (`Twist.exe`, the decoders) are not signed yet. The only way is to
   turn it off: Windows Security › App & browser control › Smart App
   Control settings › **Off**. On some versions of Windows it cannot be
   turned on again without reinstalling Windows: decide knowingly.
4. If an **antivirus** puts the installer or `Twist.exe` in quarantine (a
   false positive), restore it and add an exception, or tell us in an
   issue.

The updates offered by the program itself (the *Installer* button) do
not ask again.

To check a download (PowerShell), compare with the `sha256` shown on
the Release page:

```
Get-FileHash .\TWIST-Console-<version>-setup.exe
```

### macOS

The application is not signed by Apple (an Apple developer account is
needed for that): macOS refuses its first opening until it is allowed.

1. Open the `.dmg` and drag TWIST Console into Applications.
2. The first opening is refused ("Apple could not verify…"): click
   **Done** (not *Move to Bin*), then:
   - **macOS 15 Sequoia or later**: System Settings › **Privacy &
     Security**, at the bottom "TWIST Console was blocked…" › **Open
     Anyway**, your password, then **Open**;
   - **macOS 10.15 to 14**: right click (or Ctrl-click) on TWIST Console
     in Applications › **Open**, then **Open**; or System Preferences ›
     Security & Privacy › **Open Anyway**.
3. If macOS says that TWIST Console "is damaged and can't be opened", in
   Terminal:

   ```
   xattr -dr com.apple.quarantine "/Applications/TWIST Console.app"
   ```

This is needed only once; the next openings are normal.

To check a download: `shasum -a 256 TWIST-Console-<version>-mac-intel.dmg`.

## Licence and credits

Copyright © 2026 Jean-Paul Roubelat (F6FBB). GNU GPL v3 (see [`LICENSE`](LICENSE)). OPERA is the beacon mode of
EA5HVK; the classic coding chain comes from the GPL sources of F4GCB
and 7L1RLL. PI4 is the mode of OZ2M, its decoder after JT4 of WSJT-X
(K1JT). See [`CREDITS.md`](CREDITS.md).

---

*French version: [README.fr.md](README.fr.md).*
