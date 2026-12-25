#!/usr/bin/env bash

# Packages Blujay.app into a styled macOS DMG with a Retina drag-to-Applications Finder layout.
#
# Usage: package-macos-dmg.sh APP_BUNDLE VERSION OUTPUT_DMG

set -euo pipefail

if [ "$#" -ne 3 ]; then
    echo "Usage: $0 APP_BUNDLE VERSION OUTPUT_DMG" >&2
    exit 1
fi

app_bundle="$1"
version="$2"
output_dmg="$3"

if [ ! -d "$app_bundle" ]; then
    echo "App bundle not found: $app_bundle" >&2
    exit 1
fi

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
assets_dir="${script_dir}/Packaging/macos"
settings_file="${assets_dir}/dmgbuild-settings.py"
bg_1x="${assets_dir}/dmg-background.png"
bg_2x="${assets_dir}/dmg-background@2x.png"
app_icon="${app_bundle}/Contents/Resources/app_icon.icns"

mkdir -p "$(dirname "$output_dmg")"
rm -f "$output_dmg"

work_dir="$(mktemp -d)"
trap 'rm -rf "$work_dir"' EXIT

# Combine @1x and @2x backgrounds into a single HiDPI TIFF when tiffutil is available (macOS).
background_file="$bg_1x"
if command -v tiffutil >/dev/null 2>&1 && [ -f "$bg_1x" ] && [ -f "$bg_2x" ]; then
    background_file="${work_dir}/dmg-background.tiff"
    tiffutil -cathidpicheck "$bg_1x" "$bg_2x" -out "$background_file"
fi

# Locate or bootstrap dmgbuild, which generates the Finder .DS_Store layout headlessly without AppleScript/GUI flakiness.
dmgbuild_bin=""
if command -v dmgbuild >/dev/null 2>&1; then
    dmgbuild_bin="$(command -v dmgbuild)"
elif command -v python3 >/dev/null 2>&1; then
    if python3 -m dmgbuild --help >/dev/null 2>&1; then
        dmgbuild_bin="python3 -m dmgbuild"
    else
        dmg_venv="${work_dir}/dmgbuild-venv"
        if python3 -m venv "$dmg_venv" && "${dmg_venv}/bin/pip" install --quiet --disable-pip-version-check dmgbuild; then
            dmgbuild_bin="${dmg_venv}/bin/dmgbuild"
        fi
    fi
fi

if [ -n "$dmgbuild_bin" ]; then
    defines=(
        -D "app=${app_bundle}"
        -D "background=${background_file}"
    )
    if [ -f "$app_icon" ]; then
        defines+=(-D "icon=${app_icon}")
    fi

    # shellcheck disable=SC2086
    $dmgbuild_bin \
        -s "$settings_file" \
        "${defines[@]}" \
        "Blujay" \
        "$output_dmg"
    exit 0
fi

# Fallback if dmgbuild cannot be installed (e.g. offline build without dmgbuild pre-installed).
echo "Warning: dmgbuild unavailable; falling back to plain hdiutil DMG layout." >&2
staging_dir="${work_dir}/dmg-staging"
mkdir -p "$staging_dir"
cp -a "$app_bundle" "$staging_dir/"
ln -s /Applications "$staging_dir/Applications"
hdiutil create \
    -volname "Blujay ${version}" \
    -srcfolder "$staging_dir" \
    -ov -format UDZO \
    "$output_dmg"
