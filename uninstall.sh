#!/bin/bash
# SPDX-FileCopyrightText: 2026 ness1-contempt
# SPDX-License-Identifier: GPL-2.0-or-later
# Removes PeekSpacE from Dolphin. The sources in this folder stay.
set -euo pipefail
config="${XDG_CONFIG_HOME:-$HOME/.config}"
data="${XDG_DATA_HOME:-$HOME/.local/share}"
enabled="$(kreadconfig6 --file dolphinrc --group VersionControl --key enabledPlugins)"
rest="$(printf '%s' "$enabled" | tr ',' '\n' | { grep -vx PeekSpacE || true; } | paste -sd, -)"
if [ -n "$rest" ]; then
    kwriteconfig6 --file dolphinrc --group VersionControl --key enabledPlugins "$rest"
elif [ -n "$enabled" ]; then
    kwriteconfig6 --file dolphinrc --group VersionControl --key enabledPlugins --delete
fi
rm -f "$HOME/.local/lib/qt6/plugins/dolphin/vcs/peekspace.so" "$config/plasma-workspace/env/peekspace.sh" "$data"/locale/*/LC_MESSAGES/peekspace.mo
echo "PeekSpacE has been removed. Close and reopen Dolphin to finish."
