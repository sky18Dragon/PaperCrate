#!/usr/bin/env bash
set -euo pipefail

SRC_PNG="${1:-}"
OUT_ICNS="${2:-}"
if [[ -z "${SRC_PNG}" || -z "${OUT_ICNS}" ]]; then
  echo "Usage: $0 <source-512.png> <output.icns>" >&2
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MAC_BRIDGE_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
mkdir -p "$(dirname "${OUT_ICNS}")"

PY_WITH_PIL=""
for cand in \
  "${PAPERCRATE_ICNS_PYTHON:-}" \
  "${MAC_BRIDGE_DIR}/.venv/bin/python" \
  "$(command -v python3 || true)"; do
  if [[ -n "${cand}" && -x "${cand}" ]] && "${cand}" -c "import PIL" 2>/dev/null; then
    PY_WITH_PIL="${cand}"
    break
  fi
done

if [[ -n "${PY_WITH_PIL}" ]]; then
  "${PY_WITH_PIL}" - "${SRC_PNG}" "${OUT_ICNS}" <<'PY'
import sys
from PIL import Image

src_png, out_icns = sys.argv[1], sys.argv[2]
im = Image.open(src_png).convert("RGBA")
im.save(
    out_icns,
    format="ICNS",
    sizes=[(16, 16), (32, 32), (64, 64), (128, 128), (256, 256), (512, 512)],
)
PY
  exit 0
fi

TMP_WORK="$(mktemp -d /tmp/papercrate-icon.XXXXXX)"
trap 'rm -rf "${TMP_WORK}"' EXIT

ICONSET="${TMP_WORK}/AppIcon.iconset"
mkdir -p "${ICONSET}"
sips -s format png -z 16 16     "${SRC_PNG}" --out "${ICONSET}/icon_16x16.png" >/dev/null
sips -s format png -z 32 32     "${SRC_PNG}" --out "${ICONSET}/icon_16x16@2x.png" >/dev/null
sips -s format png -z 32 32     "${SRC_PNG}" --out "${ICONSET}/icon_32x32.png" >/dev/null
sips -s format png -z 64 64     "${SRC_PNG}" --out "${ICONSET}/icon_32x32@2x.png" >/dev/null
sips -s format png -z 128 128   "${SRC_PNG}" --out "${ICONSET}/icon_128x128.png" >/dev/null
sips -s format png -z 256 256   "${SRC_PNG}" --out "${ICONSET}/icon_128x128@2x.png" >/dev/null
sips -s format png -z 256 256   "${SRC_PNG}" --out "${ICONSET}/icon_256x256.png" >/dev/null
sips -s format png -z 512 512   "${SRC_PNG}" --out "${ICONSET}/icon_256x256@2x.png" >/dev/null
sips -s format png -z 512 512   "${SRC_PNG}" --out "${ICONSET}/icon_512x512.png" >/dev/null
sips -s format png -z 1024 1024 "${SRC_PNG}" --out "${ICONSET}/icon_512x512@2x.png" >/dev/null
iconutil -c icns "${ICONSET}" -o "${OUT_ICNS}"
