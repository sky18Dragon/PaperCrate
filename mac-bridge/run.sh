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

node "$ROOT/ncm-api/server.mjs" &
NCM_PID=$!

exec "$ROOT/.venv/bin/uvicorn" papercrate.app:app \
  --app-dir "$ROOT/src" \
  --host "${PAPERCRATE_HOST:-0.0.0.0}" \
  --port "${PAPERCRATE_PORT:-8787}"
