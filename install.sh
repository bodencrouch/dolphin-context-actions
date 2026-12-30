#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

# Installing as root writes into root's ~/.local while the plugin step still
# needs sudo on its own. Refuse rather than mix the two.
if [ "$(id -u)" -eq 0 ]; then
    echo "Do not run this installer as root (or via sudo/pkexec)." >&2
    echo "It calls sudo itself for the one step that needs it." >&2
    exit 1
fi

SERVICEDIR="${HOME}/.local/share/kio/servicemenus"
CONFIGDIR="${HOME}/.config/dolphin-context-actions"
REGISTRY_SRC="assets/conversions.json"
REGISTRY_DST="${CONFIGDIR}/conversions.json"
CONVERTERBIN="${HOME}/.local/bin/dolphin-context-actions"
HELPERBUILDDIR="build/helper"

install_helper() {
    echo "Installing C++ helper..."
    cmake -S . -B "$HELPERBUILDDIR" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$HELPERBUILDDIR" --parallel --target dolphin-context-actions
    cmake --install "$HELPERBUILDDIR" --prefix "$HOME/.local"
}

install_service_menus() {
    mkdir -p "$SERVICEDIR" "$CONFIGDIR"

    local desktop_files=(
        "servicemenus/dolphin-context-actions.desktop"
        "servicemenus/dolphin-audio-converter.desktop"
    )

    for f in "${desktop_files[@]}"; do
        local basename
        basename="$(basename "$f")"
        local dest="${SERVICEDIR}/${basename}"

        if [ -f "$dest" ]; then
            if cmp -s "$f" "$dest"; then
                echo "  ${basename} already up to date."
            else
                echo "  Updating ${basename}..."
            fi
            cp "$f" "$dest"
            chmod +x "$dest"
        else
            echo "  Installing ${basename}..."
            cp "$f" "$dest"
            chmod +x "$dest"
        fi
    done

    if [ ! -f "$REGISTRY_DST" ]; then
        cp "$REGISTRY_SRC" "$REGISTRY_DST"
    fi

    "$CONVERTERBIN" --generate-menus \
        --output-dir "$SERVICEDIR" \
        --converter-bin "$CONVERTERBIN" \
        --registry "$REGISTRY_DST"

    # Menus installed under former project names still call the old executable,
    # so they show up in Dolphin and silently do nothing when clicked.
    rm -f \
        "${SERVICEDIR}/dolphin-link-extension.desktop" \
        "${SERVICEDIR}/dolphin-link-extension-bg.desktop" \
        "${SERVICEDIR}/dolphin-convert-actions.desktop"
    rm -f "${SERVICEDIR}"/dolphin-file-converter-*.desktop
}

install_link_plugin() {
    cmake \
        -S kio-plugin \
        -B build/kio-plugin \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_TESTING=ON \
        -DCMAKE_INSTALL_PREFIX=/usr
    cmake --build build/kio-plugin --parallel
    sudo cmake --install build/kio-plugin

    # Remove static GHNS fallback menus so Dolphin does not show duplicate
    # Link and Archive entries alongside the stateful KIO plugins.
    rm -f \
        "${SERVICEDIR}/dolphin-link-pick.desktop" \
        "${SERVICEDIR}/dolphin-link-drop.desktop" \
        "${SERVICEDIR}/dolphin-archive.desktop"
}

echo "=== Dolphin Context Actions Installer ==="
echo ""

install_helper
echo ""

install_service_menus
echo ""

install_link_plugin
echo ""

plugin_dir="/usr/lib/x86_64-linux-gnu/qt6/plugins/kf6/kfileitemaction"
if command -v qtpaths6 >/dev/null 2>&1; then
    detected_plugins="$(qtpaths6 --plugin-dir 2>/dev/null || true)"
    if [ -n "$detected_plugins" ]; then
        plugin_dir="${detected_plugins}/kf6/kfileitemaction"
    fi
fi

echo "=== Installation complete ==="
echo "  Service menus: ${SERVICEDIR}/"
echo "  Link plugin:   ${plugin_dir}/"
echo "  Config dir:    ${CONFIGDIR}/"
echo "  Bin dir:       ${HOME}/.local/bin/"
echo ""
echo "Restart Dolphin (killall dolphin) to reload service menus."
