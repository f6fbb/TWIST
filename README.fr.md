# TWIST Console

*[English](README.md) · Français*

Par **Jean-Paul Roubelat, F6FBB** ([GiPe66](https://github.com/GiPe66)).

Balises pour signaux faibles en VHF/UHF/SHF : les modes de balise en
tout ou rien (OOK) **TWIST**, et **TWIST Console**, une application de
bureau pour les recevoir et les émettre, avec **OPERA** et **PI4**.

TWIST garde la modulation des balises OPERA (tout ou rien, éléments
Manchester de 0,128 s en Op05, trames non synchronisées) et remplace
seulement la chaîne de codage par un code LDPC et un CRC-16 :

| Trame | Contenu | Trame (Op05) | Code | Sensibilité (50 %) |
|---|---|---|---|---|
| OPERA (classique) | indicatif | 239 éléments, 30,6 s | 17 × [7,3] + CRC 16+3 | -21,4 dB |
| **TWIST S** | indicatif | 239 éléments, 30,6 s | LDPC (119, 44) + CRC-16 | **-22,2 dB** |
| **TWIST L** | indicatif + locator (6 caractères) | 321 éléments, 41,1 s | LDPC (160, 69) + CRC-16 | **-21,4 dB** |

(SNR de la porteuse émise dans 2500 Hz, récepteur à l'aveugle complet,
bruit blanc.) Les trames sont définies dans
[`docs/PROTOCOL.md`](docs/PROTOCOL.md) (en anglais).

Le **PI4** (PharusIgnis4, Bo Hansen OZ2M : 4-FSK, synchronisé sur la
minute) est décodé aussi, dans sa propre zone (porteuse 800 ± 150 Hz par
défaut) : 50 % décodé vers -23,6 dB, 100 % à partir de -22 dB.

## Téléchargement — Windows, Linux, macOS

TWIST Console fonctionne sur les trois systèmes ; chaque
[version publiée](https://github.com/f6fbb/TWIST/releases) contient de
quoi l'installer :

| Système | Quoi installer |
|---|---|
| **Windows** 10 / 11 (64 bits) | `TWIST-Console-<version>-setup.exe` : l'application, ses bibliothèques, Hamlib et les décodeurs, sans droits d'administrateur. Ensuite, le programme propose lui-même les nouvelles versions. |
| **macOS** 10.15 ou plus récent (Intel ; sur Apple Silicon par Rosetta 2, pas encore essayé) | `TWIST-Console-<version>-mac-intel.dmg` : glisser TWIST Console dans Applications ; la première fois, autoriser son ouverture (voir plus bas). |
| **Linux** Debian, Ubuntu, Mint… (x86-64 ; Ubuntu 22.04, Debian 12 ou plus récent) | `TWIST-Console-<version>-linux-amd64.deb` : `sudo apt install ./TWIST-Console-<version>-linux-amd64.deb` l'installe avec ce qu'il demande (FFTW, PortAudio ; Hamlib recommandé) ; entrée de menu et commande `twist-console` ; `sudo apt remove twist-console` le désinstalle. |
| **Linux**, autres distributions (x86-64) | `TWIST-Console-<version>-linux-x64.tar.gz` : l'extraire, puis `./install.sh` (entrée de menu et commande `twist-console`, sans droits root) ; il indique les paquets système manquants et comment les installer. Ou compilé depuis les sources, voir [Compilation](#compilation). |

Les décodeurs `twistd`, `operad`, `pi4d` et `cwd` sont fournis avec
l'installation Windows et les paquets Linux (dossier `outils`), et
compilés par `make` sous Linux et macOS. L'installation Windows est signée (*Open Source
Developer Jean-Paul Roubelat*, Certum) ; l'application macOS ne l'est
pas. Windows peut encore prévenir la première fois, et macOS demande
d'autoriser l'application, voir
[Avertissements de sécurité à l'installation](#avertissements-de-sécurité-à-linstallation).

## TWIST Console

L'application (C# .NET 8 + Avalonia ; Windows 10/11, Linux, macOS)
décode la carte son en continu (ou un fichier WAV), affiche un
waterfall et les spots, les publie (MQTT, base de spots fbbspots),
pilote la radio par Hamlib et émet une séquence de balise (trames
TWIST, OPERA, PI4, CW, porteuse). Son guide de l'utilisateur est
[`docs/TWIST-Console-Guide-utilisateur.pdf`](docs/TWIST-Console-Guide-utilisateur.pdf) ;
les sources sont dans [`app/`](app/README.md).

À l'installation, OPERA, PI4 et CW sont trois composants, cochés par
défaut ; TWIST est toujours installé ; l'application ne montre que les
protocoles dont la bibliothèque est là.

## Bibliothèques et décodeurs

Le moteur est fait de cinq bibliothèques en C, les protocoles
indépendants les uns des autres ([`docs/LIBTWIST.md`](docs/LIBTWIST.md)) :

| Bibliothèque | En-tête | Contenu |
|---|---|---|
| `libtwcore` | `core/twcore.h` | audio (PortAudio), émission, détection de manipulation, arbitrage - aucun protocole |
| `libtwist` | `core/libtwist.h` | TWIST S et TWIST L : décodeur et codeur |
| `libopera` | `core/twcl.h` | la trame OPERA classique : décodeur (avec la recherche approfondie des indicatifs connus) et codeur |
| `libpi4` | `core/libpi4.h` | PI4 : décodeur et codeur |
| `libcw` | `core/libcw.h` | le CW des balises qui émettent aussi une porteuse longue à chaque cycle (TWIST-Keyer, FbBalise) : décodeur, les copies additionnées sur les cycles |

et quatre décodeurs en ligne de commande, un par protocole, qui lisent
un fichier WAV (audio BLU ou I/Q ; `cwd` : audio BLU) :

```
twistd  [options] fichier.wav     TWIST S, TWIST L
operad  [options] fichier.wav     OPERA (trame classique)
pi4d    [options] fichier.wav     PI4
cwd     [options] fichier.wav     CW des balises (plusieurs minutes : les cycles sont additionnés)
```

```
$ twistd -T 120000 balise.wav
120000 -21 34.1 1520 TWIST S : F6FBB
120000 -21 66.7 1520 TWIST L : F1HDI JN18CS
$ operad -T 120000 balise.wav
120000 -21  1.5 1520 OPERA 05 : F5ZZO
$ pi4d -T 120000 pi4.wav
120000 -11  1.4  798 : F5ZZO
$ cwd -T 120000 keyer.wav
120000 -17  78.4  800 CW+ : 11.7V
120000 -17 502.5  800 CW  : F5ZZO JN03XX
```

`-h` donne les options de chacun. Chaque décodeur a sa propre version, changée seulement quand il change (`-V` ; `-v` affiche aussi la version de TWIST Console qui l'accompagne). Détails :
[`docs/RECEIVER.md`](docs/RECEIVER.md) (en anglais).

## Contenu

| Chemin | Contenu |
|---|---|
| `core/` | le moteur (C, FFTW3) : traitement du signal commun, les trois protocoles, l'API des bibliothèques |
| `cli/` | `twistd` et `operad` (une seule source), `pi4d`, `cwd`, `twistenc` (éléments ou symboles d'une trame, `-w` en audio), `twistlive` (décodage continu et émission en ligne de commande) |
| `bindings/csharp/` | déclarations C# des bibliothèques, et une démonstration en console |
| `app/` | TWIST Console (C# .NET 8 + Avalonia), voir [`app/README.md`](app/README.md) |
| `installer/` | installation Windows (Inno Setup) et macOS |
| `firmware/` | codeur C autonome des trames TWIST pour les balises (ESP32, Arduino…), sans dépendance |
| `tools/` | générateur de tables (à ne pas relancer), codeur de référence indépendant en Python |
| `tests/` | tests automatiques, simulateurs, enregistrements réels |
| `docs/` | protocole, récepteur, bibliothèques, compilation sous Windows, guide de l'utilisateur |

## Compilation

Linux :

```
sudo apt install build-essential libfftw3-dev portaudio19-dev pkg-config
make                 # twistd, operad, pi4d, cwd, twistenc, twistlive + les cinq bibliothèques
make test            # tests automatiques
sudo make install    # /usr/local/bin, lib, include

sudo apt install dotnet-sdk-8.0
cd app && dotnet run --project Twist.App
```

Windows : MSYS2 UCRT64 (`pacman -S mingw-w64-ucrt-x86_64-gcc
mingw-w64-ucrt-x86_64-fftw mingw-w64-ucrt-x86_64-portaudio make`, puis
`make CC=gcc`), ou CMake + Visual Studio, voir
[`docs/WINDOWS.md`](docs/WINDOWS.md). La CI construit l'installation
de TWIST Console ; chaque version publiée la contient.

## Avertissements de sécurité à l'installation

Ne téléchargez TWIST Console que depuis les
[versions publiées](https://github.com/f6fbb/TWIST/releases) de ce
dépôt ; chaque fichier y montre son empreinte `sha256`.

### Windows

L'installation est signée par un certificat de signature de code
délivré par Certum à **Open Source Developer Jean-Paul Roubelat** (à
partir de la version 1.0.0-rc.1) : clic droit sur le fichier ›
Propriétés › **Signatures numériques** le montre. Windows juge un
nouveau certificat sur sa réputation, qui se construit au fil des
téléchargements des installations signées : pendant les premières
versions, il peut encore prévenir.

1. **Le navigateur** peut dire que le fichier « n'est pas couramment
   téléchargé » :
   - Edge : les **…** à côté du fichier › **Conserver**, puis **Afficher
     plus** › **Conserver quand même** ;
   - Chrome, Firefox : **Conserver**.
2. **SmartScreen** peut afficher « Windows a protégé votre ordinateur » :
   vérifier que l'éditeur affiché est *Open Source Developer Jean-Paul
   Roubelat*, puis **Informations complémentaires** › **Exécuter quand
   même**.
3. **Contrôle intelligent des applications** (Windows 11 ; « Le Contrôle
   intelligent des applications a bloqué une application potentiellement
   dangereuse », sans bouton *Exécuter quand même*) : il bloque les
   programmes qu'il ne connaît pas encore, et les programmes contenus
   dans l'installation (`Twist.exe`, les décodeurs) ne sont pas encore
   signés. Le seul moyen est de le désactiver : Sécurité Windows ›
   Contrôle des applications et du navigateur › Paramètres du contrôle
   intelligent des applications › **Désactivé**. Sur certaines versions
   de Windows, on ne peut plus le réactiver sans réinstaller Windows : à
   décider en connaissance de cause.
4. Si un **antivirus** met l'installation ou `Twist.exe` en quarantaine
   (une fausse alerte), la restaurer et ajouter une exception, ou nous
   le signaler.

Les mises à jour proposées par le programme lui-même (bouton
*Installer*) ne redemandent rien.

Pour vérifier un téléchargement (PowerShell), comparer avec le `sha256`
affiché sur la page de la version :

```
Get-FileHash .\TWIST-Console-<version>-setup.exe
```

### macOS

L'application n'est pas signée par Apple (il faudrait pour cela un
compte développeur Apple) : macOS refuse sa première ouverture tant
qu'elle n'est pas autorisée.

1. Ouvrir le `.dmg` et glisser TWIST Console dans Applications.
2. La première ouverture est refusée (« Apple n'a pas pu vérifier… ») :
   cliquer sur **Terminé** (et non *Placer dans la corbeille*), puis :
   - **macOS 15 Sequoia ou plus récent** : Réglages Système ›
     **Confidentialité et sécurité**, en bas « TWIST Console a été
     bloqué… » › **Ouvrir quand même**, le mot de passe, puis **Ouvrir** ;
   - **macOS 10.15 à 14** : clic droit (ou Ctrl-clic) sur TWIST Console
     dans Applications › **Ouvrir**, puis **Ouvrir** ; ou Préférences
     Système › Sécurité et confidentialité › **Ouvrir quand même**.
3. Si macOS dit que TWIST Console « est endommagé et ne peut pas être
   ouvert », dans le Terminal :

   ```
   xattr -dr com.apple.quarantine "/Applications/TWIST Console.app"
   ```

Ce n'est à faire qu'une fois ; les ouvertures suivantes sont normales.

Pour vérifier un téléchargement : `shasum -a 256 TWIST-Console-<version>-mac-intel.dmg`.

## Licence et crédits

Copyright © 2026 Jean-Paul Roubelat (F6FBB). GNU GPL v3 (voir [`LICENSE`](LICENSE)). OPERA est le mode de balise
d'EA5HVK ; la chaîne de codage classique vient des sources GPL de F4GCB
et 7L1RLL. Le PI4 est le mode d'OZ2M, son décodeur d'après le JT4 de
WSJT-X (K1JT). Voir [`CREDITS.md`](CREDITS.md).
