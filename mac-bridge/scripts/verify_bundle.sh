#!/usr/bin/env bash
set -euo pipefail

APP_DIR="${1:-}"
EXPECTED_ARCH="${2:-}"

if [[ -z "${APP_DIR}" || ! -d "${APP_DIR}" ]]; then
  echo "Usage: $0 <PaperCrate.app> [arm64|x86_64]" >&2
  exit 1
fi

CONTENTS="${APP_DIR}/Contents"
RUNTIME="${CONTENTS}/Resources/runtime"
ERRORS=0
WARNINGS=0

fail() {
  echo "[ERROR] $*" >&2
  ERRORS=$((ERRORS + 1))
}

warn() {
  echo "[WARN]  $*" >&2
  WARNINGS=$((WARNINGS + 1))
}

echo "==> Verifying bundle structure: ${APP_DIR}"
for req in \
  "${CONTENTS}/Info.plist" \
  "${CONTENTS}/MacOS/PaperCrate" \
  "${CONTENTS}/Resources/AppIcon.icns" \
  "${CONTENTS}/Resources/THIRD_PARTY_LICENSES.txt" \
  "${CONTENTS}/Resources/assets/favicon.png" \
  "${CONTENTS}/Resources/assets/papercrate-icon.png" \
  "${RUNTIME}/manifest.json" \
  "${RUNTIME}/python/bin/python3.10" \
  "${RUNTIME}/python/lib/libpython3.10.dylib" \
  "${RUNTIME}/bridge-src/papercrate/app.py" \
  "${RUNTIME}/bridge-src/papercrate/server.py" \
  "${RUNTIME}/node/bin/node" \
  "${RUNTIME}/ncm-api/server.mjs"; do
  if [[ ! -e "${req}" ]]; then
    fail "Missing required bundle artifact: ${req}"
  fi
done

echo "==> Checking Info.plist metadata"
/usr/libexec/PlistBuddy -c "Print :LSUIElement" "${CONTENTS}/Info.plist" | grep -q "true" || fail "LSUIElement != true"
MIN_OS="$(/usr/libexec/PlistBuddy -c "Print :LSMinimumSystemVersion" "${CONTENTS}/Info.plist" 2>/dev/null || echo "")"
echo "    CFBundleIdentifier: $(/usr/libexec/PlistBuddy -c "Print :CFBundleIdentifier" "${CONTENTS}/Info.plist")"
echo "    LSMinimumSystemVersion: ${MIN_OS}"

if [[ -z "${EXPECTED_ARCH}" ]]; then
  EXPECTED_ARCH="$(lipo -archs "${CONTENTS}/MacOS/PaperCrate" | awk '{print $1}')"
fi
echo "==> Auditing Mach-O binaries (expected arch: ${EXPECTED_ARCH}, minos <= ${MIN_OS})"

MACHO_COUNT=0
while IFS= read -r bin; do
  [[ -z "${bin}" ]] && continue
  file_out="$(file -b "${bin}")"
  if ! echo "${file_out}" | grep -q "Mach-O"; then
    continue
  fi
  MACHO_COUNT=$((MACHO_COUNT + 1))

  archs="$(lipo -archs "${bin}" 2>/dev/null || true)"
  if ! echo "${archs}" | grep -qw "${EXPECTED_ARCH}"; then
    fail "Mach-O missing arch ${EXPECTED_ARCH}: ${bin} (has: ${archs})"
  fi

  bad_deps="$(otool -L "${bin}" 2>/dev/null | awk 'NR>1 {print $1}' | grep -E '^(/opt/homebrew/|/usr/local/)' || true)"
  if [[ -n "${bad_deps}" ]]; then
    fail "Non-portable Homebrew/local dylib dependency in ${bin}: ${bad_deps}"
  fi

  minos="$(otool -l "${bin}" 2>/dev/null | awk '/LC_BUILD_VERSION/{f=1} f && /minos/{print $2; exit}')"
  if [[ -n "${minos}" ]]; then
    min_major="${minos%%.*}"
    target_major="${MIN_OS%%.*}"
    if [[ "${min_major}" -gt "${target_major}" ]]; then
      if [[ "${bin}" == *"MediaRemoteAdapter"* ]]; then
        warn "Optional media-control binary has minos ${minos} > ${MIN_OS}: ${bin}"
      else
        fail "Binary minos ${minos} exceeds LSMinimumSystemVersion ${MIN_OS}: ${bin}"
      fi
    fi
  fi
done < <(find "${APP_DIR}" -type f \( -perm -111 -o -name "*.dylib" -o -name "*.so" \))

echo "    Scanned ${MACHO_COUNT} Mach-O files."

echo "==> Verifying code signature"
if ! codesign --verify --deep --strict --verbose=2 "${APP_DIR}" 2>&1; then
  fail "codesign --verify --deep --strict failed"
fi

if [[ "${EXPECTED_ARCH}" == "$(uname -m)" ]]; then
  echo "==> Executing bundled Node.js runtime"
  if ! "${RUNTIME}/node/bin/node" -e 'process.exit(0)'; then
    fail "Bundled Node.js failed to execute (check hardened runtime entitlements)"
  fi
else
  warn "Skipping Node.js execution check: ${EXPECTED_ARCH} bundle on $(uname -m) host"
fi

echo "==> Audit complete: ${ERRORS} error(s), ${WARNINGS} warning(s)"
if [[ "${ERRORS}" -ne 0 ]]; then
  exit 1
fi
