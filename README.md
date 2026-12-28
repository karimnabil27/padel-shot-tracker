# Padel Shot Tracker

A wristband that recognises 7 padel shots — **forehand, backhand, forehand volley, backhand volley, smash, lob, bandeja** — with a small neural network running **on the device itself**.

Worn on the hitting wrist, it reads motion at 100 Hz, detects the moment of each shot, classifies it in under 50 ms, shows it on its screen and sends match stats to a phone over Bluetooth.

> **Status:** 🚧 early build — step 3 of 12 done: the device records motion on the wrist without a cable, and the clipping test is finished. Next: data logger + battery test. No model yet. Progress is logged in [`docs/log.md`](docs/log.md).

---

## How it works

```mermaid
flowchart LR
    A[IMU on wrist<br/>accel + gyro, 100 Hz] --> B[Shot detection<br/>peak above threshold]
    B --> C[1 s window<br/>100 × 6 values]
    C --> D[1D CNN<br/>int8, on ESP32-S3]
    D --> E[Shot on screen]
    D --> F[BLE → phone app<br/>match summary]
```

1. **Sense** — the BMI270 IMU gives 6 values per sample: acceleration (`ax, ay, az`, in g) and rotation speed (`gx, gy, gz`, in °/s), 100 times a second.
2. **Detect** — a spike in total acceleration marks a shot; a 1-second window (0.5 s before + 0.5 s after the peak) becomes one example of shape `100 × 6`.
3. **Classify** — a small 1D convolutional network (Conv → Conv → Dense → 7 classes), trained in PyTorch, quantised to int8 and run on the microcontroller.
4. **Report** — the shot appears on the LCD; per-match stats (shots per type, per set, smash power trend) go to a phone app over Bluetooth LE.

## Hardware

| Part | Role |
|---|---|
| [M5StickS3](https://docs.m5stack.com/) (K150) | ESP32-S3, 8 MB flash, 8 MB PSRAM, BMI270 IMU (±16 g, ±2000 °/s), 250 mAh battery, 1.14" LCD, BLE + Wi-Fi |
| Adafruit LSM6DSO32 *(ordered, backup)* | Accelerometer up to ±32 g. Version 1 uses the built-in BMI270; this is only for the case that too many smashes with a ball clip it |
| M5Stack Stick Watch Accessory Kit (A173) + safety velcro strap | Watch strap mount in a **fixed orientation** on the back of the wrist — if the device slides, the data is ruined |

## Data and labelling

| Class | Shot |
|---|---|
| `FOREHAND` | Forehand |
| `BACKHAND` | Backhand |
| `VOLLEY_FH` | Forehand volley |
| `VOLLEY_BH` | Backhand volley |
| `SMASH` | Smash |
| `LOB` | Lob |
| `BANDEJA` | Bandeja and víbora together (the controlled, sliced overhead) |

- Each session is filmed with a phone on a tripod and starts with **sync taps** on the device, visible both on video and as spikes in the sensor data.
- Shots are labelled from the video; labels are stored as `shot_time_ms, shot_type, notes`.
- The data is split **by session, not by shot** (≈ 70 / 15 / 15), so the test score reflects a day the model has never seen.

## Targets

| Metric | Target |
|---|---|
| Accuracy on an unseen session | **≥ 85 %** (similar wrist-sensor research reports ~88–91 %) |
| Model size | < 100 KB (int8) |
| Prediction time | < 50 ms after impact |
| Battery | ≥ 90 min (a full match) |
| Generalisation | Tested on a second player |

Expected hard cases: **volley vs backhand** and **bandeja vs smash** — similar swings look alike at the wrist. Results will report per-class precision/recall and a confusion matrix, including what didn't work.

## Results so far

**Clipping test (28 Dec 2026)** — does a full-power smash go past the sensor's ±16 g limit? Recorded on battery at 100 Hz, **without a ball**:

| Recording | Max on one axis | Max rotation | Clipped | Missed samples |
|---|---|---|---|---|
| Practice swings | 3.77 g | 663 °/s | 0 | 0 |
| 12 full-power smashes | **15.57 g** (limit 16) | **1744 °/s** (limit 2000) | 0 | 0 |

The hardest smashes sit right at the limit: none of these 12 clipped, but one smash in an earlier, unrecorded try did. Smashes with a ball are still to be tested.

## Roadmap

| # | Step | Status |
|---|---|---|
| 1 | Order hardware | ✅ |
| 2 | Laptop setup (toolchain, first sketch compiles) | ✅ |
| 3 | First contact + clipping test (full-power smashes vs ±16 g) | ✅ |
| 4 | Data logger + battery test | ⏳ next |
| 5 | Collect + label data (100+ examples per shot type) | |
| 6 | Automatic shot detection | |
| 7 | Train baseline + 1D CNN on laptop | |
| 8 | Test on an unseen session | |
| 9 | On-device AI (int8 on ESP32-S3) | |
| 10 | Phone app (BLE match summary) | |
| 11 | Final tests | |
| 12 | Demo video + results write-up | |

## Repository layout

```
padel-shot-tracker/
├── firmware/        # M5StickS3 code (Arduino, M5Unified)
│   ├── hello_sticks3/   # first test: screen + 6 IMU values as CSV
│   └── imu_stream/      # live stream + recording without a cable (up to 5 min)
├── ml/              # Python (uv); detection, training and evaluation come later
│   └── tools/
│       ├── live_plot.py      # live plot of the 6 values over USB
│       └── get_recording.py  # download, check and plot a recording
├── data/
│   ├── raw/         # session CSVs (git-ignored, backed up separately)
│   └── labels/      # shot labels per session
├── app/             # phone app (later)
└── docs/
    ├── log.md       # what was done at each step, with numbers
    └── step3_clipping_test.md   # checklist for the clipping test
```

## Getting started

**Firmware** — needs [arduino-cli](https://arduino.github.io/arduino-cli/) with the M5Stack board package and the M5Unified library:

```powershell
arduino-cli config add board_manager.additional_urls https://static-cdn.m5stack.com/resource/arduino/package_m5stack_index.json
arduino-cli core update-index
arduino-cli core install m5stack:esp32
arduino-cli lib install M5Unified

# compile
arduino-cli compile --fqbn m5stack:esp32:m5stack_sticks3 firmware/imu_stream
# upload + watch the output (find the port with: arduino-cli board list)
arduino-cli upload  -p COM5 --fqbn m5stack:esp32:m5stack_sticks3 firmware/imu_stream
arduino-cli monitor -p COM5 -c baudrate=115200
```

**Python** — needs [uv](https://docs.astral.sh/uv/):

```powershell
cd ml
uv sync
uv run python tools/live_plot.py --demo     # simulated data, no device needed
uv run python tools/live_plot.py            # live plot, device plugged in
```

**Record without a cable:**

1. Press the blue button (A) to start and press it again to stop. The limit is 5 minutes.
2. Plug in USB. Don't power the device off before the download, or the recording is lost.
3. Download, check and plot it (saved to `data/raw/`):

```powershell
uv run python tools/get_recording.py
```

## Tech

C++ (Arduino, M5Unified) · ESP32-S3 · Python · NumPy · pandas · Matplotlib · PyTorch · TensorFlow Lite Micro / ESP-DL · Bluetooth LE
