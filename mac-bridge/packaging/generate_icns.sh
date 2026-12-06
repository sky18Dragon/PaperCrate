#!/usr/bin/env bash
set -euo pipefail

SRC_PNG="${1:-}"
OUT_ICNS="${2:-}"
if [[ -z "${SRC_PNG}" || -z "${OUT_ICNS}" ]]; then
  echo "Usage: $0 <source-1024.png> <output.icns>" >&2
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

TMP_WORK="$(mktemp -d /tmp/papercrate-icon.XXXXXX)"
trap 'rm -rf "${TMP_WORK}"' EXIT
ICONSET="${TMP_WORK}/AppIcon.iconset"
mkdir -p "${ICONSET}"

if [[ -n "${PY_WITH_PIL}" ]]; then
  "${PY_WITH_PIL}" - "${SRC_PNG}" "${ICONSET}" "${OUT_ICNS}" <<'PY'
import os
import sys
from PIL import Image, ImageFilter

src_png, iconset_dir, out_icns = sys.argv[1], sys.argv[2], sys.argv[3]

# Compose macOS HIG 1024x1024 master canvas: 824x824 centered artwork + subtle drop shadow
im = Image.open(src_png).convert("RGBA").resize((824, 824), Image.Resampling.LANCZOS)
canvas = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))

alpha = im.getchannel("A")
shadow_mask = Image.new("L", (1024, 1024), 0)
shadow_mask.paste(alpha, (100, 112))
shadow_blur = shadow_mask.filter(ImageFilter.GaussianBlur(18))
shadow_alpha = shadow_blur.point(lambda p: int(round(p * 0.22)))
shadow_layer = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))
shadow_layer.putalpha(shadow_alpha)

canvas = Image.alpha_composite(canvas, shadow_layer)
fg_layer = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))
fg_layer.paste(im, (100, 100), im)
master = Image.alpha_composite(canvas, fg_layer)

specs = [
    ("icon_16x16.png", 16),
    ("icon_16x16@2x.png", 32),
    ("icon_32x32.png", 32),
    ("icon_32x32@2x.png", 64),
    ("icon_128x128.png", 128),
    ("icon_128x128@2x.png", 256),
    ("icon_256x256.png", 256),
    ("icon_256x256@2x.png", 512),
    ("icon_512x512.png", 512),
    ("icon_512x512@2x.png", 1024),
]

for filename, size in specs:
    resized = master if size == 1024 else master.resize((size, size), Image.Resampling.LANCZOS)
    resized.save(os.path.join(iconset_dir, filename), format="PNG")

master.save(os.path.join(os.path.dirname(iconset_dir), "master_1024.png"), format="PNG")
PY

  if command -v iconutil >/dev/null 2>&1 && iconutil -c icns "${ICONSET}" -o "${OUT_ICNS}" 2>/dev/null; then
    exit 0
  fi

  "${PY_WITH_PIL}" - "${TMP_WORK}/master_1024.png" "${OUT_ICNS}" <<'PY'
import sys
from PIL import Image

master_png, out_icns = sys.argv[1], sys.argv[2]
im = Image.open(master_png).convert("RGBA")
im.save(
    out_icns,
    format="ICNS",
    sizes=[(16, 16), (32, 32), (64, 64), (128, 128), (256, 256), (512, 512), (1024, 1024)],
)
PY
  exit 0
fi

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
