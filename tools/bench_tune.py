#!/usr/bin/env python3
"""
Bench calibration & pickup/slip qualification tool for the Ferrofluid Clock.
Connects over USB (DevKit) or the J7 1x4 keyed UART header (115200 8N1).

Examples:
  python tools/bench_tune.py --port COM5 status
  python tools/bench_tune.py --port COM5 ramp --ch 8 --step 5 --dwell 1.5
  python tools/bench_tune.py --port COM5 soak --duty 30 --minutes 10
"""
import argparse
import json
import sys
import time

try:
    import serial
except ImportError:
    serial = None


def send_cmd(ser, cmd: str, wait_s: float = 0.25) -> str:
    ser.reset_input_buffer()
    ser.write((cmd.strip() + "\n").encode("ascii"))
    ser.flush()
    deadline = time.monotonic() + wait_s
    chunks = []
    while time.monotonic() < deadline:
        n = getattr(ser, "in_waiting", 0)
        if n > 0:
            chunks.append(ser.read(n))
            if b"\n" in chunks[-1]:
                break
        else:
            time.sleep(0.02)
    extra = ser.read_all()
    if extra:
        chunks.append(extra)
    return b"".join(chunks).decode("utf-8", errors="replace").strip()


def extract_json_line(raw: str):
    for line in reversed(raw.splitlines()):
        s = line.strip()
        if s.startswith("{") and s.endswith("}"):
            return json.loads(s)
    raise ValueError(f"No JSON telemetry line found in: {raw!r}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Ferrofluid Clock UART bench qualification tool")
    ap.add_argument("--port", required=True, help="Serial port (e.g., COM5 or /dev/ttyUSB0)")
    ap.add_argument("--baud", type=int, default=115200)
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("status", help="Query live JSON telemetry")
    sub.add_parser("sweep", help="Trigger full 4-digit drain/lift pool sweep")
    sub.add_parser("resume", help="Exit manual bench mode and resume clock")
    sub.add_parser("estop", help="Force all coils OFF (/OE HIGH)")

    p_ramp = sub.add_parser("ramp", help="Ramp one coil start->end->start to find pickup & slip duty")
    p_ramp.add_argument("--ch", type=int, required=True, help="Channel 0..31")
    p_ramp.add_argument("--start", type=int, default=0, help="Starting duty %% (0..100)")
    p_ramp.add_argument("--end", type=int, default=100, help="Peak duty %% (0..100)")
    p_ramp.add_argument("--step", type=int, default=5, help="Duty step %% (1..100)")
    p_ramp.add_argument("--dwell", type=float, default=1.5, help="Seconds per step")

    p_soak = sub.add_parser("soak", help="Log rail V & estimated power during thermal soak")
    p_soak.add_argument("--duty", type=int, default=30, help="All-channel duty %% (0..100)")
    p_soak.add_argument("--minutes", type=float, default=10.0, help="Soak duration in minutes")
    p_soak.add_argument("--seconds", type=float, default=None, help="Soak duration in seconds (overrides --minutes)")

    args = ap.parse_args()
    if args.cmd == "ramp":
        if not (0 <= args.ch <= 31):
            ap.error("--ch must be in 0..31")
        if not (0 <= args.start <= args.end <= 100):
            ap.error("--start and --end must satisfy 0 <= start <= end <= 100")
        if not (1 <= args.step <= 100):
            ap.error("--step must be in 1..100")
        if args.dwell < 0:
            ap.error("--dwell must be >= 0")
    elif args.cmd == "soak":
        if not (0 <= args.duty <= 100):
            ap.error("--duty must be in 0..100")
        if args.minutes <= 0 or (args.seconds is not None and args.seconds <= 0):
            ap.error("soak duration must be > 0")

    if serial is None:
        print("Error: pyserial not installed. Run: pip install pyserial", file=sys.stderr)
        return 1

    with serial.Serial(args.port, args.baud, timeout=1.0) as ser:
        if args.cmd == "status":
            print(send_cmd(ser, "STATUS"))
        elif args.cmd == "sweep":
            print(send_cmd(ser, "SWEEP"))
        elif args.cmd == "resume":
            print(send_cmd(ser, "RESUME"))
        elif args.cmd == "estop":
            print(send_cmd(ser, "ESTOP"))
        elif args.cmd == "ramp":
            try:
                up = list(range(args.start, args.end + 1, args.step))
                if up[-1] != args.end:
                    up.append(args.end)
                down = list(reversed(up[:-1]))
                for d in up + down:
                    resp = send_cmd(ser, f"TEST {args.ch} {d}")
                    st = send_cmd(ser, "STATUS")
                    print(f"CH{args.ch:02d} @ {d:3d}% | {resp} | {st}")
                    time.sleep(args.dwell)
            finally:
                send_cmd(ser, "RESUME")
        elif args.cmd == "soak":
            duration_s = args.seconds if args.seconds is not None else args.minutes * 60.0
            end_t = time.monotonic() + duration_s
            print(send_cmd(ser, f"ALL {args.duty}"))
            try:
                while time.monotonic() < end_t:
                    raw = send_cmd(ser, "STATUS")
                    ts = time.strftime("%H:%M:%S")
                    try:
                        j = extract_json_line(raw)
                        print(f"[{ts}] rail={j['rail_v']:.2f}V  I={j['est_amps']:.2f}A  P={j['est_watts']:.1f}W  faults=0x{j['faults']:x}")
                    except Exception:
                        print(f"[{ts}] {raw}")
                    time.sleep(min(5.0, max(0.1, end_t - time.monotonic())))
            finally:
                send_cmd(ser, "RESUME")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
