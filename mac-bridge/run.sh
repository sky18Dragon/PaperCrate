#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
NCM_PID=""
UVICORN_PID=""

terminate_child() {
  local pid="$1"
  if [[ -z "${pid}" ]] || ! kill -0 "${pid}" 2>/dev/null; then
    return 0
  fi
  kill -TERM "${pid}" 2>/dev/null || true
  for _ in $(seq 1 20); do
    if ! kill -0 "${pid}" 2>/dev/null; then
      wait "${pid}" 2>/dev/null || true
      return 0
    fi
    sleep 0.1
  done
  kill -KILL "${pid}" 2>/dev/null || true
  wait "${pid}" 2>/dev/null || true
}

cleanup() {
  terminate_child "${UVICORN_PID}"
  terminate_child "${NCM_PID}"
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
  if ! kill -0 "${NCM_PID}" 2>/dev/null; then
    echo "ncm-api exited prematurely" >&2
    exit 1
  fi
  if curl -sf --max-time 1 "http://127.0.0.1:${NCM_PORT}/health" >/dev/null 2>&1; then
    break
  fi
  sleep 0.2
done

"$ROOT/.venv/bin/uvicorn" papercrate.app:app \
  --app-dir "$ROOT/src" \
  --host "${PAPERCRATE_HOST:-0.0.0.0}" \
  --port "$PORT" &
UVICORN_PID=$!

wait "${UVICORN_PID}"
