#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
source "${SCRIPT_DIR}/versions.env"

ARCH="$(uname -m)"
APP_PATH=""
OUT_DIR="${SCRIPT_DIR}/dist"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --arch) ARCH="$2"; shift 2 ;;
    --app) APP_PATH="$2"; shift 2 ;;
    --out-dir) OUT_DIR="$2"; shift 2 ;;
    *) echo "Unknown option: $1" >&2; exit 1 ;;
  esac
done

APP_PATH="${APP_PATH:-${OUT_DIR}/${ARCH}/${APP_NAME}.app}"
if [[ ! -d "${APP_PATH}" ]]; then
  echo "App bundle not found: ${APP_PATH}" >&2
  exit 1
fi

DMG_NAME="${APP_NAME}-macOS-${ARCH}.dmg"
DMG_PATH="${OUT_DIR}/${DMG_NAME}"
SHA_PATH="${DMG_PATH}.sha256"

STAGE_DIR="$(mktemp -d /tmp/papercrate-dmg.XXXXXX)"
WORK_DIR="$(mktemp -d /tmp/papercrate-dmg-work.XXXXXX)"
RAW_DMG="${WORK_DIR}/raw.dmg"
trap 'rm -rf "${STAGE_DIR}" "${WORK_DIR}"' EXIT

mkdir -p "${STAGE_DIR}" "${OUT_DIR}"
ditto "${APP_PATH}" "${STAGE_DIR}/${APP_NAME}.app"
ln -s /Applications "${STAGE_DIR}/Applications"
cp "${SCRIPT_DIR}/THIRD_PARTY_LICENSES.txt" "${STAGE_DIR}/THIRD_PARTY_LICENSES.txt"

rm -f "${DMG_PATH}" "${SHA_PATH}"
created=0
for attempt in 1 2 3 4 5; do
  rm -f "${RAW_DMG}"
  sync
  if hdiutil create \
    -volname "${APP_NAME}" \
    -srcfolder "${STAGE_DIR}" \
    -ov \
    -format UDZO \
    "${RAW_DMG}"; then
    created=1
    break
  fi
  echo "hdiutil create failed on attempt ${attempt}; retrying..." >&2
  sleep $((3 * attempt))
done
if [[ "${created}" -ne 1 ]]; then
  echo "hdiutil create failed after 5 attempts" >&2
  exit 1
fi

# Convert to LZMA (ULMO, macOS 10.15+) so the DMG stays under GitHub's 100 MB per-file limit for
# downloads/. Creating ULMO directly leaves tens of MB of slack in the file.
hdiutil convert "${RAW_DMG}" -format ULMO -o "${DMG_PATH}"

(
  cd "${OUT_DIR}"
  shasum -a 256 "${DMG_NAME}" > "${DMG_NAME}.sha256"
)

echo "==> Created ${DMG_PATH}"
cat "${SHA_PATH}"
