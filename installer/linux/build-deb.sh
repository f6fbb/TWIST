#!/bin/bash
# build-deb.sh - makes dist/TWIST-Console-<version>-linux-amd64.deb, the
# Debian/Ubuntu package, from the folder that build-tar.sh made (run it
# first). From the root of the repository:
#
#   /opt/twist-console/        the application, the libraries, outils/
#   /usr/bin/twist-console     the command (a link to the launcher)
#   /usr/share/applications/twist-console.desktop, the icon, the doc
#
# Installed with   sudo apt install ./TWIST-Console-<version>-linux-amd64.deb
# (apt installs the dependencies: FFTW, PortAudio, ICU, X11, Fontconfig;
# Hamlib is recommended); removed with   sudo apt remove twist-console.
# The menus see it at once: the triggers of desktop-file-utils and of the
# icon theme run by themselves.
#
# Needs: dpkg-deb (any Debian/Ubuntu).
set -euo pipefail

ver=$(sed -n 's#.*<Version>\(.*\)</Version>.*#\1#p' app/Twist.App/Twist.App.csproj)
src=dist/TWIST-Console-$ver-linux-x64
[ -x "$src/Twist" ] || { echo "build-deb: $src missing, run installer/linux/build-tar.sh first" >&2; exit 1; }
# Debian sorts "1.0.0-rc.1" after "1.0.0": a pre-release is written 1.0.0~rc.1
debver=${ver/-/\~}
pkg=dist/deb
rm -rf "$pkg" "dist/TWIST-Console-$ver-linux-amd64.deb"

# the application: the folder of the archive, without what only the
# archive needs (install.sh and the menu entry's template)
mkdir -p "$pkg/opt" "$pkg/usr/bin" "$pkg/usr/share/applications" \
         "$pkg/usr/share/icons/hicolor/256x256/apps" "$pkg/usr/share/doc/twist-console" "$pkg/DEBIAN"
cp -a "$src" "$pkg/opt/twist-console"
rm -f "$pkg/opt/twist-console/install.sh" "$pkg/opt/twist-console/twist-console.desktop" \
      "$pkg/opt/twist-console/LISEZMOI.txt" "$pkg/opt/twist-console/LICENSE"
ln -s ../../opt/twist-console/twist-console "$pkg/usr/bin/twist-console"
sed 's#@EXEC@#/usr/bin/twist-console#' installer/linux/twist-console.desktop \
    > "$pkg/usr/share/applications/twist-console.desktop"
cp installer/linux/twist-console.png "$pkg/usr/share/icons/hicolor/256x256/apps/"
cat > "$pkg/usr/share/doc/twist-console/copyright" <<COPY
TWIST Console - https://github.com/f6fbb/TWIST
Copyright (C) 2026 Jean-Paul Roubelat (F6FBB)
License: GPL-3+ (/usr/share/common-licenses/GPL-3)
The OPERA classic coding chain comes from the GPL sources of F4GCB and
7L1RLL; the PI4 decoder after JT4 of WSJT-X (K1JT): see CREDITS.md in the
sources. The .NET runtime included is MIT licensed (Microsoft).
The CW network's weights in libcw.so are DeepCW's (e04, MIT licence):
/opt/twist-console/LICENSE-DeepCW.txt.
COPY
cp docs/TWIST-Console-Guide-utilisateur.pdf "$pkg/usr/share/doc/twist-console/"

size=$(du -sk --exclude=DEBIAN "$pkg" | cut -f1)
cat > "$pkg/DEBIAN/control" <<CTRL
Package: twist-console
Version: $debver
Architecture: amd64
Maintainer: Jean-Paul Roubelat (F6FBB) <58735763+GiPe66@users.noreply.github.com>
Installed-Size: $size
Depends: libc6 (>= 2.34), libfftw3-double3, libportaudio2, libicu78 | libicu77 | libicu76 | libicu75 | libicu74 | libicu73 | libicu72 | libicu71 | libicu70, libfontconfig1, libx11-6, libice6, libsm6
Recommends: libhamlib-utils
Section: hamradio
Priority: optional
Homepage: https://github.com/f6fbb/TWIST
Description: weak-signal beacons: TWIST, OPERA, PI4 and CW, receive and transmit
 TWIST Console receives and transmits the amateur radio weak-signal beacon
 modes TWIST (S and L frames), OPERA, PI4 and the CW of beacons: continuous decoding of the
 sound card or of WAV files, waterfall, spots list and journal,
 publication (MQTT, fbbspots), radio through Hamlib (rigctld), beacon
 sequences. With the command-line decoders twistd, operad, pi4d and cwd
 (/opt/twist-console/outils).
CTRL

dpkg-deb --root-owner-group -Zxz --build "$pkg" "dist/TWIST-Console-$ver-linux-amd64.deb"
rm -rf "$pkg"
ls -l "dist/TWIST-Console-$ver-linux-amd64.deb"
