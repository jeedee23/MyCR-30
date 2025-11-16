#!/usr/bin/env python3
"""Simple utility to watch printer serial output for M600 events.

Usage examples:

    python monitor_m600.py --baud 115200
    python monitor_m600.py --port COM7 --keyword "Filament runout"
    python monitor_m600.py --file "C:/OctoPrint/logs/serial.log"

If no port is provided the script auto-detects the only connected
serial device (or falls back to COM3). On systems where the port is
already in use (e.g. OctoPrint has COM3 open) you can pass --file to
tail a serial log instead. Every received line is echoed as it arrives
so corruption is easy to spot. When the keyword ("M600" unless
overridden) appears anywhere in a line, the script prints an alert with
a timestamp for downstream automation.
"""

from __future__ import annotations

import argparse
import datetime as dt
import os
import sys
import time
from typing import Optional

try:
    import serial  # type: ignore
    from serial import SerialException
    from serial.tools import list_ports
except ModuleNotFoundError as err:  # pragma: no cover - import guard
    print("PySerial is required. Install with 'pip install pyserial'", file=sys.stderr)
    raise


def parse_args(argv: Optional[list[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Monitor a serial port for M600 lines")
    parser.add_argument(
        "--port",
        help="Serial port / COM device to open (auto-detect or COM3 by default)"
    )
    parser.add_argument(
        "--baud",
        type=int,
        default=115200,
        help="Baud rate (default: 115200)"
    )
    parser.add_argument(
        "--keyword",
        default="M600",
        help="Keyword to trigger on (default: 'M600')"
    )
    parser.add_argument(
        "--file",
        help="Optional path to a serial log file to tail instead of opening the port"
    )
    parser.add_argument(
        "--from-start",
        action="store_true",
        help="When tailing a log file, read from the beginning instead of the end"
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=1.0,
        help="Serial read timeout in seconds (default: 1.0)"
    )
    return parser.parse_args(argv)


def resolve_port(explicit: Optional[str]) -> str:
    if explicit:
        return explicit

    ports = list(list_ports.comports())
    if len(ports) == 1:
        port = ports[0].device
        print(f"Auto-detected serial port: {port}")
        return port

    print("Falling back to COM3 (specify --port if different).")
    return "COM3"


def handle_line(text: str, keyword: str, keyword_display: str) -> None:
    sys.stdout.write(text)
    if not text.endswith("\n"):
        sys.stdout.write("\n")
    sys.stdout.flush()

    if keyword in text.lower():
        timestamp = dt.datetime.now().isoformat(timespec="seconds")
        print(f"*** ALERT [{timestamp}] keyword '{keyword_display}' detected! ***")


def tail_file(path: str, keyword: str, keyword_display: str, *, from_start: bool) -> int:
    if not os.path.exists(path):
        print(f"File '{path}' not found", file=sys.stderr)
        return 1

    print(f"Tailing '{path}' for '{keyword_display}'...")

    try:
        with open(path, "r", encoding="utf-8", errors="replace") as fh:
            if not from_start:
                fh.seek(0, os.SEEK_END)

            while True:
                line = fh.readline()
                if not line:
                    time.sleep(0.1)
                    continue
                handle_line(line, keyword, keyword_display)
    except KeyboardInterrupt:
        print("\nStopping monitor.")
        return 0
    except OSError as exc:
        print(f"File read error: {exc}", file=sys.stderr)
        return 1


def main() -> int:
    args = parse_args()
    keyword = args.keyword.lower()
    if args.file:
        return tail_file(args.file, keyword, args.keyword, from_start=args.from_start)

    port = resolve_port(args.port)

    try:
        ser = serial.Serial(port, args.baud, timeout=args.timeout)
    except SerialException as exc:
        print(f"Failed to open {port}: {exc}", file=sys.stderr)
        return 1

    print(f"Monitoring {port} @ {args.baud} baud for '{args.keyword}'...")

    try:
        while True:
            raw = ser.readline()
            if not raw:
                continue
            try:
                text = raw.decode(errors="replace")
            except Exception:  # pragma: no cover - defensive
                text = repr(raw)

            handle_line(text, keyword, args.keyword)
    except KeyboardInterrupt:
        print("\nStopping monitor.")
        return 0
    finally:
        ser.close()


if __name__ == "__main__":
    raise SystemExit(main())
