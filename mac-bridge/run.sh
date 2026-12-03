#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
NCM_PID=""

cleanup() {
  if [[ -n "${NCM_PID}" ]] && kill -0 "${NCM_PID}" 2>/dev/null; then
    kill "${NCM_PID}" 2>/dev/null || true
    wait "${NCM_PID}" 2>/dev/null || true
  fi
}
trap cleanup INT TERM EXIT

DEFAULT_IF="$(route -n get default 2>/dev/null | awk '/interface:/{print $2}' || true)"
LAN_IP="$(ipconfig getifaddr "${DEFAULT_IF:-en0}" 2>/dev/null || ipconfig getifaddr en0 2>/dev/null || ipconfig getifaddr en1 2>/dev/null || echo '127.0.0.1')"
PORT="${PAPERCRATE_PORT:-8787}"
echo "PaperCrate Bridge: http://${LAN_IP}:${PORT} (local: http://127.0.0.1:${PORT})"

node "$ROOT/ncm-api/server.mjs" &
NCM_PID=$!

exec "$ROOT/.venv/bin/uvicorn" papercrate.app:app \
  --app-dir "$ROOT/src" \
  --host "${PAPERCRATE_HOST:-0.0.0.0}" \
  --port "$PORT"
