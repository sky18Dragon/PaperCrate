from __future__ import annotations

import logging
import os
import re
from logging.handlers import RotatingFileHandler
from pathlib import Path

_SENSITIVE_PATTERNS: tuple[tuple[re.Pattern[str], str], ...] = (
    (re.compile(r"(MUSIC_U=)[^;\s\"']+"), r"\1[REDACTED]"),
    (re.compile(r"(__csrf=)[^;\s\"']+"), r"\1[REDACTED]"),
    (re.compile(r"(NMTID=)[^;\s\"']+"), r"\1[REDACTED]"),
    (re.compile(r'("cookie"\s*:\s*")[^"]*(")', re.IGNORECASE), r"\1[REDACTED]\2"),
    (re.compile(r"(X-NCM-Cookie\s*[:=]\s*)[^\s,;\"']+", re.IGNORECASE), r"\1[REDACTED]"),
    (re.compile(r"(X-PaperCrate-Admin-Token\s*[:=]\s*)[^\s,;\"']+", re.IGNORECASE), r"\1[REDACTED]"),
    (re.compile(r"(X-PaperCrate-Device-Token\s*[:=]\s*)[^\s,;\"']+", re.IGNORECASE), r"\1[REDACTED]"),
    (re.compile(r"(Authorization\s*[:=]\s*Bearer\s+)[^\s,;\"']+", re.IGNORECASE), r"\1[REDACTED]"),
)


def sanitize_log_text(text: str) -> str:
    """Redact cookies, tokens, and auth headers from log strings."""
    cleaned = text
    for pattern, replacement in _SENSITIVE_PATTERNS:
        cleaned = pattern.sub(replacement, cleaned)
    return cleaned


class SanitizingFilter(logging.Filter):
    """Logging filter that strips sensitive credential substrings before emission."""

    def filter(self, record: logging.LogRecord) -> bool:
        try:
            msg = record.getMessage()
            redacted = sanitize_log_text(msg)
            if redacted != msg:
                record.msg = redacted
                record.args = ()
        except Exception:
            pass
        return True


class _PrivateRotatingFileHandler(RotatingFileHandler):
    def _open(self):  # type: ignore[override]
        stream = super()._open()
        try:
            os.chmod(self.baseFilename, 0o600)
        except OSError:
            pass
        return stream


def configure_logging(log_dir: Path | None = None, level: str = "INFO", enable_file: bool = True) -> logging.Logger:
    """Configure sanitized console and optional rotating file logging for PaperCrate."""
    numeric_level = getattr(logging, level.upper(), logging.INFO)
    logger = logging.getLogger("papercrate")
    logger.setLevel(numeric_level)
    logger.propagate = False

    # Replace existing handlers cleanly on reconfiguration
    for h in list(logger.handlers):
        logger.removeHandler(h)
        try:
            h.close()
        except Exception:
            pass

    fmt = logging.Formatter("%(asctime)s [%(levelname)s] %(name)s: %(message)s", "%Y-%m-%d %H:%M:%S")
    filt = SanitizingFilter()

    stream_handler = logging.StreamHandler()
    stream_handler.setLevel(numeric_level)
    stream_handler.setFormatter(fmt)
    stream_handler.addFilter(filt)
    logger.addHandler(stream_handler)

    if enable_file and log_dir is not None:
        log_dir.mkdir(parents=True, exist_ok=True)
        log_file = log_dir / "bridge.log"
        file_handler = _PrivateRotatingFileHandler(
            log_file,
            maxBytes=5 * 1024 * 1024,
            backupCount=3,
            encoding="utf-8",
        )
        file_handler.setLevel(numeric_level)
        file_handler.setFormatter(fmt)
        file_handler.addFilter(filt)
        logger.addHandler(file_handler)

    return logger
