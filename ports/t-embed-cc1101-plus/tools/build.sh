#!/usr/bin/env bash
# Build one variant of the port into build/<variant>
#
#   tools/build.sh <variant> [idf.py arguments]
#
# A variant is "board", the firmware, or sdkconfig overlays joined with "+", for example
# hwdiag or smoke+qemu+quick. See README.md for the list. Without further arguments the variant
# is just built, otherwise they go to idf.py: tools/build.sh board -p /dev/ttyACM0 flash
set -euo pipefail

port_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
variant="${1:-board}"
[ $# -gt 0 ] && shift

if [ -z "${IDF_PATH:-}" ]; then
    echo "IDF_PATH is not set. Run '. <esp-idf>/export.sh' first, see README.md" >&2
    exit 1
fi

cd "$port_dir"
config="build/$variant/sdkconfig"
stale=
check_stale() { if [ "$1" -nt "$config" ]; then stale=1; fi; }

defaults="sdkconfig.defaults"
check_stale sdkconfig.defaults
check_stale main/Kconfig.projbuild
IFS='+' read -ra overlays <<<"$variant"
for overlay in "${overlays[@]}"; do
    [ "$overlay" = board ] && continue
    [ -f "sdkconfig.$overlay" ] || { echo "Unknown variant: $overlay" >&2; exit 1; }
    defaults+=";sdkconfig.$overlay"
    check_stale "sdkconfig.$overlay"
done

# ESP-IDF applies the defaults only while there is no sdkconfig yet
if [ -n "$stale" ] && [ -f "$config" ]; then
    echo "Defaults have changed, regenerating $config"
    mv "$config" "$config.old"
fi

[ $# -gt 0 ] || set -- build
exec idf.py -B "build/$variant" \
    -D SDKCONFIG="$config" \
    -D SDKCONFIG_DEFAULTS="$defaults" \
    "$@"
