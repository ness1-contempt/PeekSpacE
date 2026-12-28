<!--
SPDX-FileCopyrightText: 2026 ness1-contempt
SPDX-License-Identifier: GPL-2.0-or-later
-->

# PeekSpacE

Select a file in [Dolphin](https://apps.kde.org/dolphin/), press the **space bar** and see what is inside.
Press it again and the preview is gone.

PeekSpacE is a plugin for Dolphin, the KDE file manager, inspired by Quick Look on macOS.

*[Guida in italiano](README.it.md)*

![PeekSpacE previewing a picture, a PDF, a comic and an archive](docs/screenshot.png)

## What it shows

- **Images**, including SVG, with zoom
- **Text and source code**, with syntax highlighting
- **PDF**, with zoom, text selection and copy
- **Audio and video**, played with FFmpeg
- **Documents**: Word/Writer and Excel/Calc
- **3D models** you can rotate: STL, 3MF, OBJ, PLY, GLB, glTF, binary FBX
- **Archives** as a tree: open or drag out single files and folders without extracting the rest
- **Comics** (CBZ, CBR, CB7, CBT) and **books** (EPUB, MOBI, FB2)
- **Fonts**, as a specimen sheet
- **Folders and everything else**: icon and properties

## Dependencies

PeekSpacE needs **Plasma 6** and is built from source. It relies on these projects:

| Project | Used for |
|---|---|
| [Dolphin](https://apps.kde.org/dolphin/) | the file manager it plugs into, and its version control plugin interface |
| [Qt 6](https://www.qt.io/): Base, Declarative | the preview window, images and fonts |
| Qt PDF (part of Qt WebEngine) | drawing PDF pages |
| Qt Multimedia, with [FFmpeg](https://ffmpeg.org/) | audio and video |
| Qt Quick 3D | 3D models |
| KDE Frameworks 6: KArchive, KConfig, KCoreAddons, KI18n, KIO, KService | 3MF and EPUB files, settings, translations, file properties, opening files |
| KSyntaxHighlighting | colors in source code |
| [Poppler](https://poppler.freedesktop.org/) (Qt 6) | text selection and copy in PDFs |
| [libarchive](https://www.libarchive.org/) | archives and comics |
| [LibreOffice](https://www.libreoffice.org/), *optional* | Word/Writer and Excel/Calc documents |
| [MuPDF](https://mupdf.com/) tools, *optional* | EPUB, MOBI and FB2 books |
| CMake, Extra CMake Modules, a C++20 compiler, gettext | building only |

### Installing them

`install.sh` checks what is missing and prints the command for your distribution. The complete lists:

**Arch, Manjaro**

```
sudo pacman -S --needed gcc make cmake pkgconf gettext extra-cmake-modules dolphin karchive kconfig kcoreaddons ki18n \
    kio kservice syntax-highlighting qt6-base qt6-declarative qt6-multimedia qt6-multimedia-ffmpeg qt6-quick3d \
    qt6-webengine poppler-qt6 libarchive
sudo pacman -S --needed libreoffice-fresh mupdf-tools   # optional
```

**Debian, Ubuntu**

```
sudo apt install build-essential cmake pkgconf gettext extra-cmake-modules dolphin libdolphinvcs-dev \
    libkf6archive-dev libkf6config-bin libkf6coreaddons-dev libkf6i18n-dev libkf6kio-dev libkf6service-dev \
    libkf6syntaxhighlighting-dev qt6-base-dev qt6-declarative-dev qt6-multimedia-dev qt6-quick3d-dev qt6-pdf-dev \
    libpoppler-qt6-dev libarchive-dev qml6-module-qtquick-controls qml6-module-qtquick-window \
    qml6-module-qtquick3d qml6-module-qtmultimedia
sudo apt install libreoffice-writer libreoffice-calc mupdf-tools   # optional
```

**Fedora**

```
sudo dnf install gcc-c++ make cmake pkgconf-pkg-config gettext extra-cmake-modules dolphin dolphin-devel \
    kf6-karchive-devel kf6-kconfig kf6-kcoreaddons-devel kf6-ki18n-devel kf6-kio-devel kf6-kservice-devel \
    kf6-syntax-highlighting-devel qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtmultimedia-devel \
    qt6-qtquick3d-devel qt6-qtpdf-devel poppler-qt6-devel libarchive-devel
sudo dnf install libreoffice-writer libreoffice-calc mupdf   # optional
```

### Tested on

| System | Dolphin | Qt | |
|---|---|---|---|
| Manjaro | 26.12 | 6.12 | everyday use, all tests |
| Fedora 45 | 26.08 | 6.11 | build, install and basic previews |
| Ubuntu 26.04 LTS | 25.12 | 6.10 | build, install and basic previews |
| Debian 13 | 25.04 | 6.8 | build, install and interface tests |

Fedora, Ubuntu and Debian were tested in containers, without a real desktop session. Qt 6.8 is the oldest version
known to work, so Ubuntu 24.04 and Debian 12 are too old.
On Debian 13, mupdf-tools refuses some EPUB files with obfuscated fonts.

## Install

```
./install.sh
```

No sudo for the plugin itself: it is installed for your user only. **Log out and back in** the first time, then it works in your everyday Dolphin.

If the space bar still starts the selection mode, Dolphin has not found the plugin yet: log out and back in.

After a major system update it may stop loading: run `./install.sh` again.

To remove it: `./uninstall.sh`

### Turning it on and off

The installer enables it. You can switch it in Dolphin, in the **Context Menu** page of the settings: look for
**PeekSpacE**, then restart Dolphin. It is listed with the version control systems because that is the plugin type
it uses to get into Dolphin; it never touches your folders.

## Keys

| Key | Action |
|---|---|
| **Space**, **Esc** | open and close, close |
| **Arrows** | previous or next file |
| **PgUp / PgDn** | scroll; turn the page in comics |
| **Ctrl +**, **Ctrl -**, **Ctrl 0**, **Ctrl wheel** | zoom |
| **Ctrl C** | copy the selected text |
| **P**, **Ctrl ←**, **Ctrl →** | pause, back and forward 5 seconds |
| **Double click**, **Backspace** | in archives: open an inner file, back to the list |
| **Drag** | take out the file, the selected text or an archive entry |
| **Right click** | copy, open with the default application |

While PeekSpacE is enabled, the space bar no longer starts Dolphin's selection mode.

## Safety and limits

- Documents are converted by LibreOffice, and books by mutool, on a temporary copy, without macros and, where the
  system allows it, without network access.
- Files inside archives are extracted to a private temporary folder: up to 200 MB per file, 500 MB per dragged folder.
- DRM-protected books and password-protected archives cannot be opened.
- Not supported: presentations, `.blend`, DAE, text FBX, Draco or meshopt compressed glTF.

## How it works

Dolphin has no plugin type for previews, so PeekSpacE is loaded as a version control plugin and reads the selection
through `DolphinView::selectedItems()`, looked up at runtime because it has no public header. If a future Dolphin
removes it, the plugin switches itself off instead of crashing.

## Translations

Texts are in English in the code. Italian is included, in `po/it/peekspace.po`. To add a language, copy
`po/peekspace.pot` to `po/<language>/peekspace.po` and translate it.

## License

GPL-2.0-or-later, see [LICENSE](LICENSE). Some of the libraries it uses
(such as Qt Quick 3D) are available under GPL version 3, so the compiled plugin is distributed under its terms.

## Related projects

PeekSpacE is an independent project, not affiliated with KDE or Apple. The KDE community is working on its own
previewer, [Kiview](https://invent.kde.org/danagost/Kiview), meant to be integrated into Dolphin and Plasma.
If you want to help bring this feature to everyone, that is the place to go.

PeekSpacE was written with the help of an AI assistant (Claude).
