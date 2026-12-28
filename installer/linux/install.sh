#!/bin/sh
# install.sh - installs TWIST Console from this folder (the extracted
# TWIST-Console-<version>-linux-x64.tar.gz):
#
#   ./install.sh               for you only: ~/.local/share/twist-console,
#                              the command ~/.local/bin/twist-console and
#                              the menu entry (no root rights needed)
#   sudo ./install.sh          for all the users: /opt/twist-console,
#                              /usr/local/bin/twist-console, the menu entry
#   ./install.sh --uninstall   removes it (sudo if installed so)
#
# An installation over an older version replaces it; the settings
# (~/.config/TWIST) and the journal (~/Documents/TWIST) are kept, also by
# --uninstall. Then it checks the libraries the program needs (FFTW,
# PortAudio, ICU) and Hamlib's rigctld, and gives the command that
# installs what is missing.
set -eu

src=$(dirname "$(readlink -f "$0")")
if [ "$(id -u)" = 0 ]; then
    dest=/opt/twist-console; bindir=/usr/local/bin
    apps=/usr/share/applications; icons=/usr/share/icons/hicolor/256x256/apps
else
    dest=${XDG_DATA_HOME:-$HOME/.local/share}/twist-console; bindir=$HOME/.local/bin
    apps=${XDG_DATA_HOME:-$HOME/.local/share}/applications
    icons=${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor/256x256/apps
fi

menus() {   # the menus see the new or removed entry at once
    command -v update-desktop-database >/dev/null && update-desktop-database -q "$apps" 2>/dev/null || true
    command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q -t "${icons%/256x256/apps}" 2>/dev/null || true
}

if [ "${1:-}" = "--uninstall" ]; then
    rm -rf "$dest"
    rm -f "$bindir/twist-console" "$apps/twist-console.desktop" "$icons/twist-console.png"
    menus
    echo "TWIST Console removed ($dest). Settings kept: ~/.config/TWIST"
    exit 0
fi

[ -x "$src/Twist" ] || { echo "Twist not found next to install.sh: run it from the extracted folder" >&2; exit 1; }

# the program: a new copy of the folder (an older version is replaced)
if [ "$src" != "$dest" ]; then
    rm -rf "$dest.new"
    mkdir -p "$(dirname "$dest")"
    cp -a "$src" "$dest.new"
    rm -rf "$dest"
    mv "$dest.new" "$dest"
fi
mkdir -p "$bindir" "$apps" "$icons"
ln -sf "$dest/twist-console" "$bindir/twist-console"
sed "s#@EXEC@#$dest/twist-console#" "$dest/twist-console.desktop" > "$apps/twist-console.desktop"
cp "$dest/twist-console.png" "$icons/twist-console.png"
menus
echo "TWIST Console installed in $dest"
echo "  menu: TWIST Console (Ham Radio / Sound & Video); command: twist-console"
case ":$PATH:" in *":$bindir:"*) ;; *) echo "  ($bindir is not in your PATH: start it from the menu, or $dest/twist-console)";; esac

# what the program needs from the system
missing=""
for f in "$dest"/libtwcore.so "$dest"/libtwist.so "$dest"/libopera.so "$dest"/libpi4.so "$dest"/libcw.so "$dest/outils/twistd"; do
    ldd "$f" 2>/dev/null | grep -q "not found" && missing="$missing $(ldd "$f" | awk '/not found/ {print $1}')"
done
missing=$(echo $missing | tr ' ' '\n' | sort -u | tr '\n' ' '); missing=$(echo $missing)
ldc=$(command -v ldconfig || echo /sbin/ldconfig)   # (in /sbin: not in a user's PATH)
"$ldc" -p 2>/dev/null | grep -q "libicuuc\.so" || missing=$(echo $missing libicuuc)
rig=""; command -v rigctld >/dev/null || rig=1
[ -z "$missing" ] && [ -z "$rig" ] && { echo "All the libraries it needs are there."; exit 0; }

echo
[ -n "$missing" ] && echo "Missing libraries: $missing (the program needs them)"
[ -n "$rig" ] && echo "rigctld (Hamlib) not found: needed only to drive the radio (CAT, PTT)"

# the packages that give them, by distribution
. /etc/os-release 2>/dev/null || true
case " ${ID:-} ${ID_LIKE:-} " in
    *" debian "*|*" ubuntu "*) fam=deb ;;
    *" fedora "*|*" rhel "*)   fam=rpm ;;
    *" arch "*)                fam=arch ;;
    *" suse "*|*" opensuse "*) fam=suse ;;
    *)                         fam="" ;;
esac
pkg() {   # pkg <what>: the package name for this distribution
    case "$fam:$1" in
        deb:fftw) echo libfftw3-double3 ;;      rpm:fftw) echo fftw-libs-double ;;
        arch:fftw) echo fftw ;;                 suse:fftw) echo "libfftw3-3 libfftw3_threads3" ;;
        deb:portaudio|suse:portaudio) echo libportaudio2 ;;
        rpm:portaudio|arch:portaudio) echo portaudio ;;
        deb:icu) apt-cache search --names-only '^libicu[0-9]+$' 2>/dev/null | sort -V | tail -n 1 | cut -d' ' -f1 | grep . || echo libicu-dev ;;
        rpm:icu|suse:icu) echo libicu ;;        arch:icu) echo icu ;;
        deb:hamlib) echo libhamlib-utils ;;     *:hamlib) echo hamlib ;;
    esac
}
want=""
case "$missing" in *fftw*) want="$want $(pkg fftw)";; esac
case "$missing" in *portaudio*) want="$want $(pkg portaudio)";; esac
case "$missing" in *icu*) want="$want $(pkg icu)";; esac
[ -n "$rig" ] && want="$want $(pkg hamlib)"
case "$fam" in
    deb)  echo "To install them:"; echo "  sudo apt install$want" ;;
    rpm)  echo "To install them:"; echo "  sudo dnf install$want" ;;
    arch) echo "To install them:"; echo "  sudo pacman -S$want" ;;
    suse) echo "To install them:"; echo "  sudo zypper install$want" ;;
    *)    echo "Install them with your distribution's packages: FFTW 3 (double, threads), PortAudio 2, ICU, Hamlib" ;;
esac
