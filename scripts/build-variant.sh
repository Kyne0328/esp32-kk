#!/usr/bin/env bash
set -euo pipefail

if ! command -v idf.py >/dev/null 2>&1; then
  if [[ -f /opt/esp/idf/export.sh ]]; then
    # Official espressif/idf Docker images install IDF here but GitHub container jobs do
    # not source the environment automatically.
    source /opt/esp/idf/export.sh >/dev/null
  elif [[ -n "${IDF_PATH:-}" && -f "$IDF_PATH/export.sh" ]]; then
    source "$IDF_PATH/export.sh" >/dev/null
  fi
fi

command -v idf.py >/dev/null 2>&1 || {
  echo "idf.py not found; source ESP-IDF export.sh before running this script" >&2
  exit 127
}

variant="${1:-}"
if [[ -z "$variant" ]]; then
  echo "usage: $0 <c3|s3|c6|h2|s3input|s3pad>" >&2
  exit 2
fi

case "$variant" in
  c3)      target=esp32c3; defaults="sdkconfig.defaults;sdkconfig.defaults.esp32c3" ;;
  s3)      target=esp32s3; defaults="sdkconfig.defaults;sdkconfig.defaults.esp32s3" ;;
  c6)      target=esp32c6; defaults="sdkconfig.defaults;sdkconfig.defaults.esp32c6" ;;
  h2)      target=esp32h2; defaults="sdkconfig.defaults;sdkconfig.defaults.esp32h2" ;;
  s3input) target=esp32s3; defaults="sdkconfig.defaults;sdkconfig.defaults.esp32s3;sdkconfig.defaults.s3input" ;;
  s3pad)   target=esp32s3; defaults="sdkconfig.defaults;sdkconfig.defaults.esp32s3;sdkconfig.defaults.s3pad" ;;
  *) echo "unknown variant: $variant" >&2; exit 2 ;;
esac

root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root/firmware"
build="build.$variant"

rm -rf "$build"
idf.py -B "$build" -D "SDKCONFIG_DEFAULTS=$defaults" set-target "$target"
idf.py -B "$build" -D "SDKCONFIG_DEFAULTS=$defaults" build

echo "built $variant ($target) -> firmware/$build"
