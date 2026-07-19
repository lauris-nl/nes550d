#!/usr/bin/env bash
set -Eeuo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
MODULE="$SCRIPT_DIR/build/nes.mo"
DESTINATION="${1:-}"

if [[ -z "$DESTINATION" ]]; then
    echo "Usage: $0 /path/to/card/ML/MODULES" >&2
    exit 2
fi

make -C "$SCRIPT_DIR" clean
make -C "$SCRIPT_DIR" -j"$(nproc)"
[[ -s "$MODULE" ]] || { echo "Missing build/nes.mo" >&2; exit 1; }
[[ -d "$DESTINATION" ]] || { echo "Not a directory: $DESTINATION" >&2; exit 1; }
[[ -f "$DESTINATION/550D_109.sym" ]] || {
    echo "550D_109.sym not found in $DESTINATION" >&2
    exit 1
}
cp -f -- "$MODULE" "$DESTINATION/nes.mo"
sync
sha256sum "$MODULE" "$DESTINATION/nes.mo"
