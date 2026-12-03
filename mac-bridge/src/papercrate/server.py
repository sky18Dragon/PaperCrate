from __future__ import annotations

import logging
import signal
import sys

import uvicorn

from .app import app
from .config import APP_MODE, BRIDGE_HOST, BRIDGE_PORT, LOG_DIR, LOG_LEVEL
from .logging_utils import configure_logging


def main() -> int:
    configure_logging(
        log_dir=LOG_DIR if APP_MODE else None,
        level=LOG_LEVEL,
        enable_file=APP_MODE,
    )
    log = logging.getLogger("papercrate.server")
    log.info("Starting PaperCrate Bridge on %s:%d (app_mode=%s)", BRIDGE_HOST, BRIDGE_PORT, APP_MODE)

    config = uvicorn.Config(
        app,
        host=BRIDGE_HOST,
        port=BRIDGE_PORT,
        log_level=LOG_LEVEL.lower(),
        access_log=(LOG_LEVEL == "DEBUG"),
        log_config=None,
    )
    server = uvicorn.Server(config)

    def _handle_signal(signum, _frame):
        log.info("Received signal %s, shutting down gracefully", signum)
        server.should_exit = True

    signal.signal(signal.SIGTERM, _handle_signal)
    signal.signal(signal.SIGINT, _handle_signal)

    server.run()
    return 0


if __name__ == "__main__":
    sys.exit(main())
