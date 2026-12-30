#!/bin/bash
# Install the built app (build/package) for the current user: a copy in ~/.local/opt/LynxSlicer,
# a menu entry and a `lynxslicer` command. A copy, not a link, so a build in progress never
# breaks the installed app. Run again after each build to update it.
set -euo pipefail

repo=$(cd "$(dirname "$0")/.." && pwd)
src="$repo/build/package"
dest="$HOME/.local/opt/LynxSlicer"
[ -x "$repo/build/src/Release/orca-slicer" ] || { echo "No build; run ./build_linux.sh -s first." >&2; exit 1; }
# Repackage: `cmake --build` updates only build/src/Release, and build/package is what gets copied.
(cd "$repo/build" && ./src/build_linux_image.sh -R Release >/dev/null)
[ "$src/bin/orca-slicer" -nt "$repo/build/src/Release/orca-slicer" ] || cmp -s "$src/bin/orca-slicer" "$repo/build/src/Release/orca-slicer" \
    || { echo "$src is older than the build; packaging failed." >&2; exit 1; }
# Replacing files under a running app breaks what it loads later (icons, profiles, the plug-in).
if pgrep -f "^$dest/bin/orca-slicer" >/dev/null; then echo "LynxSlicer is running from $dest; close it first." >&2; exit 1; fi

mkdir -p "$dest" "$HOME/.local/bin" "$HOME/.local/share/applications" "$HOME/.local/share/icons/hicolor/scalable/apps"
rsync -a --delete "$src/" "$dest/"
ln -sf "$dest/orca-slicer" "$HOME/.local/bin/lynxslicer"
cp "$repo/resources/images/OrcaSlicer.svg" "$HOME/.local/share/icons/hicolor/scalable/apps/lynxslicer.svg"

# StartupWMClass is the program's file name, not the app's window id (lynxslicer): KDE matches either one, so an installed
# OrcaSlicer, whose entry has the file name, won over an entry with only the id. With both matching, KDE takes the entry
# whose file name is the window id, this one.
cat > "$HOME/.local/share/applications/lynxslicer.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=LynxSlicer
GenericName=3D Printing Software
Comment=OrcaSlicer fork with spool inventory
Exec="$dest/orca-slicer" %F
Icon=lynxslicer
Terminal=false
Categories=Graphics;3DGraphics;Engineering;
MimeType=model/stl;model/3mf;application/vnd.ms-3mfdocument;application/prs.wavefront-obj;application/x-amf;
StartupWMClass=orca-slicer
EOF
update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true
# Refresh the icon caches, or menus keep a stale one (written by any other app) that lacks lynxslicer.
# The user's hicolor folder has no index.theme, hence --ignore-theme-index.
gtk-update-icon-cache -f -t --ignore-theme-index "$HOME/.local/share/icons/hicolor" >/dev/null 2>&1 || true
if command -v kbuildsycoca6 >/dev/null; then
    rm -f "$HOME/.cache/icon-cache.kcache"
    kbuildsycoca6 >/dev/null 2>&1 || true
fi
echo "Installed $(git -C "$repo" rev-parse --short HEAD) to $dest"
