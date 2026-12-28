<!--
SPDX-FileCopyrightText: 2026 ness1-contempt
SPDX-License-Identifier: GPL-2.0-or-later
-->

# PeekSpacE

*[English](README.md)*

Seleziona un file in Dolphin, premi **spazio** e lo vedi. Premi di nuovo spazio (o Esc) e sparisce.

![PeekSpacE mostra una foto, un PDF, un fumetto e un archivio](docs/screenshot.png)

## Installare

Apri un terminale in questa cartella (in Dolphin: `F4`) e scrivi:

```
./install.sh
```

Non serve sudo. Se manca qualche pacchetto, lo script si ferma e ti dà il comando per installarlo.
Funziona con Arch, Manjaro, Debian, Ubuntu e Fedora: gli elenchi completi sono in [Dipendenze](#dipendenze).

Poi **esci dalla sessione e rientra**: serve solo la prima volta. Da lì in poi funziona nel Dolphin di tutti i giorni.

## Abilitare e disabilitare

Lo script lo abilita da solo. Per controllare, o per spegnerlo e riaccenderlo:

1. in Dolphin apri il menu ☰ → **Configura** → **Configura Dolphin…**
2. vai alla pagina **Menu contestuale**
3. cerca **PeekSpacE** e metti o togli la spunta
4. chiudi e riapri Dolphin

Si trova tra i sistemi di controllo versione (come Git): è solo la porta da cui entra in Dolphin, le tue cartelle non vengono toccate.

## Comandi

| Tasto | Effetto |
|---|---|
| **Spazio**, **Esc** | apre e chiude, chiude |
| **Frecce** | file precedente o successivo |
| **PagSu / PagGiù** | scorre; nei fumetti volta pagina |
| **Ctrl +**, **Ctrl -**, **Ctrl 0**, **Ctrl rotella** | zoom |
| **Ctrl C** | copia il testo selezionato |
| **P**, **Ctrl ←**, **Ctrl →** | pausa, indietro e avanti di 5 secondi |
| **Doppio clic**, **Backspace** | negli archivi: apre un file interno, torna all'elenco |
| **Trascina** | porta fuori il file, il testo selezionato o una voce dell'archivio |
| **Tasto destro** | copia, apri con il programma predefinito |

## Che cosa mostra

Immagini e SVG, testo e codice, PDF, audio e video, font, documenti Word/Writer ed Excel/Calc, modelli 3D
(STL, 3MF, OBJ, PLY, GLB, glTF, FBX binario), archivi, fumetti (CBZ, CBR, CB7, CBT) e libri (EPUB, MOBI, FB2).
Per cartelle e altri file mostra le proprietà.

Facoltativi: **LibreOffice** per Word ed Excel, **mupdf-tools** per i libri. Senza, il resto funziona lo stesso.

## Dipendenze

Serve **Plasma 6**. PeekSpacE usa Dolphin, Qt 6 (Base, Declarative, PDF, Multimedia con FFmpeg, Quick 3D), KDE Frameworks 6
(KArchive, KConfig, KCoreAddons, KI18n, KIO, KService, KSyntaxHighlighting), Poppler e libarchive.
A che cosa serve ognuno è spiegato nel [README inglese](README.md#dependencies).

**Arch, Manjaro**

```
sudo pacman -S --needed gcc make cmake pkgconf gettext extra-cmake-modules dolphin karchive kconfig kcoreaddons ki18n \
    kio kservice syntax-highlighting qt6-base qt6-declarative qt6-multimedia qt6-multimedia-ffmpeg qt6-quick3d \
    qt6-webengine poppler-qt6 libarchive
sudo pacman -S --needed libreoffice-fresh mupdf-tools   # facoltativi
```

**Debian, Ubuntu**

```
sudo apt install build-essential cmake pkgconf gettext extra-cmake-modules dolphin libdolphinvcs-dev \
    libkf6archive-dev libkf6config-bin libkf6coreaddons-dev libkf6i18n-dev libkf6kio-dev libkf6service-dev \
    libkf6syntaxhighlighting-dev qt6-base-dev qt6-declarative-dev qt6-multimedia-dev qt6-quick3d-dev qt6-pdf-dev \
    libpoppler-qt6-dev libarchive-dev qml6-module-qtquick-controls qml6-module-qtquick-window \
    qml6-module-qtquick3d qml6-module-qtmultimedia
sudo apt install libreoffice-writer libreoffice-calc mupdf-tools   # facoltativi
```

**Fedora**

```
sudo dnf install gcc-c++ make cmake pkgconf-pkg-config gettext extra-cmake-modules dolphin dolphin-devel \
    kf6-karchive-devel kf6-kconfig kf6-kcoreaddons-devel kf6-ki18n-devel kf6-kio-devel kf6-kservice-devel \
    kf6-syntax-highlighting-devel qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtmultimedia-devel \
    qt6-qtquick3d-devel qt6-qtpdf-devel poppler-qt6-devel libarchive-devel
sudo dnf install libreoffice-writer libreoffice-calc mupdf   # facoltativi
```

Provato su Manjaro (uso quotidiano) e, in contenitori, su Fedora 45, Ubuntu 26.04 e Debian 13.
Serve almeno Qt 6.8: Ubuntu 24.04 e Debian 12 sono troppo vecchi.

## Se smette di funzionare

Può succedere dopo un aggiornamento importante del sistema: rilancia `./install.sh`, poi chiudi e riapri Dolphin.
Conserva quindi questa cartella.

Se lo spazio attiva ancora la modalità selezione, Dolphin non ha trovato il plugin: esci dalla sessione e rientra.

Se ancora non va, apri Dolphin da terminale con `dolphin` e guarda se compare una riga con `PeekSpacE`.

## Disinstallare

```
./uninstall.sh
```

## Che cosa cambia nel sistema

- `~/.local/lib/qt6/plugins/dolphin/vcs/peekspace.so`: il plugin
- `~/.config/plasma-workspace/env/peekspace.sh`: dice a Qt dove trovarlo
- `~/.config/dolphinrc`: aggiunge `PeekSpacE` a `enabledPlugins` (copia di prima in `dolphinrc.bak-peekspace`)
- `~/.local/share/locale/it/LC_MESSAGES/peekspace.mo`: la traduzione italiana

Nient'altro. In Dolphin lo spazio non attiva più la modalità selezione finché il plugin è abilitato.

## Licenza

GPL-2.0-or-later, firmata ness1-contempt. Progetto indipendente, non affiliato a KDE o Apple.
La comunità KDE sta lavorando a una propria anteprima, [Kiview](https://invent.kde.org/danagost/Kiview), pensata per Dolphin e Plasma.

PeekSpacE è stato scritto con l'aiuto di un assistente IA (Claude).
