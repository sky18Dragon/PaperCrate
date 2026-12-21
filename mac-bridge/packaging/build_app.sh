#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MAC_BRIDGE_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
REPO_ROOT="$(cd "${MAC_BRIDGE_DIR}/.." && pwd)"

source "${SCRIPT_DIR}/versions.env"

ARCH="$(uname -m)"
SIGN_IDENTITY="${PAPERCRATE_SIGN_IDENTITY:--}"
PYTHON_DIR="${PAPERCRATE_PYTHON_DIR:-}"
SITE_PACKAGES_DIR="${PAPERCRATE_SITE_PACKAGES_DIR:-}"
NODE_BIN="${PAPERCRATE_NODE_BIN:-}"
NODE_TARBALL="${PAPERCRATE_NODE_TARBALL:-}"
MEDIA_CONTROL_ROOT="${PAPERCRATE_MEDIA_CONTROL_ROOT:-}"
OUT_DIR=""

usage() {
  cat <<EOF
Usage: $0 [--arch arm64|x86_64] [--sign-identity <id|->] [--python-dir <dir>] [--site-packages <dir>] [--node-bin <path>] [--node-tarball <tar.gz>] [--media-control-root <dir>] [--out-dir <dir>]
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --arch) ARCH="$2"; shift 2 ;;
    --sign-identity) SIGN_IDENTITY="$2"; shift 2 ;;
    --python-dir) PYTHON_DIR="$2"; shift 2 ;;
    --site-packages) SITE_PACKAGES_DIR="$2"; shift 2 ;;
    --node-bin) NODE_BIN="$2"; shift 2 ;;
    --node-tarball) NODE_TARBALL="$2"; shift 2 ;;
    --media-control-root) MEDIA_CONTROL_ROOT="$2"; shift 2 ;;
    --out-dir) OUT_DIR="$2"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage; exit 1 ;;
  esac
done

if [[ "${ARCH}" != "arm64" && "${ARCH}" != "x86_64" ]]; then
  echo "Unsupported architecture: ${ARCH} (expected arm64 or x86_64)" >&2
  exit 1
fi

OUT_DIR="${OUT_DIR:-${SCRIPT_DIR}/dist/${ARCH}}"
APP_DIR="${OUT_DIR}/${APP_NAME}.app"
CONTENTS="${APP_DIR}/Contents"
MACOS_DIR="${CONTENTS}/MacOS"
RESOURCES="${CONTENTS}/Resources"
RUNTIME="${RESOURCES}/runtime"

echo "==> Building ${APP_NAME}.app (${ARCH}) -> ${APP_DIR}"

# 1. Build Swift native executable
SWIFT_PKG="${MAC_BRIDGE_DIR}/macos-app"
SWIFT_HOME="/tmp/papercrate-swift-home"
CLANG_CACHE="/tmp/papercrate-clang-modcache"
SWIFTPM_CACHE="/tmp/papercrate-swift-modcache"
mkdir -p "${SWIFT_HOME}" "${CLANG_CACHE}" "${SWIFTPM_CACHE}"

HOST_ARCH="$(uname -m)"
if [[ "${ARCH}" == "${HOST_ARCH}" ]]; then
  (
    cd "${SWIFT_PKG}"
    HOME="${SWIFT_HOME}" TMPDIR=/tmp CLANG_MODULE_CACHE_PATH="${CLANG_CACHE}" SWIFTPM_MODULECACHE_OVERRIDE="${SWIFTPM_CACHE}" \
      swift build -c release --product PaperCrate --build-system native --disable-sandbox \
      -Xcc -fmodules-cache-path="${CLANG_CACHE}" \
      -Xswiftc -module-cache-path -Xswiftc "${CLANG_CACHE}"
  )
  SWIFT_BIN="${SWIFT_PKG}/.build/release/PaperCrate"
else
  (
    cd "${SWIFT_PKG}"
    HOME="${SWIFT_HOME}" TMPDIR=/tmp CLANG_MODULE_CACHE_PATH="${CLANG_CACHE}" SWIFTPM_MODULECACHE_OVERRIDE="${SWIFTPM_CACHE}" \
      swift build -c release --product PaperCrate --triple "${ARCH}-apple-macosx${MIN_MACOS_VERSION}" \
      --build-system native --disable-sandbox \
      -Xcc -fmodules-cache-path="${CLANG_CACHE}" \
      -Xswiftc -module-cache-path -Xswiftc "${CLANG_CACHE}"
  )
  SWIFT_BIN="$(find "${SWIFT_PKG}/.build" -path "*${ARCH}*/release/PaperCrate" -type f | head -n 1)"
fi

if [[ -z "${SWIFT_BIN}" || ! -x "${SWIFT_BIN}" ]]; then
  echo "Failed to locate built Swift binary for ${ARCH}" >&2
  exit 1
fi

# 2. Reset bundle skeleton
rm -rf "${APP_DIR}"
mkdir -p "${MACOS_DIR}" "${RESOURCES}" "${RUNTIME}" "${RESOURCES}/assets"
cp "${SWIFT_BIN}" "${MACOS_DIR}/${APP_NAME}"
chmod 0755 "${MACOS_DIR}/${APP_NAME}"
echo -n "APPL????" > "${CONTENTS}/PkgInfo"

# 3. Info.plist & Icon & Licenses
sed \
  -e "s/__BUNDLE_ID__/${BUNDLE_ID}/g" \
  -e "s/__APP_VERSION__/${APP_VERSION}/g" \
  -e "s/__APP_BUILD__/${APP_BUILD}/g" \
  -e "s/__MIN_MACOS_VERSION__/${MIN_MACOS_VERSION}/g" \
  "${SCRIPT_DIR}/Info.plist.template" > "${CONTENTS}/Info.plist"

bash "${SCRIPT_DIR}/generate_icns.sh" "${REPO_ROOT}/docs/assets/papercrate-icon.png" "${RESOURCES}/AppIcon.icns"
cp "${REPO_ROOT}/docs/assets/favicon.png" "${RESOURCES}/assets/favicon.png"
cp "${REPO_ROOT}/docs/assets/papercrate-icon.png" "${RESOURCES}/assets/papercrate-icon.png"
cp "${SCRIPT_DIR}/THIRD_PARTY_LICENSES.txt" "${RESOURCES}/THIRD_PARTY_LICENSES.txt"

# 4. Stage standalone Python runtime + production site-packages + bridge-src
UV_ARCH="aarch64"
[[ "${ARCH}" == "x86_64" ]] && UV_ARCH="x86_64"

if [[ -z "${PYTHON_DIR}" ]]; then
  PYTHON_DIR="$(find "${HOME}/.local/share/uv/python" -maxdepth 1 -type d -name "cpython-3.10.*-macos-${UV_ARCH}-none" 2>/dev/null | sort -V | tail -n 1 || true)"
fi
if [[ -z "${PYTHON_DIR}" || ! -d "${PYTHON_DIR}" ]]; then
  echo "Standalone Python 3.10 runtime for ${ARCH} not found. Set PAPERCRATE_PYTHON_DIR or install via uv." >&2
  exit 1
fi

PY_DST="${RUNTIME}/python"
mkdir -p "${PY_DST}/bin" "${PY_DST}/lib"
cp -R "${PYTHON_DIR}/bin/python3.10" "${PY_DST}/bin/python3.10"
ln -sf "python3.10" "${PY_DST}/bin/python3"
ln -sf "python3.10" "${PY_DST}/bin/python"
cp -R "${PYTHON_DIR}/lib/libpython3.10.dylib" "${PY_DST}/lib/"
cp -R "${PYTHON_DIR}/lib/python3.10" "${PY_DST}/lib/python3.10"

# Prune stdlib bloat not required at runtime
rm -rf \
  "${PY_DST}/lib/python3.10/test" \
  "${PY_DST}/lib/python3.10/idlelib" \
  "${PY_DST}/lib/python3.10/tkinter" \
  "${PY_DST}/lib/python3.10/turtledemo" \
  "${PY_DST}/lib/python3.10/ensurepip" \
  "${PY_DST}/lib/python3.10/venv" \
  "${PY_DST}/lib/python3.10/lib2to3" \
  "${PY_DST}/lib/python3.10/site-packages"
find "${PY_DST}/lib/python3.10" -name "__pycache__" -type d -exec rm -rf {} +
find "${PY_DST}/lib/python3.10" -name "*.a" -delete

if [[ -z "${SITE_PACKAGES_DIR}" ]]; then
  if [[ "${ARCH}" == "${HOST_ARCH}" && -d "${MAC_BRIDGE_DIR}/.venv/lib/python3.10/site-packages" ]]; then
    SITE_PACKAGES_DIR="${MAC_BRIDGE_DIR}/.venv/lib/python3.10/site-packages"
  else
    echo "Cross-arch build requires --site-packages matching ${ARCH}" >&2
    exit 1
  fi
fi

mkdir -p "${PY_DST}/site-packages"
rsync -a --exclude="__pycache__" --exclude="*.pyc" --exclude="pytest*" --exclude="_pytest*" --exclude="pluggy*" --exclude="pip*" --exclude="setuptools*" --exclude="wheel*" "${SITE_PACKAGES_DIR}/" "${PY_DST}/site-packages/"

# Verify Python C-extension architecture matches target ARCH
for ext in $(find "${PY_DST}/site-packages" -type f \( -name "*.so" -o -name "*.dylib" \)); do
  if ! lipo -archs "${ext}" 2>/dev/null | grep -qw "${ARCH}"; then
    echo "Architecture mismatch in Python extension (${ARCH} missing): ${ext}" >&2
    exit 1
  fi
done

mkdir -p "${RUNTIME}/bridge-src"
rsync -a --exclude="__pycache__" --exclude="*.pyc" "${MAC_BRIDGE_DIR}/src/papercrate" "${RUNTIME}/bridge-src/"

# 5. Stage self-contained Node.js runtime
NODE_DST="${RUNTIME}/node"
mkdir -p "${NODE_DST}/bin" "${NODE_DST}/lib"

relocate_macho_deps() {
  local target="$1"
  chmod u+w "${target}"
  local deps=()
  while IFS= read -r dep; do
    [[ -n "${dep}" ]] && deps+=("${dep}")
  done < <(otool -L "${target}" | awk 'NR>1 {print $1}' | grep -E '^(/opt/homebrew/|/usr/local/)' || true)

  for dep in "${deps[@]+"${deps[@]}"}"; do
    local base
    base="$(basename "${dep}")"
    local dst_lib="${NODE_DST}/lib/${base}"
    if [[ ! -f "${dst_lib}" ]]; then
      cp -L "${dep}" "${dst_lib}"
      chmod 0755 "${dst_lib}"
      install_name_tool -id "@loader_path/../lib/${base}" "${dst_lib}"
      relocate_macho_deps "${dst_lib}"
    fi
    install_name_tool -change "${dep}" "@loader_path/../lib/${base}" "${target}"
  done
}

NODE_ARCH="arm64"
[[ "${ARCH}" == "x86_64" ]] && NODE_ARCH="x64"
CACHED_NODE_TARBALL="${SCRIPT_DIR}/.cache/node-v${NODE_VERSION}-darwin-${NODE_ARCH}.tar.gz"
if [[ -z "${NODE_TARBALL}" && -f "${CACHED_NODE_TARBALL}" ]]; then
  NODE_TARBALL="${CACHED_NODE_TARBALL}"
fi

if [[ -n "${NODE_TARBALL}" && -f "${NODE_TARBALL}" ]]; then
  TMP_NODE="$(mktemp -d /tmp/papercrate-node.XXXXXX)"
  tar -xzf "${NODE_TARBALL}" -C "${TMP_NODE}" --strip-components=1
  cp "${TMP_NODE}/bin/node" "${NODE_DST}/bin/node"
  rm -rf "${TMP_NODE}"
else
  if [[ -z "${NODE_BIN}" ]]; then
    for cand in /opt/homebrew/bin/node /usr/local/bin/node "$(command -v node || true)"; do
      if [[ -n "${cand}" && -x "${cand}" ]] && lipo -archs "${cand}" 2>/dev/null | grep -qw "${ARCH}"; then
        NODE_BIN="${cand}"
        break
      fi
    done
  fi
  if [[ -z "${NODE_BIN}" || ! -x "${NODE_BIN}" ]]; then
    echo "Node.js binary for ${ARCH} not found. Supply --node-tarball or --node-bin." >&2
    exit 1
  fi
  cp -L "${NODE_BIN}" "${NODE_DST}/bin/node"
  chmod 0755 "${NODE_DST}/bin/node"
  relocate_macho_deps "${NODE_DST}/bin/node"
fi

if ! lipo -archs "${NODE_DST}/bin/node" 2>/dev/null | grep -qw "${ARCH}"; then
  echo "Bundled node binary does not support ${ARCH}" >&2
  exit 1
fi

# 6. Stage ncm-api
NCM_DST="${RUNTIME}/ncm-api"
mkdir -p "${NCM_DST}"
cp "${MAC_BRIDGE_DIR}/ncm-api/server.mjs" "${NCM_DST}/server.mjs"
cp "${MAC_BRIDGE_DIR}/ncm-api/package.json" "${NCM_DST}/package.json"
cp "${MAC_BRIDGE_DIR}/ncm-api/package-lock.json" "${NCM_DST}/package-lock.json"
rsync -a \
  --exclude="*/test" --exclude="*/tests" --exclude="*/docs" --exclude="*.map" --exclude=".bin" \
  "${MAC_BRIDGE_DIR}/ncm-api/node_modules" "${NCM_DST}/"

# 7. Stage media-control (optional, degrades cleanly if arch mismatched or unavailable)
if [[ -z "${MEDIA_CONTROL_ROOT}" ]]; then
  for cand in /opt/homebrew/opt/media-control /usr/local/opt/media-control; do
    if [[ -d "${cand}" ]]; then
      MEDIA_CONTROL_ROOT="${cand}"
      break
    fi
  done
fi

MC_BUNDLED="false"
if [[ -n "${MEDIA_CONTROL_ROOT}" && -x "${MEDIA_CONTROL_ROOT}/bin/media-control" ]]; then
  MC_FW="${MEDIA_CONTROL_ROOT}/Frameworks/MediaRemoteAdapter.framework/Versions/A/MediaRemoteAdapter"
  if [[ -f "${MC_FW}" ]] && lipo -archs "${MC_FW}" 2>/dev/null | grep -qw "${ARCH}"; then
    MC_DST="${RUNTIME}/media-control"
    mkdir -p "${MC_DST}/bin" "${MC_DST}/lib" "${MC_DST}/Frameworks"
    cp "${MEDIA_CONTROL_ROOT}/bin/media-control" "${MC_DST}/bin/media-control"
    chmod 0755 "${MC_DST}/bin/media-control"
    cp -R "${MEDIA_CONTROL_ROOT}/lib/media-control" "${MC_DST}/lib/"
    cp -R "${MEDIA_CONTROL_ROOT}/Frameworks/MediaRemoteAdapter.framework" "${MC_DST}/Frameworks/"
    # Thin fat binaries to target ARCH if needed and ensure writable for signing
    find "${MC_DST}" -type f -exec chmod u+w {} +
    install_name_tool -id "@rpath/MediaRemoteAdapter.framework/Versions/A/MediaRemoteAdapter" \
      "${MC_DST}/Frameworks/MediaRemoteAdapter.framework/Versions/A/MediaRemoteAdapter"
    MC_BUNDLED="true"
  else
    echo "NOTE: Skipping media-control bundle because ${MEDIA_CONTROL_ROOT} does not match ${ARCH}; app will degrade gracefully."
  fi
fi

# 8. Sign relocated Node binaries first so node --version runs cleanly on Apple Silicon
xattr -cr "${APP_DIR}"

SIGN_ARGS=(--force --sign "${SIGN_IDENTITY}")
if [[ "${SIGN_IDENTITY}" != "-" ]]; then
  SIGN_ARGS+=(--options runtime --timestamp)
fi

sign_macho() {
  local item="$1"
  shift
  codesign "${SIGN_ARGS[@]}" "$@" "${item}"
}

while IFS= read -r macho; do
  [[ -z "${macho}" ]] && continue
  sign_macho "${macho}"
done < <(find "${RUNTIME}" -type f \( -name "*.dylib" -o -name "*.so" \))

if [[ -d "${RUNTIME}/media-control/Frameworks/MediaRemoteAdapter.framework" ]]; then
  codesign "${SIGN_ARGS[@]}" "${RUNTIME}/media-control/Frameworks/MediaRemoteAdapter.framework"
fi
if [[ -f "${RUNTIME}/media-control/lib/media-control/MediaRemoteAdapterTestClient" ]]; then
  codesign "${SIGN_ARGS[@]}" "${RUNTIME}/media-control/lib/media-control/MediaRemoteAdapterTestClient"
fi
sign_macho "${PY_DST}/bin/python3.10"
# Re-signing drops Node's original entitlements; V8 aborts under hardened runtime without allow-jit.
sign_macho "${NODE_DST}/bin/node" --entitlements "${SCRIPT_DIR}/entitlements.plist"

# 9. Write manifest.json after signing runtimes
if ! BUNDLED_NODE_VER="$("${NODE_DST}/bin/node" --version)"; then
  if [[ "${ARCH}" == "${HOST_ARCH}" ]]; then
    echo "Signed Node.js runtime failed to execute: ${NODE_DST}/bin/node" >&2
    exit 1
  fi
  echo "NOTE: Cannot execute ${ARCH} Node.js on ${HOST_ARCH}; recording the pinned version." >&2
  BUNDLED_NODE_VER="v${NODE_VERSION}"
fi
BUILT_AT="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
printf '{\n  "appName": "%s",\n  "version": "%s",\n  "build": "%s",\n  "arch": "%s",\n  "minMacOS": "%s",\n  "pythonVersion": "%s",\n  "nodeVersion": "%s",\n  "mediaControlBundled": %s,\n  "builtAt": "%s"\n}\n' \
  "${APP_NAME}" "${APP_VERSION}" "${APP_BUILD}" "${ARCH}" "${MIN_MACOS_VERSION}" "${PYTHON_VERSION}" "${BUNDLED_NODE_VER}" "${MC_BUNDLED}" "${BUILT_AT}" \
  > "${RUNTIME}/manifest.json"

if [[ "${SIGN_IDENTITY}" != "-" ]]; then
  codesign --force --sign "${SIGN_IDENTITY}" --options runtime --timestamp --entitlements "${SCRIPT_DIR}/entitlements.plist" "${APP_DIR}"
else
  codesign --force --sign - "${APP_DIR}"
fi

echo "==> Successfully built ${APP_DIR}"
