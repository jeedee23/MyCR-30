#!/usr/bin/env python3
#2025_11_17_@_22-52-33
"""Simple utility to watch printer serial output for M600 events.

Usage examples:

    python monitor_m600.py --baud 115200
    python monitor_m600.py --port COM7 --keyword "Filament runout"
    python monitor_m600.py --file "C:/OctoPrint/basedir/5000/logs/serial.log"

If no port is provided the script auto-detects the only connected
serial device (or falls back to COM3). On systems where the port is
already in use (e.g. OctoPrint has COM3 open) you can pass --file to
tail a serial log instead. Every received line is echoed as it arrives
so corruption is easy to spot. When the keyword ("M600" unless
overridden) appears anywhere in a line, the script prints an alert with
a timestamp for downstream automation. When monitoring an OctoPrint log
you can ignore chatty "busy" lines so the file growth accurately reflects
real traffic. If no new lines arrive for a configurable time window the
monitor warns that either the printer is paused (e.g. still waiting for
filament) or the print likely completed.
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
    parser.add_argument(
        "--inactivity-seconds",
        type=float,
        default=180.0,
        help="Alert if no new lines arrive for this many seconds (0 to disable, default: 180)."
    )
    parser.add_argument(
        "--show-busy",
        dest="ignore_busy",
        action="store_false",
        help="Do not filter lines containing 'busy'."
    )
    parser.set_defaults(ignore_busy=True)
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


def handle_line(text: str, keyword: str, keyword_display: str) -> bool:
    sys.stdout.write(text)
    if not text.endswith("\n"):
        sys.stdout.write("\n")
    sys.stdout.flush()

    if keyword in text.lower():
        timestamp = dt.datetime.now().isoformat(timespec="seconds")
        print(f"*** ALERT [{timestamp}] keyword '{keyword_display}' detected! ***")
        return True

    return False


def report_inactivity(duration: float, keyword_recent: bool, inactivity_seconds: float, keyword_display: str) -> None:
    now = dt.datetime.now().isoformat(timespec="seconds")
    minutes = duration / 60.0
    if keyword_recent:
        print(
            f"*** ALERT [{now}] No new log lines for {minutes:.1f} min after '{keyword_display}'. "
            "Firmware is likely paused waiting for filament. ***"
        )
    else:
        print(
            f"*** NOTE [{now}] No new log lines for {minutes:.1f} min. "
            "Print probably finished or host is idle. ***"
        )


def should_skip_line(text: str, ignore_busy: bool) -> bool:
    return ignore_busy and "busy" in text.lower()


def tail_file(
    path: str,
    keyword: str,
    keyword_display: str,
    *,
    from_start: bool,
    ignore_busy: bool,
    inactivity_seconds: float,
) -> int:
    if not os.path.exists(path):
        print(f"File '{path}' not found", file=sys.stderr)
        return 1

    print(f"Tailing '{path}' for '{keyword_display}'...")

    try:
        with open(path, "r", encoding="utf-8", errors="replace") as fh:
            if not from_start:
                fh.seek(0, os.SEEK_END)

            last_activity = time.monotonic()
            last_keyword_time: Optional[float] = None
            inactivity_reported = False

            while True:
                line = fh.readline()
                if not line:
                    time.sleep(0.1)
                    if inactivity_seconds > 0:
                        now = time.monotonic()
                        if not inactivity_reported and now - last_activity >= inactivity_seconds:
                            keyword_recent = (
                                last_keyword_time is not None and
                                now - last_keyword_time <= inactivity_seconds
                            )
                            report_inactivity(now - last_activity, keyword_recent, inactivity_seconds, keyword_display)
                            inactivity_reported = True
                    continue
                if should_skip_line(line, ignore_busy):
                    continue

                inactivity_reported = False
                last_activity = time.monotonic()
                if handle_line(line, keyword, keyword_display):
                    last_keyword_time = last_activity
    except KeyboardInterrupt:
        print("\nStopping monitor.")
        return 0
    except OSError as exc:
        print(f"File read error: {exc}", file=sys.stderr)
        return 1


def monitor_serial(
    port: str,
    baud: int,
    timeout: float,
    keyword: str,
    keyword_display: str,
    ignore_busy: bool,
    inactivity_seconds: float,
) -> int:
    try:
        ser = serial.Serial(port, baud, timeout=timeout)
    except SerialException as exc:
        print(f"Failed to open {port}: {exc}", file=sys.stderr)
        return 1

    print(f"Monitoring {port} @ {baud} baud for '{keyword_display}'...")

    last_activity = time.monotonic()
    last_keyword_time: Optional[float] = None
    inactivity_reported = False

    try:
        while True:
            raw = ser.readline()
            if not raw:
                if inactivity_seconds > 0:
                    now = time.monotonic()
                    if not inactivity_reported and now - last_activity >= inactivity_seconds:
                        keyword_recent = (
                            last_keyword_time is not None and
                            now - last_keyword_time <= inactivity_seconds
                        )
                        report_inactivity(now - last_activity, keyword_recent, inactivity_seconds, keyword_display)
                        inactivity_reported = True
                continue
            try:
                text = raw.decode(errors="replace")
            except Exception:  # pragma: no cover - defensive
                text = repr(raw)

            if should_skip_line(text, ignore_busy):
                continue

            inactivity_reported = False
            last_activity = time.monotonic()
            if handle_line(text, keyword, keyword_display):
                last_keyword_time = last_activity
    except KeyboardInterrupt:
        print("\nStopping monitor.")
        return 0
    finally:
        ser.close()


def main() -> int:
    args = parse_args()
    keyword = args.keyword.lower()
    if args.file:
        return tail_file(
            args.file,
            keyword,
            args.keyword,
            from_start=args.from_start,
            ignore_busy=args.ignore_busy,
            inactivity_seconds=args.inactivity_seconds,
        )

    port = resolve_port(args.port)
    return monitor_serial(
        port,
        args.baud,
        args.timeout,
        keyword,
        args.keyword,
        args.ignore_busy,
        args.inactivity_seconds,
    )


if __name__ == "__main__":
    raise SystemExit(main())
