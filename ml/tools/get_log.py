"""Download a recording from the logger firmware (200 Hz, stored in flash).

How to use it:
  1. On the device: press button A to record. To stop: press it once, then hold it 2 s.
  2. Plug in the USB cable. The recording is in flash, so a power-off is no problem.
  3. From the ml/ folder:  uv run python tools/get_log.py

It downloads every block, checks its checksum, saves
data/raw/test_YYYYMMDD_HHMM.csv (format from CLAUDE.md section 7) plus the battery
log (..._battery.csv), and reports the real sample rate, missing samples and
clipped samples per axis.

Other uses:
  uv run python tools/get_log.py --again      # download the same recording again
  uv run python tools/get_log.py --battery    # only show the battery log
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

from get_recording import AXES, GYRO_WARN_DPS, find_flat_tops, open_port, plot
from live_plot import ACCEL_LIMIT_G, CLIP_MARGIN_G, ESPRESSIF_USB_VID, RAW_DIR, next_csv_path

# ---- The block format. Must match "struct Block" in firmware/logger/logger.ino ----
BLOCK_BYTES = 4096
SAMPLES_PER_BLOCK = 338
MAGIC = 0x314C4450
BLOCK = np.dtype([("magic", "<u4"), ("rec_id", "<u4"), ("seq", "<u4"), ("first", "<u4"),
                  ("read_idx", "<u4"), ("ticks", "<u4"), ("t10us", "<u4"),
                  ("n", "<u2"), ("lost", "<u2"), ("batt_mv", "<u2"), ("flags", "<u2"),
                  ("crc", "<u4"), ("s", "<i2", (SAMPLES_PER_BLOCK, 6))])
assert BLOCK.itemsize == BLOCK_BYTES
CRC_AT = BLOCK.fields["crc"][1]

TICKS_PER_SAMPLE = 128        # the sensor's clock makes 25600 ticks/s, so 128 per sample
ACC_SCALE = 16 / 32768        # raw number -> g
GYR_SCALE = 2000 / 32768      # raw number -> deg/s
GYROS = ["gx", "gy", "gz"]


# ---- Talking to the device --------------------------------------------------
def read_status(ser: serial.Serial) -> dict | None:
    ser.reset_input_buffer()
    ser.write(b"i")
    end = time.time() + 2
    while time.time() < end:
        line = ser.readline().decode("ascii", "ignore").strip()
        if line.startswith("# log "):
            return dict(kv.split("=", 1) for kv in line[6:].split())
    return None


def connect(port: str | None, wanted: tuple[str, ...], timeout_s: float):
    """Wait until the device is plugged in and in one of the wanted states."""
    end, ser, last = time.time() + timeout_s, None, ""
    while time.time() < end:
        try:
            if ser is None:
                name = port or next((p.device for p in list_ports.comports()
                                     if p.vid == ESPRESSIF_USB_VID), None)
                if name:
                    ser = open_port(name)
            status = read_status(ser) if ser else None
            state = status["state"] if status else None
            msg = ("Waiting for the StickS3: plug in the USB cable..." if ser is None else
                   "No answer. Is firmware/logger on the device?" if status is None else
                   {"RUNNING": "Still recording. To stop: press button A, then hold it 2 s.",
                    "IDLE": "The device has no recording.",
                    "DOWNLOADED": "Already downloaded (use --again to repeat). Waiting for a new one..."
                    }.get(state, ""))
            if state in wanted:
                return ser, status
        except serial.SerialException:
            msg = "Can't use the port. Is another program using it? Trying again..."
            if ser is not None:
                ser.close()
            ser = None
        if msg != last:
            print(msg, flush=True)
            last = msg
        time.sleep(1)
    sys.exit("Gave up waiting for the device.")


def crc_ok(raw: bytes) -> bool:
    crc = zlib.crc32(raw[CRC_AT + 4:], zlib.crc32(raw[:CRC_AT]))
    return crc == int.from_bytes(raw[CRC_AT:CRC_AT + 4], "little")


def get_block(ser: serial.Serial, seq: int) -> tuple[str, bytes]:
    """Returns ("OK", data), ("BAD", b"") if flash has no good copy, or ("LOST", b"")."""
    ser.reset_input_buffer()
    ser.write(f"b{seq}\n".encode())
    end = time.time() + 2
    while time.time() < end:
        line = ser.readline().strip()
        if line == f"# BLOCK {seq} BAD".encode():
            return "BAD", b""
        if line == f"# BLOCK {seq} OK".encode():
            raw = ser.read(BLOCK_BYTES)
            good = len(raw) == BLOCK_BYTES and crc_ok(raw)
            return ("OK", raw) if good else ("LOST", b"")
    return "LOST", b""


def download(ser: serial.Serial, first: int, stop: int) -> tuple[np.ndarray, list[int], int]:
    """Returns (blocks, numbers of damaged blocks, how many blocks were asked for again)."""
    good, damaged, repeats = [], [], 0
    for seq in range(first, stop):
        for _ in range(6):
            result, raw = get_block(ser, seq)
            if result == "OK":
                good.append(raw)
                break
            repeats += 1
        else:
            if result == "LOST":
                sys.exit(f"\nBlock {seq} got damaged on the way 6 times. The recording is still "
                         "in flash: run this again.")
            damaged.append(seq)                 # the copy in flash itself is damaged
        if (seq - first) % 50 == 0 or seq == stop - 1:
            print(f"\rDownloading block {seq - first + 1} of {stop - first}", end="", flush=True)
    print()
    return np.frombuffer(b"".join(good), BLOCK), damaged, repeats


def get_battery_log(ser: serial.Serial) -> pd.DataFrame:
    ser.reset_input_buffer()
    ser.write(b"v")
    rows, end = [], time.time() + 5
    while time.time() < end:
        line = ser.readline().decode("ascii", "ignore").strip()
        if line == "# BATT_END":
            break
        if line.startswith("# BATT "):
            rows.append([int(x) for x in line[7:].split(",")])
    df = pd.DataFrame(rows, columns=["seconds", "mv", "usb"])
    return df


# ---- From blocks to samples -------------------------------------------------
def sample_times_ms(blocks: np.ndarray, idx: np.ndarray) -> np.ndarray:
    """When was each sample taken (ms)?

    The sensor takes one sample every 128 ticks of its own clock. That clock is not
    exact (it can be ~1% off and changes with temperature), but every block noted the
    sensor's clock and the ESP32's accurate clock at the same moment. So we go
    sample number -> sensor ticks -> real time.
    """
    ticks, first = np.unique(blocks["ticks"].astype(float), return_index=True)
    real_ms = blocks["t10us"][first] / 100
    whole = np.floor(blocks["ticks"] / TICKS_PER_SAMPLE) - blocks["read_idx"]
    want = (idx + np.median(whole)) * TICKS_PER_SAMPLE
    if len(ticks) < 2:                          # very short recording: assume exactly 200 Hz
        return (want - want[0]) / TICKS_PER_SAMPLE * 5.0
    ms = np.interp(want, ticks, real_ms)
    # Before the first and after the last note: continue at the speed measured nearby.
    k = min(20, len(ticks) - 1)
    start_speed = (real_ms[k] - real_ms[0]) / (ticks[k] - ticks[0])
    end_speed = (real_ms[-1] - real_ms[-1 - k]) / (ticks[-1] - ticks[-1 - k])
    ms = np.where(want < ticks[0], real_ms[0] + (want - ticks[0]) * start_speed, ms)
    ms = np.where(want > ticks[-1], real_ms[-1] + (want - ticks[-1]) * end_speed, ms)
    return ms - ms[0]


def to_table(blocks: np.ndarray) -> tuple[pd.DataFrame, np.ndarray]:
    """All samples as a table in the CSV format, plus each sample's number."""
    raw = np.concatenate([b["s"][:b["n"]] for b in blocks]).astype(int)
    idx = np.concatenate([b["first"] + np.arange(b["n"]) for b in blocks]).astype(int)
    gx, gy, gz, ax, ay, az = raw.T
    # The sensor chip sits turned by 90 degrees in the StickS3: x = +Y, y = -X, z = +Z.
    # (Same directions as M5Unified, so as the imu_stream recordings.)
    df = pd.DataFrame({
        "t_ms": sample_times_ms(blocks, idx).round(1),
        "ax": (ay * ACC_SCALE).round(4), "ay": (-ax * ACC_SCALE).round(4), "az": (az * ACC_SCALE).round(4),
        "gx": (gy * GYR_SCALE).round(2), "gy": (-gx * GYR_SCALE).round(2), "gz": (gz * GYR_SCALE).round(2),
        "imu": "bmi270"})
    return df, idx


# ---- Report -----------------------------------------------------------------
def longest_run(at_limit: np.ndarray) -> int:
    edges = np.flatnonzero(np.diff(np.concatenate([[0], at_limit.astype(int), [0]])))
    return int((edges[1::2] - edges[::2]).max()) if len(edges) else 0


def report(df, idx, blocks, damaged, status) -> list[dict]:
    secs = df.t_ms.iloc[-1] / 1000
    span = idx[-1] - idx[0] + 1
    missing = span - len(idx)
    gaps = np.flatnonzero(np.diff(idx) > 1)
    print(f"\nLength:           {int(secs // 60)} min {secs % 60:.1f} s, {len(df)} samples")
    if secs > 0:
        print(f"Real sample rate: {(span - 1) / secs:.2f} Hz (one sample every {secs * 1000 / (span - 1):.3f} ms)")
    print(f"Missing samples:  {missing}" + "".join(
        f"\n   {idx[i + 1] - idx[i] - 1} missing at {df.t_ms.iloc[i] / 1000:.2f} s" for i in gaps[:10]))
    # Second, independent check: did the sensor's clock run for as long as our samples say?
    ahead = np.floor(blocks["ticks"] / TICKS_PER_SAMPLE) - blocks["read_idx"]
    k = min(5, len(ahead))
    drift = int(np.median(ahead[-k:]) - np.median(ahead[:k]))
    print(f"Sensor clock:     " + ("agrees, nothing missing unnoticed" if abs(drift) <= 1 else
                                   f"WARNING: says {drift} more samples are missing"))
    print(f"Damaged blocks:   {len(damaged)}" + (f" (numbers {damaged[:10]})" if damaged else ""))
    if status["maxfifo"] == "0":                # these counters live in RAM only
        print("Device errors:    not known, the device was restarted after the recording")
    else:
        print(f"Device errors:    {status['errors']}   slowest flash write {status['maxwrite_ms']} ms, "
              f"fullest FIFO {status['maxfifo']} of 2048 bytes")

    print("\nAxis   max         clipped samples   longest in a row")
    limit = ACCEL_LIMIT_G - CLIP_MARGIN_G
    for c in AXES + GYROS:
        v = df[c].abs().to_numpy()
        at = v >= (limit if c in AXES else GYRO_WARN_DPS)
        unit = "g  " if c in AXES else "dps"
        print(f"{c}   {v.max():8.2f} {unit}   {int(at.sum()):8d}          {longest_run(at):8d}")
    print(f"(clipped = {limit} g or more, {GYRO_WARN_DPS} dps or more)")
    return find_flat_tops(df)


def report_battery(batt: pd.DataFrame):
    if batt.empty:
        print("\nBattery log: empty")
        return
    last = batt.iloc[-1]
    print(f"\nBattery: {batt.mv.iloc[0] / 1000:.2f} V at the start, {last.mv / 1000:.2f} V after "
          f"{last.seconds / 60:.0f} min ({len(batt)} readings)")
    on_usb = batt[batt.usb == 1]
    if len(on_usb):
        print(f"   On USB power in {len(on_usb)} readings, last one at {on_usb.seconds.iloc[-1] / 60:.0f} min")
    step = max(1, len(batt) // 12)
    print("   " + "  ".join(f"{r.seconds / 60:.0f}min:{r.mv / 1000:.2f}V" for r in batt.iloc[::step].itertuples()))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--port", help="serial port, e.g. COM4 (default: auto-detect)")
    ap.add_argument("--again", action="store_true", help="download again, even if already done")
    ap.add_argument("--battery", action="store_true", help="only show the battery log")
    ap.add_argument("--timeout", type=float, default=1800, help="seconds to wait (default 1800)")
    ap.add_argument("--no-show", action="store_true", help="only save the plot, don't open a window")
    args = ap.parse_args()

    wanted = ("SAVED", "DOWNLOADED") if args.again or args.battery else ("SAVED",)
    ser, status = connect(args.port, wanted, args.timeout)
    batt = get_battery_log(ser)
    if args.battery:
        report_battery(batt)
        return

    t0 = time.time()
    blocks, damaged, repeats = download(ser, int(status["first"]), int(status["next"]))
    if len(blocks) == 0:
        sys.exit("No readable blocks.")
    print(f"{len(blocks)} blocks in {time.time() - t0:.0f} s, checksums OK ({repeats} asked for again).")
    df, idx = to_table(blocks)
    path = next_csv_path()
    df.to_csv(path, index=False, lineterminator="\n")
    batt.to_csv(path.with_name(path.stem + "_battery.csv"), index=False)
    print(f"Saved {path}")
    ser.write(b"k")                             # only now may the device overwrite it
    if status["state"] == "SAVED" and ser.read_until(b"# CONFIRMED").endswith(b"# CONFIRMED"):
        print("The device now shows DOWNLOADED.")
    ser.close()

    flat = report(df, idx, blocks, damaged, status)
    report_battery(batt)
    fig = plot(df, flat, path.stem)
    png = RAW_DIR / f"{path.stem}.png"
    fig.savefig(png, dpi=110)
    print(f"\nPlot saved to {png}", flush=True)
    if not args.no_show:
        plt.show()


if __name__ == "__main__":
    main()
