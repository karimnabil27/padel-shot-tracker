"""Download an unplugged recording from the StickS3, save it and plot it.

How to use it:
  1. On the device: press button A to record, press it again to stop.
  2. Plug in the USB cable (don't power the device off, the recording would be lost).
  3. From the ml/ folder:  uv run python tools/get_recording.py

It waits for the device, downloads the recording, checks that nothing is missing,
saves data/raw/test_YYYYMMDD_HHMM.csv (format from CLAUDE.md section 7) and shows
a plot with the +-16 g limits and every flat top marked. The device is only told
"saved" after the file is safely on disk.

Other uses:
  uv run python tools/get_recording.py --file ../data/raw/test_X.csv   # plot a saved file
  uv run python tools/get_recording.py --again                         # download it again
"""

import argparse
import sys
import time
import zlib
from pathlib import Path

import matplotlib.pyplot as plt
import numpy as np
import pandas as pd
import serial
from serial.tools import list_ports

from live_plot import (ACCEL_LIMIT_G, CLIP_MARGIN_G, CSV_HEADER, ESPRESSIF_USB_VID,
                       RAW_DIR, next_csv_path)

AXES = ["ax", "ay", "az"]
SAMPLE_MS = 10            # 100 Hz
GAP_MS = 20               # two samples this far apart = at least one is missing
GYRO_WARN_DPS = 1950      # the gyro limit is 2000 deg/s
FLAT_MIN_SAMPLES = 2      # a flat top = 2+ samples in a row at the limit


# ---- Talking to the device --------------------------------------------------
def open_port(name: str) -> serial.Serial:
    # DTR and RTS are two old control wires. On the ESP32-S3 a certain pattern on
    # them RESTARTS the chip, which would erase the recording. Keep both off.
    ser = serial.Serial()
    ser.port, ser.baudrate, ser.timeout, ser.write_timeout = name, 115200, 0.5, 2
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def read_status(ser: serial.Serial) -> dict | None:
    """Ask for the status and return e.g. {'state': 'SAVED', 'n': '6000', ...}."""
    ser.reset_input_buffer()
    ser.write(b"i")
    end = time.time() + 2
    while time.time() < end:
        line = ser.readline().decode("ascii", "ignore").strip()
        if line.startswith("# rec "):
            return dict(kv.split("=", 1) for kv in line[6:].split())
    return None


def wait_for_recording(port: str | None, again: bool, timeout_s: float):
    """Wait until a device with a finished recording is plugged in."""
    end = time.time() + timeout_s
    ser, last_msg = None, ""

    def say(msg):
        nonlocal last_msg
        if msg != last_msg:
            print(msg, flush=True)
            last_msg = msg

    while time.time() < end:
        try:
            if ser is None:
                name = port or next((p.device for p in list_ports.comports()
                                     if p.vid == ESPRESSIF_USB_VID), None)
                if name is None:
                    say("Waiting for the StickS3: plug in the USB cable...")
                    time.sleep(0.5)
                    continue
                ser = open_port(name)
            status = read_status(ser)
        except serial.SerialException:          # unplugged, or another program has it
            say("Can't use the port. Is the live plotter still open? Trying again...")
            if ser is not None:
                ser.close()
            ser = None
            time.sleep(1)
            continue
        state = status["state"] if status else None
        if state == "SAVED" or (state == "DOWNLOADED" and again):
            return ser, status
        say({"RUNNING": "Still recording. Press button A to stop it.",
             "IDLE": "The device has no recording. Press button A to start one.",
             "DOWNLOADED": "This recording was already downloaded (use --again to repeat). "
                           "Waiting for a new one...",
             }.get(state, f"No usable answer from the device yet (state: {state})."))
        time.sleep(1)
    sys.exit("Gave up waiting for a recording.")


def get_block(ser: serial.Serial, start: int) -> list[str] | None:
    """Ask for the 100 samples from `start`. None if anything got lost on the way."""
    ser.reset_input_buffer()
    ser.write(f"d{start}\n".encode())
    lines, crc, started = [], 0, False
    last_data = time.time()
    while time.time() - last_data < 1:
        raw = ser.readline()
        if not raw:
            continue
        last_data = time.time()
        text = raw.decode("ascii", "ignore").strip()
        if text == f"# REC_BLOCK start={start}":
            started = True
        elif not started:
            continue                            # a live sample from before the download
        elif text.startswith("# REC_END"):
            end = dict(kv.split("=") for kv in text[10:].split())
            good = (end.get("start") == str(start) and end.get("n") == str(len(lines))
                    and int(end.get("crc", "0"), 16) == crc)
            return lines if good and lines else None
        else:
            crc = zlib.crc32(raw, crc)
            lines.append(text)
    return None


def download(ser: serial.Serial, n_total: int) -> tuple[list[str], int]:
    """Fetch all CSV lines block by block. Returns (lines, number of repeated blocks)."""
    lines, repeats = [], 0
    while len(lines) < n_total:
        for _ in range(10):
            block = get_block(ser, len(lines))
            if block:
                break
            repeats += 1
        else:
            sys.exit(f"Block {len(lines)} failed 10 times. The recording is still on the "
                     "device: don't power it off, and run this again.")
        lines += block
    return lines, repeats


def fetch_and_save(ser: serial.Serial, n_total: int) -> Path:
    t0 = time.time()
    lines, repeats = download(ser, n_total)
    print(f"Downloaded {len(lines)} of {n_total} samples in {time.time() - t0:.1f} s, "
          f"all checksums OK ({repeats} blocks sent again).")

    path = next_csv_path()
    path.write_text(CSV_HEADER + "\n" + "".join(f"{l},bmi270\n" for l in lines), newline="")
    print(f"Saved {path}")

    ser.write(b"k")                             # tell the device it is safe now
    end = time.time() + 3
    while time.time() < end:
        if ser.readline().strip() == b"# REC_CONFIRMED":
            print("The device now shows DOWNLOADED. It is OK to power it off.")
            break
    return path


# ---- Checking the recording -------------------------------------------------
def find_flat_tops(df: pd.DataFrame) -> list[dict]:
    """Runs of 2+ samples in a row stuck at +16 g or at -16 g on one axis."""
    found = []
    for axis in AXES:
        v = df[axis].to_numpy()
        for sign in (1, -1):
            at_limit = np.concatenate([[False], v * sign >= ACCEL_LIMIT_G - CLIP_MARGIN_G, [False]])
            edges = np.flatnonzero(np.diff(at_limit.astype(int)))
            for start, stop in zip(edges[::2], edges[1::2]):
                if stop - start >= FLAT_MIN_SAMPLES:
                    found.append({"axis": axis, "sign": sign, "start": start, "stop": stop,
                                  "t_ms": int(df.t_ms.iloc[start]), "samples": int(stop - start)})
    return sorted(found, key=lambda f: f["t_ms"])


def report(df: pd.DataFrame, status: dict | None) -> list[dict]:
    dt = df.t_ms.diff().dropna()
    gaps = df.t_ms[1:][dt >= GAP_MS]
    secs = (df.t_ms.iloc[-1] - df.t_ms.iloc[0]) / 1000
    a = df[AXES].abs()
    flat = find_flat_tops(df)
    print(f"\nLength:        {secs:.1f} s, {len(df)} samples")
    if len(dt):
        print(f"Sample time:   mean {dt.mean():.3f} ms, min {dt.min():.0f}, max {dt.max():.0f}")
    print(f"Gaps:          {len(gaps)}" + (f" at t_ms {gaps.tolist()[:10]}" if len(gaps) else ""))
    if status:
        print(f"Late samples:  {status['late']}   Repeated sensor values: {status['stale']}")
    print("Max per axis:  " + ", ".join(f"{c} {a[c].max():.2f} g" for c in AXES))
    print(f"Max axis:      {a.max().max():.2f} g")
    gyro = df[["gx", "gy", "gz"]].abs().max().max()
    print(f"Max gyro:      {gyro:.0f} deg/s" + ("   WARNING: near the 2000 deg/s limit" if gyro >= GYRO_WARN_DPS else ""))
    print(f"Near the limit (>= {ACCEL_LIMIT_G - CLIP_MARGIN_G} g): {int((a >= ACCEL_LIMIT_G - CLIP_MARGIN_G).any(axis=1).sum())} samples")
    print(f"Flat tops:     {len(flat)}")
    for f in flat:
        print(f"   t = {f['t_ms'] / 1000:7.2f} s   {'+' if f['sign'] > 0 else '-'}{f['axis']}   "
              f"{f['samples']} samples in a row (~{f['samples'] * SAMPLE_MS} ms)")
    return flat


# ---- Plot -------------------------------------------------------------------
INK, INK_2, GRID, BAD = "#191919", "#666666", "#e7e7e7", "#dc3c3d"
COLORS = dict(zip(AXES, ["#257de0", "#f47230", "#00b894"]))   # colourblind-safe order
MAX_ZOOMS = 4


def draw_signal(ax, df, lw, marker=None):
    t = df.t_ms / 1000
    for y in (ACCEL_LIMIT_G, -ACCEL_LIMIT_G):
        ax.axhline(y, color=INK_2, lw=1.5, ls=(0, (6, 4)), zorder=1)
    for c in AXES:
        ax.plot(t, df[c], color=COLORS[c], lw=lw, label=c, marker=marker, ms=4, zorder=2)
    ax.set_ylim(-19, 19)
    ax.set_yticks([-16, -8, 0, 8, 16])
    ax.grid(color=GRID, lw=1)
    ax.set_axisbelow(True)
    ax.tick_params(colors=INK_2, length=0)
    for side in ax.spines.values():
        side.set_visible(False)


def plot(df: pd.DataFrame, flat: list[dict], name: str) -> plt.Figure:
    # Zoom panels: the longest flat tops, one per moment (two axes can clip together).
    zooms = []
    for f in sorted(flat, key=lambda f: -f["samples"]):
        if all(abs(f["t_ms"] - z["t_ms"]) > 300 for z in zooms):
            zooms.append(f)
    zooms = sorted(zooms[:MAX_ZOOMS], key=lambda f: f["t_ms"])

    fig = plt.figure(figsize=(12, 7.5 if zooms else 4.8), facecolor="white", layout="constrained")
    grid = fig.add_gridspec(2 if zooms else 1, max(1, len(zooms)),
                            height_ratios=[1.2, 1] if zooms else None)
    top = fig.add_subplot(grid[0, :])
    draw_signal(top, df, lw=1)
    t = df.t_ms / 1000
    top.set_xlim(t.iloc[0], max(t.iloc[-1], t.iloc[0] + 0.1))
    top.set_xlabel("seconds since the recording started", color=INK_2)
    top.set_ylabel("acceleration (g)", color=INK_2)
    top.text(1.0, ACCEL_LIMIT_G + 0.4, "+16 g limit", transform=top.get_yaxis_transform(),
             ha="right", va="bottom", color=INK_2, fontsize=9)
    top.text(1.0, -ACCEL_LIMIT_G - 0.4, "\u221216 g limit", transform=top.get_yaxis_transform(),
             ha="right", va="top", color=INK_2, fontsize=9)
    if flat:
        top.plot([f["t_ms"] / 1000 for f in flat], [f["sign"] * 17.6 for f in flat], ls="none",
                 marker="v", ms=8, color=BAD, mec="white", mew=1, label="flat top", zorder=4)
    top.legend(loc="lower left", bbox_to_anchor=(0, 1), ncol=4, frameon=False, labelcolor=INK_2)
    peak = df[AXES].abs().max().max()
    verdict = (f"{len(flat)} flat top{'s' if len(flat) != 1 else ''}: the sensor clipped"
               if flat else "no flat tops")
    fig.suptitle(f"{name}   |   max axis {peak:.2f} g   |   {verdict}", color=INK, fontsize=13)

    for i, f in enumerate(zooms):
        ax = fig.add_subplot(grid[1, i])
        near = df[(df.t_ms > f["t_ms"] - 150) & (df.t_ms < f["t_ms"] + f["samples"] * SAMPLE_MS + 150)]
        draw_signal(ax, near, lw=2, marker="o")
        for g in flat:                          # shade every flat top in this window
            t0, t1 = df.t_ms.iloc[g["start"]] / 1000, df.t_ms.iloc[g["stop"] - 1] / 1000
            if near.t_ms.iloc[0] <= g["t_ms"] <= near.t_ms.iloc[-1]:
                ax.axvspan(t0, t1, color=BAD, alpha=0.15, lw=0, zorder=0)
        ax.set_xlim(near.t_ms.iloc[0] / 1000, near.t_ms.iloc[-1] / 1000)
        ax.locator_params(axis="x", nbins=4)
        ax.set_title(f"{f['t_ms'] / 1000:.2f} s: {f['axis']} flat for {f['samples']} samples",
                     fontsize=10, color=INK)
        ax.set_xlabel("seconds", color=INK_2)
    return fig


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--port", help="serial port, e.g. COM4 (default: auto-detect)")
    ap.add_argument("--file", type=Path, help="plot this CSV instead of downloading")
    ap.add_argument("--again", action="store_true", help="download again, even if already done")
    ap.add_argument("--timeout", type=float, default=1800, help="seconds to wait (default 1800)")
    ap.add_argument("--no-show", action="store_true", help="only save the plot, don't open a window")
    args = ap.parse_args()

    status = None
    if args.file:
        path = args.file
    else:
        ser, status = wait_for_recording(args.port, args.again, args.timeout)
        path = fetch_and_save(ser, int(status["n"]))
        ser.close()

    df = pd.read_csv(path)
    if df.empty:
        sys.exit("The recording is empty.")
    flat = report(df, status)
    fig = plot(df, flat, path.stem)
    png = RAW_DIR / f"{path.stem}.png"
    fig.savefig(png, dpi=110)
    print(f"Plot saved to {png}", flush=True)
    if not args.no_show:
        plt.show()


if __name__ == "__main__":
    main()
