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
LAN_IP=""
if [[ -n "${DEFAULT_IF}" && "${DEFAULT_IF}" != utun* ]]; then
  CAND="$(ipconfig getifaddr "${DEFAULT_IF}" 2>/dev/null || true)"
  if [[ -n "${CAND}" && "${CAND}" != 198.18.* && "${CAND}" != 198.19.* ]]; then
    LAN_IP="${CAND}"
  fi
fi
if [[ -z "${LAN_IP}" ]]; then
  for i in $(seq 0 15); do
    CAND="$(ipconfig getifaddr "en${i}" 2>/dev/null || true)"
    if [[ -n "${CAND}" && "${CAND}" != 198.18.* && "${CAND}" != 198.19.* && "${CAND}" != 169.254.* ]]; then
      LAN_IP="${CAND}"
      break
    fi
  done
fi
LAN_IP="${LAN_IP:-127.0.0.1}"

PORT="${PAPERCRATE_PORT:-8787}"
NCM_PORT="${NCM_API_PORT:-8788}"
echo "PaperCrate Bridge: http://${LAN_IP}:${PORT} (local: http://127.0.0.1:${PORT})"

node "$ROOT/ncm-api/server.mjs" &
NCM_PID=$!

for _ in $(seq 1 50); do
  if curl -sf --max-time 1 "http://127.0.0.1:${NCM_PORT}/health" >/dev/null 2>&1; then
    break
  fi
  sleep 0.2
done

exec "$ROOT/.venv/bin/uvicorn" papercrate.app:app \
  --app-dir "$ROOT/src" \
  --host "${PAPERCRATE_HOST:-0.0.0.0}" \
  --port "$PORT"
