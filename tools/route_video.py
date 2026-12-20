"""Encode a local --route DIR --record session at its actual refresh cadence."""
import argparse
import csv
from pathlib import Path
import subprocess


def encode(folder):
    with (folder / "frames.csv").open(newline="") as trace:
        ticks = [int(row["tick"]) for row in csv.DictReader(trace)]
    if not ticks:
        raise SystemExit("the recording has no frames")
    # Pipe each frame for the number of refreshes it was held. A constant
    # 30 fps encode would drift during fades, room changes and fast mode.
    cmd = ["ffmpeg", "-v", "error", "-y", "-f", "image2pipe", "-framerate", "60",
           "-c:v", "bmp", "-i", "pipe:0", "-i", folder / "mix.wav", "-c:v", "libx264",
           "-crf", "14", "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "192k",
           "-movflags", "+faststart", folder / "route.mp4"]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE) as encoder:
        previous = None
        for tick in ticks:
            if tick != previous:
                image = (folder / f"tick-{tick}.bmp").read_bytes()
                previous = tick
            encoder.stdin.write(image)
        encoder.stdin.close()
        if encoder.wait():
            raise SystemExit("ffmpeg failed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    encode(parser.parse_args().folder)
