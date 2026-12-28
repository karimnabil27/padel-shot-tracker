"""Live plot of the StickS3 IMU stream (Step 3: first contact + clipping test).

Reads the CSV lines that firmware/imu_stream prints over USB serial
(t_ms,ax,ay,az,gx,gy,gz), and shows the last few seconds of all 6 values.

  * Top plot: accelerometer (g) with red lines at +-16 g (the sensor limit).
  * Bottom plot: gyroscope (deg/s) with grey lines at +-2000 deg/s.
  * CLIP: if any accel axis comes within 0.2 g of 16 g, that sample is marked
    with a red x, the title turns red, and the console prints it.

Keys (click the plot window first):
  s   start recording / stop and save to data/raw/test_YYYYMMDD_HHMM.csv
  c   clear the clip counter
  q   quit (saves first if you are recording)

Run from the ml/ folder:
  uv run python tools/live_plot.py               # finds the StickS3 port itself
  uv run python tools/live_plot.py --port COM5   # or name the port
  uv run python tools/live_plot.py --demo        # fake data, no device needed
"""

import argparse
import math
import random
import sys
import threading
import time
from collections import deque
from datetime import datetime
from pathlib import Path

import matplotlib.pyplot as plt
from matplotlib.animation import FuncAnimation

# ---- Settings ---------------------------------------------------------------
SAMPLE_RATE_HZ = 100
ACCEL_LIMIT_G = 16.0          # BMI270 maximum at +-16 g
CLIP_MARGIN_G = 0.2           # "clipping" if an axis is within this of the limit
GYRO_LIMIT_DPS = 2000.0
ESPRESSIF_USB_VID = 0x303A    # USB vendor id of the ESP32-S3 inside the StickS3

REPO_ROOT = Path(__file__).resolve().parents[2]   # .../padel-shot-tracker
RAW_DIR = REPO_ROOT / "data" / "raw"
CSV_HEADER = "t_ms,ax,ay,az,gx,gy,gz,imu"         # format from CLAUDE.md section 7


# ---- Shared state between the reader thread and the plot --------------------
class Stream:
    """Holds the last few seconds of samples plus the recording buffer."""

    def __init__(self, window_s: float):
        n = int(window_s * SAMPLE_RATE_HZ)
        self.lock = threading.Lock()
        self.t = deque(maxlen=n)                         # t_ms
        self.ch = [deque(maxlen=n) for _ in range(6)]    # ax ay az gx gy gz
        self.clip = deque(maxlen=n)                      # True if sample clipped
        self.recording = False
        self.rows = []                                   # samples being recorded
        self.clip_events = 0                             # clip episodes so far
        self.last_clip_wall = 0.0                        # time.time() of last clip
        self._in_clip = False
        self.status = "waiting for data..."
        self.n_samples = 0

    def add(self, t_ms: int, values: list[float]) -> None:
        ax, ay, az = values[:3]
        clipped = max(abs(ax), abs(ay), abs(az)) >= ACCEL_LIMIT_G - CLIP_MARGIN_G
        with self.lock:
            self.t.append(t_ms)
            for dq, v in zip(self.ch, values):
                dq.append(v)
            self.clip.append(clipped)
            self.n_samples += 1
            if self.recording:
                self.rows.append((t_ms, *values))
            # Count a clip "episode" once, not once per sample.
            if clipped and not self._in_clip:
                self.clip_events += 1
                self.last_clip_wall = time.time()
                print(f"CLIP #{self.clip_events} at t={t_ms} ms: "
                      f"ax={ax:.2f} ay={ay:.2f} az={az:.2f} g")
            self._in_clip = clipped


def parse_line(line: str):
    """'1234,0.01,-0.02,1.00,0.5,0.1,-0.3' -> (1234, [6 floats]) or None."""
    parts = line.strip().split(",")
    if len(parts) != 7:
        return None
    try:
        return int(float(parts[0])), [float(p) for p in parts[1:]]
    except ValueError:
        return None   # header line or garbage


# ---- Data sources -----------------------------------------------------------
def find_port() -> str:
    from serial.tools import list_ports
    ports = list(list_ports.comports())
    for p in ports:
        if p.vid == ESPRESSIF_USB_VID:
            return p.device
    if len(ports) == 1:
        return ports[0].device
    names = ", ".join(f"{p.device} ({p.description})" for p in ports) or "none"
    sys.exit(f"Could not find the StickS3. Ports seen: {names}. Use --port COMx.")


def serial_reader(stream: Stream, port: str, baud: int, stop: threading.Event):
    import serial
    try:
        ser = serial.Serial(port, baud, timeout=0.5)
    except serial.SerialException as e:
        stream.status = f"cannot open {port}: {e}"
        print(stream.status)
        return
    print(f"Connected to {port}")
    stream.status = f"connected: {port}"
    ser.write(b"i")   # ask the firmware to print its settings ('#' lines)
    while not stop.is_set():
        try:
            raw = ser.readline()
        except serial.SerialException as e:
            stream.status = f"DISCONNECTED: {e}"
            print(stream.status)
            break
        line = raw.decode("ascii", errors="ignore").strip()
        if not line:
            continue
        if line.startswith("#"):
            print(line)            # firmware status, e.g. the range check
            continue
        parsed = parse_line(line)
        if parsed:
            stream.add(*parsed)
    ser.close()


def demo_reader(stream: Stream, stop: threading.Event):
    """Fake 100 Hz data: still wrist + a 'swing' every 2 s, some above 16 g."""
    stream.status = "DEMO data (no device)"
    t0 = time.perf_counter()
    i = 0
    next_swing, swing_peak = 1.0, 0.0
    while not stop.is_set():
        t = i / SAMPLE_RATE_HZ
        if t >= next_swing + 0.4:                 # schedule the next swing
            next_swing = t + 2.0
            swing_peak = random.uniform(6, 22)    # sometimes over the limit
        pulse = math.exp(-((t - next_swing) / 0.04) ** 2) if t >= next_swing - 0.2 else 0.0
        ax = swing_peak * pulse + random.gauss(0, 0.02)
        ay = -0.4 * swing_peak * pulse + random.gauss(0, 0.02)
        az = 1.0 + random.gauss(0, 0.02)
        # Real sensor: values stop at the limit -> the "flat top" we look for.
        ax, ay = (max(-ACCEL_LIMIT_G, min(ACCEL_LIMIT_G, v)) for v in (ax, ay))
        gz = 1500 * pulse * math.sin((t - next_swing) * 40) + random.gauss(0, 1)
        stream.add(int(t * 1000), [ax, ay, az, random.gauss(0, 1), random.gauss(0, 1), gz])
        i += 1
        time.sleep(max(0.0, t0 + i / SAMPLE_RATE_HZ - time.perf_counter()))


# ---- Saving -----------------------------------------------------------------
def next_csv_path() -> Path:
    """data/raw/test_YYYYMMDD_HHMM.csv, or ..._2.csv if that name is taken."""
    RAW_DIR.mkdir(parents=True, exist_ok=True)
    stem = f"test_{datetime.now():%Y%m%d_%H%M}"
    path, n = RAW_DIR / f"{stem}.csv", 2
    while path.exists():
        path = RAW_DIR / f"{stem}_{n}.csv"
        n += 1
    return path


def save_recording(stream: Stream) -> Path | None:
    with stream.lock:
        rows, stream.rows = stream.rows, []
        stream.recording = False
    if not rows:
        print("Nothing recorded.")
        return None
    path = next_csv_path()
    with path.open("w", newline="") as f:
        f.write(CSV_HEADER + "\n")
        for t_ms, ax, ay, az, gx, gy, gz in rows:
            f.write(f"{t_ms},{ax:.3f},{ay:.3f},{az:.3f},{gx:.2f},{gy:.2f},{gz:.2f},bmi270\n")
    secs = len(rows) / SAMPLE_RATE_HZ
    print(f"Saved {len(rows)} samples ({secs:.1f} s) to {path}")
    return path


# ---- Plot -------------------------------------------------------------------
def run_plot(stream: Stream, window_s: float, stop: threading.Event):
    # Free the keys we use from matplotlib's built-in shortcuts
    # ('s' = save figure, 'c' = back) so they only do our thing.
    for key, used in (("keymap.save", "s"), ("keymap.back", "c")):
        plt.rcParams[key] = [k for k in plt.rcParams[key] if k != used]

    fig, (ax_acc, ax_gyr) = plt.subplots(2, 1, sharex=True, figsize=(11, 7))
    colors = ["tab:blue", "tab:orange", "tab:green"]

    acc_lines = [ax_acc.plot([], [], c, lw=1, label=n)[0]
                 for c, n in zip(colors, ["ax", "ay", "az"])]
    clip_marks = ax_acc.plot([], [], "rx", ms=7, mew=2, label="clip")[0]
    for y in (ACCEL_LIMIT_G, -ACCEL_LIMIT_G):
        ax_acc.axhline(y, color="red", lw=1.5)
    ax_acc.set_ylim(-18, 18)
    ax_acc.set_ylabel("acceleration (g)")
    ax_acc.legend(loc="upper left", ncol=4, fontsize=8)
    ax_acc.grid(alpha=0.3)

    gyr_lines = [ax_gyr.plot([], [], c, lw=1, label=n)[0]
                 for c, n in zip(colors, ["gx", "gy", "gz"])]
    for y in (GYRO_LIMIT_DPS, -GYRO_LIMIT_DPS):
        ax_gyr.axhline(y, color="grey", lw=1, ls="--")
    ax_gyr.set_ylim(-2200, 2200)
    ax_gyr.set_ylabel("rotation (deg/s)")
    ax_gyr.set_xlabel("seconds (0 = now)")
    ax_gyr.set_xlim(-window_s, 0)
    ax_gyr.legend(loc="upper left", ncol=3, fontsize=8)
    ax_gyr.grid(alpha=0.3)

    title = fig.suptitle("")
    info = fig.text(0.01, 0.005, "keys: s = start/stop saving   c = clear clips   q = quit",
                    fontsize=8, color="grey")

    def update(_frame):
        with stream.lock:
            if not stream.t:
                title.set_text(stream.status)
                return
            t_last = stream.t[-1]
            x = [(t - t_last) / 1000.0 for t in stream.t]
            chans = [list(dq) for dq in stream.ch]
            clips = list(stream.clip)
            rec, n_rec = stream.recording, len(stream.rows)
            clip_events, last_clip = stream.clip_events, stream.last_clip_wall

        for line, ys in zip(acc_lines, chans[:3]):
            line.set_data(x, ys)
        for line, ys in zip(gyr_lines, chans[3:]):
            line.set_data(x, ys)
        # Red x on the axis value that is closest to the limit, for clipped samples.
        cx, cy = [], []
        for i, c in enumerate(clips):
            if c:
                v = max((chans[0][i], chans[1][i], chans[2][i]), key=abs)
                cx.append(x[i])
                cy.append(v)
        clip_marks.set_data(cx, cy)

        peak = max(math.sqrt(a * a + b * b + c * c)
                   for a, b, c in zip(chans[0], chans[1], chans[2]))
        clip_now = time.time() - last_clip < 2.0 and clip_events > 0
        parts = [f"{'CLIP!  ' if clip_now else ''}peak |a| (last {window_s:.0f} s): {peak:.2f} g",
                 f"clip events: {clip_events}"]
        if rec:
            parts.append(f"REC {n_rec / SAMPLE_RATE_HZ:.1f} s")
        title.set_text("   |   ".join(parts))
        title.set_color("red" if clip_now else ("darkred" if rec else "black"))

    def on_key(event):
        if event.key == "s":
            if stream.recording:
                save_recording(stream)
            else:
                with stream.lock:
                    stream.rows = []
                    stream.recording = True
                print("Recording... press s again to stop and save.")
        elif event.key == "c":
            with stream.lock:
                stream.clip_events = 0
                stream.last_clip_wall = 0.0
            print("Clip counter cleared.")

    def on_close(_event):
        if stream.recording:
            save_recording(stream)
        stop.set()

    fig.canvas.mpl_connect("key_press_event", on_key)
    fig.canvas.mpl_connect("close_event", on_close)
    _anim = FuncAnimation(fig, update, interval=50, cache_frame_data=False)  # ~20 fps
    plt.tight_layout(rect=(0, 0.02, 1, 0.96))
    plt.show()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--port", help="serial port, e.g. COM5 (default: auto-detect)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--window", type=float, default=5.0, help="seconds shown (default 5)")
    ap.add_argument("--demo", action="store_true", help="fake data, no device needed")
    args = ap.parse_args()

    stream = Stream(args.window)
    stop = threading.Event()
    if args.demo:
        target, targs = demo_reader, (stream, stop)
    else:
        port = args.port or find_port()
        target, targs = serial_reader, (stream, port, args.baud, stop)
    threading.Thread(target=target, args=targs, daemon=True).start()

    run_plot(stream, args.window, stop)


if __name__ == "__main__":
    main()
