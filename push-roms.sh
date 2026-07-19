#!/usr/bin/env bash
set -Eeuo pipefail

# Local test helper. ROM files below roms/ are gitignored and must never be
# included in a release. This script only copies them to an explicitly given
# Canon 550D Magic Lantern card.

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
CARD_ROOT="${1:-}"
ROM_SOURCE="$SCRIPT_DIR/roms"

if [[ -z "$CARD_ROOT" ]]; then
    echo "Usage: $0 /path/to/card" >&2
    exit 2
fi

[[ -d "$CARD_ROOT" ]] || {
    echo "Card root is not a directory: $CARD_ROOT" >&2
    exit 1
}
[[ -f "$CARD_ROOT/ML/MODULES/550D_109.sym" ]] || {
    echo "Not a compatible 550D.109 Magic Lantern card: $CARD_ROOT" >&2
    exit 1
}
[[ -d "$ROM_SOURCE" ]] || {
    echo "Local ROM directory is missing: $ROM_SOURCE" >&2
    exit 1
}

mapfile -d '' -t ROMS < <(
    find "$ROM_SOURCE" -maxdepth 1 -type f -iname '*.nes' -print0 |
        sort -z
)

((${#ROMS[@]} > 0)) || {
    echo "No local test ROMs found in $ROM_SOURCE" >&2
    exit 1
}
((${#ROMS[@]} <= 32)) || {
    echo "Refusing to copy more than 32 ROMs (${#ROMS[@]} found)" >&2
    exit 1
}

mkdir -p -- "$CARD_ROOT/ML/NES"
for rom in "${ROMS[@]}"; do
    echo "Copy: $(basename -- "$rom")"
    cp -f -- "$rom" "$CARD_ROOT/ML/NES/"
done

sync
echo "Copied ${#ROMS[@]} local test ROM(s) to $CARD_ROOT/ML/NES/"
