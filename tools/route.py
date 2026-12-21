"""Check a C1 run and its save in fresh player processes. Keep outputs local."""
import argparse
import csv
import math
from pathlib import Path
import statistics
import subprocess
import wave

try:
    import psutil
except ImportError:
    psutil = None


def run(command):
    peak = 0
    with subprocess.Popen(command) as proc:
        if psutil:
            process = psutil.Process(proc.pid)
            while proc.poll() is None:
                try:
                    mem = process.memory_info()
                    peak = max(peak, getattr(mem, "peak_wset", mem.rss))
                    process.wait(timeout=0.015)
                except psutil.TimeoutExpired:
                    continue
                except psutil.NoSuchProcess:
                    break
        if proc.wait():
            raise subprocess.CalledProcessError(proc.returncode, command)
    return f"{peak / 2**20:.1f} MiB" if peak else "unavailable (install psutil)"


def read(path):
    with path.open(newline="") as file:
        return [{key: int(value) for key, value in row.items()} for row in csv.DictReader(file)]


def state(row):
    return tuple(row[k] for k in ("tick", "pass", "level", "camera_x", "camera_y", "x", "y", "door"))


def report(rows, key):
    # Exclude the final screenshot readback and the setup before the first present.
    times = sorted(r[key] / 1000 for r in rows[1:] if r["tick"] != 479)
    p95 = times[math.ceil(len(times) * 0.95) - 1]
    return (f"median {statistics.median(times):.3f}, p95 {p95:.3f}, max {times[-1]:.3f} ms, "
            f"{sum(t > 25 for t in times)} over 25 ms")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path)
    parser.add_argument("data", type=Path, help="Path to DATA.DAT")
    parser.add_argument("work", type=Path)
    parser.add_argument("--size", default="1920x1080")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--pace", action="store_true", help="pace presentations at 60 Hz")
    mode.add_argument("--record", action="store_true", help="capture native frames and selected output frames")
    parser.add_argument("--enhanced", action="store_true")
    parser.add_argument("--vista", action="store_true")
    parser.add_argument("--relief", action="store_true")
    parser.add_argument("--wide", action="store_true")
    parser.add_argument("--packs", type=str)
    parser.add_argument("--foley", action="store_true")
    parser.add_argument("--mute-music", action="store_true")
    args = parser.parse_args()
    command = [args.game, args.data, "--size", args.size, "--route", args.work]
    if args.relief:
        command += ["--relief", "1"]
    if args.wide:
        command += ["--wide", "1"]
    if args.vista:
        command += ["--vista", "1"]
    if args.enhanced:
        command += ["--enhanced", "1"]
    if args.foley:
        command += ["--foley", "1"]
    if args.mute_music:
        command += ["--music", "0"]
    if args.packs:
        command += ["--packs", args.packs]
    peak = run(command + (["--record"] if args.record else ["--pace"] if args.pace else []))
    rows = read(args.work / "frames.csv")
    session = (args.work / "session.txt").read_text().strip()
    print(session)
    if args.relief and ", relief," not in session:
        raise SystemExit("requested 3D presentation fell back to software")
    if args.record:
        with wave.open(str(args.work / "mix.wav"), "rb") as mix:
            if (mix.getnchannels(), mix.getframerate(), mix.getsampwidth(), mix.getnframes()) != (2, 44100, 2, 735 * len(rows)):
                raise SystemExit("audio recording does not match the presentation clock")
    ticks = {row["tick"]: row for row in rows if row["pass"] == 0}
    if list(ticks) != list(range(480)) or not ticks[40]["door"] or ticks[165]["door"]:
        raise SystemExit("incomplete route or unexpected door state")
    if ticks[380]["camera_x"] != 768 or ticks[400]["camera_x"] != 1024:
        raise SystemExit("expected to cross the door into the next room")
    run(command + ["--resume"])
    tail = read(args.work / "resume.csv")
    if list(map(state, tail)) != [state(row) for row in rows if row["tick"] >= 220]:
        raise SystemExit("reloaded run diverged")
    if (args.work / "screen-479.png").read_bytes() != (args.work / "resume-479.png").read_bytes():
        raise SystemExit("final picture changed on reload")
    print(f"{args.size}: {len(rows)} presents, door open, room crossed, reload matched, peak RSS {peak}")
    if not args.record:
        print("Frame work including presentation:", report(rows, "work_us"))
        if args.pace:
            print("Presentation intervals:", report(rows, "interval_us"))


if __name__ == "__main__":
    main()
