#!/bin/bash
# SPDX-FileCopyrightText: 2026 ness1-contempt
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds PeekSpacE and installs it for the current user only. No sudo.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
plugins="$HOME/.local/lib/qt6/plugins"
config="${XDG_CONFIG_HOME:-$HOME/.config}"
data="${XDG_DATA_HOME:-$HOME/.local/share}"

if [ "$(id -u)" = 0 ]; then
    echo "sudo is not needed: run ./install.sh as your own user."
    exit 1
fi

# Everything needed to build and run, by package manager. Unknown systems go straight to the build.
missing=()
if command -v pacman >/dev/null; then
    install="sudo pacman -S --needed"
    mapfile -t missing < <(pacman -T gcc make cmake pkgconf gettext extra-cmake-modules dolphin karchive kconfig kcoreaddons ki18n kio \
        kservice syntax-highlighting qt6-base qt6-declarative qt6-multimedia qt6-multimedia-ffmpeg qt6-quick3d qt6-webengine \
        poppler-qt6 libarchive)
elif command -v apt-get >/dev/null; then
    install="sudo apt install"
    for package in build-essential cmake pkgconf gettext extra-cmake-modules dolphin libdolphinvcs-dev libkf6archive-dev libkf6config-bin \
        libkf6coreaddons-dev libkf6i18n-dev libkf6kio-dev libkf6service-dev libkf6syntaxhighlighting-dev qt6-base-dev \
        qt6-declarative-dev qt6-multimedia-dev qt6-quick3d-dev qt6-pdf-dev libpoppler-qt6-dev libarchive-dev \
        qml6-module-qtquick-controls qml6-module-qtquick-window qml6-module-qtquick3d qml6-module-qtmultimedia; do
        dpkg-query -W -f '${Status}' "$package" 2>/dev/null | grep -q 'ok installed' || missing+=("$package")
    done
elif command -v dnf >/dev/null; then
    install="sudo dnf install"
    for package in gcc-c++ make cmake pkgconf-pkg-config gettext extra-cmake-modules dolphin dolphin-devel kf6-karchive-devel kf6-kconfig \
        kf6-kcoreaddons-devel kf6-ki18n-devel kf6-kio-devel kf6-kservice-devel kf6-syntax-highlighting-devel qt6-qtbase-devel \
        qt6-qtdeclarative-devel qt6-qtmultimedia-devel qt6-qtquick3d-devel qt6-qtpdf-devel poppler-qt6-devel libarchive-devel; do
        rpm -q --quiet --whatprovides "$package" || missing+=("$package")
    done
fi
if [ ${#missing[@]} -gt 0 ]; then
    echo "Some packages are missing. Install them with:"
    echo "  $install ${missing[*]}"
    exit 1
fi

echo "1/3  Building (about a minute)…"
log="$(mktemp)"
trap 'rm -f "$log"' EXIT
if ! { cmake -S "$here" -B "$here/build" -DCMAKE_BUILD_TYPE=Release && cmake --build "$here/build" -j"$(nproc)"; } >"$log" 2>&1; then
    tail -n 30 "$log"
    echo "Build failed: nothing was installed or changed."
    exit 1
fi

echo "2/3  Copying the plugin…"
# Copy next to it, then swap: a running Dolphin keeps using the old one safely.
mkdir -p "$plugins/dolphin/vcs"
cp "$here/build/bin/dolphin/vcs/peekspace.so" "$plugins/dolphin/vcs/.peekspace.new"
mv -f "$plugins/dolphin/vcs/.peekspace.new" "$plugins/dolphin/vcs/peekspace.so"
for language in "$here"/build/locale/*/; do
    target="$data/locale/$(basename "$language")/LC_MESSAGES"
    mkdir -p "$target"
    cp "$language/LC_MESSAGES/peekspace.mo" "$target/"
done

echo "3/3  Enabling it in Dolphin…"
mkdir -p "$config/plasma-workspace/env"
cat > "$config/plasma-workspace/env/peekspace.sh" <<'EOF'
# Created by install.sh of PeekSpacE: tells Qt where to find the plugin.
export QT_PLUGIN_PATH="$HOME/.local/lib/qt6/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
EOF
if [ -f "$config/dolphinrc" ] && [ ! -e "$config/dolphinrc.bak-peekspace" ]; then
    cp "$config/dolphinrc" "$config/dolphinrc.bak-peekspace"
fi
enabled="$(kreadconfig6 --file dolphinrc --group VersionControl --key enabledPlugins)"
case ",$enabled," in
    *,PeekSpacE,*) ;;
    *) kwriteconfig6 --file dolphinrc --group VersionControl --key enabledPlugins "${enabled:+$enabled,}PeekSpacE" ;;
esac

echo
echo "Done."
case ":${QT_PLUGIN_PATH:-}:" in
    *":$plugins:"*) echo "Close all Dolphin windows and open it again: select a file and press the space bar." ;;
    *) echo "ONE MORE STEP: log out and back in (only this once). Until then the space bar still starts Dolphin's selection mode."
       echo "Then select a file in Dolphin and press the space bar." ;;
esac
command -v soffice >/dev/null || echo "Optional: install LibreOffice to preview Word and Excel documents."
command -v mutool >/dev/null || echo "Optional: install mupdf-tools to preview EPUB books."
