#!/bin/bash
# build-tar.sh - makes dist/TWIST-Console-<version>-linux-x64.tar.gz, from
# the root of the repository, after "make":
#
#   TWIST-Console-<version>-linux-x64/
#     Twist, *.dll, ...   the application (.NET included: nothing to install)
#     lib*.so             the five libraries of the engine
#     outils/             twistd, operad, pi4d, cwd, twistenc, twistlive
#     twist-console       the command that starts it
#     install.sh          installs it (menu entry, command), or --uninstall
#     LISEZMOI.txt        how to (fr, en), TWIST-Console-Guide-utilisateur.pdf
#
# Needs: dotnet 8 SDK. The system gives FFTW 3, PortAudio 2, ICU, Hamlib.
set -euo pipefail

ver=$(sed -n 's#.*<Version>\(.*\)</Version>.*#\1#p' app/Twist.App/Twist.App.csproj)
name=TWIST-Console-$ver-linux-x64
out=dist/$name
rm -rf "$out" "dist/$name.tar.gz"
mkdir -p "$out/outils"

dotnet publish app/Twist.App -c Release -r linux-x64 --self-contained true -nologo -o "$out"
rm -f "$out"/*.pdb
cp libtwcore.so libtwist.so libopera.so libpi4.so libcw.so "$out/"
cp twistd operad pi4d cwd twistenc twistlive "$out/outils/"
cp installer/linux/twist-console installer/linux/install.sh \
   installer/linux/twist-console.desktop installer/linux/twist-console.png "$out/"
cp installer/linux/LISEZMOI.txt "$out/"
cp docs/TWIST-Console-Guide-utilisateur.pdf LICENSE "$out/"
cp third_party/deepcw/LICENSE "$out/LICENSE-DeepCW.txt"     # (the CW network's weights, in libcw)
chmod 755 "$out/Twist" "$out/twist-console" "$out/install.sh" "$out"/outils/*

# twistlive finds the libraries in the folder above it ($ORIGIN/..)
tar -C dist --owner=0 --group=0 -czf "dist/$name.tar.gz" "$name"
ls -l "dist/$name.tar.gz"
