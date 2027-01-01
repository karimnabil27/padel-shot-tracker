# Project log

Short note after every step: what was done, what worked, what failed, numbers.

---

## 2026-12-21 — Step 2: Laptop setup ✅

**Done when:** blank sketch compiles for the StickS3 + uv Python project created → **both done.**

### What was done
1. **Python:** `uv python install 3.14 --default` → `python` and `python3` now work (`Python 3.14.6`, in `~/.local/bin`).
2. **Repo:** `git init -b main`, folders from CLAUDE.md §10 (`firmware/`, `data/raw`, `data/labels`, `ml/`, `app/`, `docs/`), `.gitignore` for Python, Arduino builds, raw data, model files and videos.
3. **arduino-cli 1.6.1** installed with winget (`C:\Program Files\Arduino CLI\arduino-cli.exe`).
   - Board manager URL added: `https://static-cdn.m5stack.com/resource/arduino/package_m5stack_index.json`
   - Core: **m5stack:esp32 3.3.10**
   - Libraries: **M5Unified 0.3.1**, **M5GFX 0.3.1**
   - Shares its boards/libraries with the Arduino IDE (same `Arduino15` folder and sketchbook).
4. **FQBN for M5StickS3 (K150): `m5stack:esp32:m5stack_sticks3`**
   Defaults checked: USB CDC On Boot = Enabled (needed so `Serial` goes over USB-C), Flash 8 MB, PSRAM = OPI, partition 8M (3 MB app).
5. **Sketch** `firmware/hello_sticks3/hello_sticks3.ino`: shows "Hello padel", prints `t_ms,ax,ay,az,gx,gy,gz` as CSV at 100 Hz, 115200 baud.
   Compiles: **585 KB (17 %) flash, 26.6 KB (8 %) RAM.** Not uploaded yet (device not here).
6. **ml/** uv project `padel-ml` (Python 3.14): numpy 2.5.5, pandas 3.1.2, matplotlib 3.11.2, pyserial 3.5 — all import OK.

### Useful commands
```powershell
# compile
arduino-cli compile --fqbn m5stack:esp32:m5stack_sticks3 firmware/hello_sticks3
# upload (when the device is plugged in; find the port with: arduino-cli board list)
arduino-cli upload -p COM5 --fqbn m5stack:esp32:m5stack_sticks3 firmware/hello_sticks3
# watch serial output
arduino-cli monitor -p COM5 -c baudrate=115200
# python
cd ml; uv run python main.py
```

### Problems / notes
- First core install is big (~1 GB download incl. compilers) and took well over 10 min; first compile ~7 min (it builds the whole ESP32 core once). Later compiles are much faster.
- Arduino sketchbook (where libraries live) is in **OneDrive** (`OneDrive\Documents\Arduino`). Works, but OneDrive syncing many small library files can slow things down.
- **For Step 3:** M5Unified's BMI270 driver does not set the accelerometer range explicitly, so it may run at ±8 g instead of the ±16 g we planned. Check this first in Step 3 and set ±16 g before the clipping test, otherwise we would see "clipping" at 8 g.
- `uv python install --default` prints a warning that the option is experimental — harmless.

### Next
Step 3 (when the StickS3 arrives): upload this sketch, live-plot the 6 values, clipping test with 10 full-power smashes.

---

## 2026-12-21 — Step 3 prep (tools ready, nothing uploaded)

The StickS3 hasn't arrived yet, so this prepares everything for the clipping test.
Checklist: [`docs/step3_clipping_test.md`](step3_clipping_test.md).

### What was done
1. **Checked the M5Unified BMI270 driver (0.3.1).** It has **no function to set the range**. It never writes the range
   registers, so the chip stays at its power-on default of **±8 g**. The library also converts raw counts to g
   *assuming* ±8 g (`aRes = 8/32768`). The gyro is ±2000 °/s by default and the library assumes that, so the gyro is fine.
   This confirms the Step 2 suspicion: the hello sketch would have "clipped" at 8 g.
2. **Firmware `firmware/imu_stream/`**
   - After `M5.begin()`, it writes the BMI270 registers directly over the internal I2C bus (address 0x69, falls back to 0x68):
     `ACC_RANGE (0x41) = 0x03` (±16 g), `GYR_RANGE (0x43) = 0x00` (±2000 °/s),
     `ACC_CONF (0x40) = 0xA9`, `GYR_CONF (0x42) = 0xE9` (200 Hz sensor rate, so every 100 Hz read gets a fresh sample).
     Then it reads the range back; the screen shows a green "OK" or a red "RANGE NOT SET!".
   - It multiplies the library's accel values by **2** (16/8) to fix the library's ±8 g assumption. Gyro is unchanged.
   - **100 Hz from a hardware timer**: the ISR only counts ticks and `loop()` takes one sample per tick. Missed
     10 ms slots are counted as `late` on the screen (should stay 0).
   - Serial CSV `t_ms,ax,ay,az,gx,gy,gz` (g, °/s), 115200 baud. Lines starting with `#` are status; sending `i` reprints them.
   - Screen: peak |a|, current |a|, max single-axis value, a `CLIP?` warning at ≥ 15.8 g, and button A resets the peak.
   - Compiles: **593 KB (17 %) flash, 26.6 KB (8 %) RAM**. No warnings from our code (the board package's
     `pins_arduino.h` prints some macro-redefinition warnings — harmless, not ours).
3. **Plotter `ml/tools/live_plot.py`**
   - Auto-finds the StickS3 port (Espressif USB id 0x303A), or `--port COMx`. Shows the last 5 s of all 6 channels at ~20 fps.
   - Red lines at ±16 g. Any accel axis within 0.2 g of 16 g → red x, red `CLIP!` title, console message, and a clip counter.
   - Key **s** starts/stops recording to `data/raw/test_YYYYMMDD_HHMM.csv` (columns `t_ms,ax,ay,az,gx,gy,gz,imu`,
     `imu=bmi270`, as in CLAUDE.md §7). **c** clears the clip counter, **q** quits (saves if recording).
   - `--demo` makes fake data (swings, some over 16 g) to try it without the device.
   - **Tested offline** with the demo data: parsing, the clip threshold (15.79 no / 15.80 yes, one count per episode),
     ~100.2 Hz, the saved CSV format, and the plot drawing. Not tested with real serial data yet (no device).

### Problems / notes
- The ±16 g fix depends on M5Unified's internal ±8 g assumption. If a future M5Unified version sets the range itself,
  the ×2 would double-count. The gravity check catches this: lying still must read ~1.00 g. Don't update M5Unified without re-checking.
- The live recording needs the USB cable plugged in, so the recorded smashes are tethered (taped cable, laptop close).
  Untethered on court, the device screen still shows the peaks, but there's no recording.
  Logging on the device itself is Step 4.

### Next
When the StickS3 arrives: follow `docs/step3_clipping_test.md`, report the peak numbers, then decide on the LSM6DSO32 (order by ~5 Jan 2027 if needed).

---

## 2026-12-24 — Step 3: first contact (sections A + B)

The StickS3 arrived. `imu_stream` runs on it and the sensor readings are correct. The clipping test
itself (section C) is **not done yet**.

### Results (device lying still, 1001 samples over 10 s)
| Check | Expected | Measured | |
|---|---|---|---|
| `ACC_RANGE` | 0x03 (±16 g) | 0x03 | ✅ |
| `GYR_RANGE` | 0x00 (±2000 °/s) | 0x00 | ✅ |
| Gravity, mean of the magnitude | ~1.00 g (0.97–1.03) | 1.014 g (min 1.010, max 1.020) | ✅ |
| Time between samples | ~10 ms | mean 10.000 ms, min 6, max 14 | ✅ |
| `late` during the reading | 0 | 0 | ✅ |
| Gyro at rest | ~0 °/s | 0.20 / 0.16 / −0.21 °/s | ✅ |

- The ×2 accel correction is right: a wrong scale would read ~0.5 g or ~2 g.
- 900 of the 1000 steps were exactly 10 ms. The rest are 50 pairs of 14 ms + 6 ms, which matches the 5 screen redraws
  per second delaying one sample each. `t_ms` records the real time and no sample is lost.
- The BMI270 is at I2C address **0x68**, not 0x69. The firmware tries both, so nothing had to change.
- `live_plot.py` found the port by itself and connected to the real device.

### Problems / notes
- **The first upload failed** (`Write timeout` on COM3, factory firmware). Fix: download mode (hold the side power button ~2 s
  until the green LED blinks). The port then changed to **COM4** and the upload worked.
- **The board stayed silent after the upload**, still in download mode. Fixed from the laptop with
  `esptool --port COM4 --after watchdog-reset flash-id`. One click on the power button should do the same (not tried).
- **Samples are missed when nothing reads the port.** `late` went from 0 to 1194 between closing the serial check and opening
  the plotter. Likely cause: `Serial.printf` waits when the USB buffer is full. Recording with the plotter open was fine
  (0 late over 10 s). Not tested on battery with the cable unplugged, so check `late:` before trusting on-screen peaks there.

### Checklist changes
- Mount is now the A173 watch strap + safety velcro (the VHB plate is the backup).
- The clipping decision uses `max axis`, not `PEAK |a|`, because each axis clips on its own.

### Next
Check on the device: green line on screen, button A reset, tilt test. Then section C (10 shadow swings + 10 full-power smashes).

---

## 2026-12-24 — Step 3: first clipping result

**A full-power smash clipped at ±16 g**, with the device strapped tightly to the wrist and without hitting a ball.

- **Source:** the owner's observation. There is no recording: the plotter had lost its USB connection
  and had logged no clips before that. The exact `max axis` value was not noted.
- **Not done yet:** the full protocol in section C (10 shadow swings + 10 smashes) and the flat-top check in a saved file.
- **Meaning:** the BMI270 range is too small for hard smashes, and ball contact may push the peak higher.
  By the decision table, any clip = order the LSM6DSO32 (±32 g). Waiting for the owner/planner to confirm and order.

### Availability (checked 24 Dec 2026)
- LSM6DSO32, Electrokit: 199 SEK incl. VAT, **2 in stock**, about 1–3 working days (delivery time to Germany not stated).
- Qwiic–Grove cable, Berrybase: €1.90, **out of stock**. Another shop is needed (same cable: SparkFun PRT-15109 or Adafruit 4528).

### Next
Order the sensor + cable (after the planner confirms).

### Correction: the test is now cable-free
The checklist asked for full smashes with the USB cable taped to the arm. That is unsafe and not realistic, so
section C now runs on battery and uses the numbers on the device's screen. Flat tops will be checked once the
device can save data itself (step 4). First thing to check on battery: whether `late:` keeps climbing.

---

## 2026-12-28 — Step 3: unplugged recording works

### What was done
1. **Recording mode in `imu_stream`.** Button A resets the peaks and records every sample at 100 Hz into PSRAM
   (30 000 samples = 5 min = 840 KB). Press again to stop. `NOT DOWNLOADED - Don't power off!` stays on screen until the
   laptop confirms it saved the file. While it is on screen, a short press is ignored; holding the button 2 s deletes the recording.
2. **Max gyro** on any axis, on the live and finished screens, with a warning from 1950 dps.
3. **`ml/tools/get_recording.py`** waits for the device, downloads, checks, saves `data/raw/test_*.csv` and a plot, and marks flat tops.
4. **Missed samples fixed.** Cause: with the cable in and no program reading, `Serial.printf` waited for the laptop (up to 2 s per line).
   USB writes no longer wait, and nothing is streamed while recording.

### Results
| Test | Samples | Late | Gaps | Download |
|---|---|---|---|---|
| **Table test on battery** (unplug, record, plug in) | 7121 in 71.2 s | 0 | 0 | complete, checksums OK, 0 blocks repeated |
| Cable in, port closed most of the time | 8409 in 84.1 s | 0 | 0 | see below |
| Automatic stop at 5 minutes | 30 000 in 300 s | 0 | 0 | complete in 15.6 s, 0 blocks repeated |

- Every step between samples in the battery recording was exactly 10 ms.
- The device did not restart when the cable was plugged in or when the port was opened (its uptime kept counting).

### Problems and fixes
- **The first download version lost lines** (9 of 8409, then 2, then none). Now the recording is sent in blocks of 100 samples with a
  checksum each, and only a damaged block is sent again. Six downloads of one recording were then complete and identical.
- **A long press to stop would have deleted the recording** (found while writing it, before upload). The 2 s hold now only counts if it
  starts on the `NOT DOWNLOADED` screen.

### LSM6DSO32 and the 5 V Grove port (checked on paper, nothing connected)
- SDA/SCL are pulled up to **VIN** (10 kΩ), not to 3.3 V. The StickS3 Grove port gives 5 V, and the ESP32-S3 pins are 3.3 V only.
- **So don't plug it straight in.** Power VIN from 3.3 V (Hat2 pin 7) with the Grove red wire disconnected, or use a level shifter. Details in CLAUDE.md §4.

### Not tested
Flat-top marking has only been tested on simulated data, because no real smash has been recorded yet. Battery life was not measured.

### Next
Record 10 shadow swings and 10 full-power smashes (section C). Planner: decide how to wire 3.3 V to the sensor on the wrist.

---

## 2026-12-28 — Step 3: clipping test results (recorded, no cable)

| Recording | Length | Max axis | Max gyro | Flat tops | Late / gaps |
|---|---|---|---|---|---|
| Practice swings (`test_20261228_1851.csv`) | 38.3 s | 3.77 g | 663 dps | 0 | 0 / 0 |
| Full-power smashes (`test_20261228_1854.csv`), 12 found | 45.0 s | **15.57 g** | **1744 dps** | 0 | 0 / 0 |

Max axis of each smash (g): 10.4, 10.5, 10.9, 11.4, 15.6, 10.7, 12.2, 12.1, 13.3, 15.3, 13.6, 13.5.

- **No clipping in these 12 smashes**, but two of them are between 14 and 15.8 g (the "close to the limit" row of the checklist).
- **On 24 Dec one smash did clip.** The owner confirmed the screen said `CLIP?`, which needs 15.8 g or more on one axis. So hard
  smashes sit right at the ±16 g limit: most fit, the hardest don't. Ordering the LSM6DSO32 was reasonable.
- The peak of a smash is only 1–2 samples wide at 100 Hz, so the true peak can be higher than the recorded one.
- PEAK |a| reached 19.5 g without any clipping, which shows why the decision uses max axis.
- Gyro: highest 1744 of 2000 dps, below the 1950 dps warning. The LSM6DSO32 has the same gyro limit.
- Not known: whether a ball was hit in these smashes. Ball contact may give higher peaks.
- Flat-top marking is still only tested on simulated data, because nothing clipped here.

### Next
Planner: close step 3 and decide (1) whether to start collecting data with the built-in sensor while waiting for the LSM6DSO32, and
(2) how to wire 3.3 V to it.

---

## 2027-01-01 — Step 4a: data logger + battery test (passed)

### What was done
1. **`firmware/logger`** (new sketch, `imu_stream` unchanged). Reads the BMI270 through its FIFO at 200 Hz (±16 g / ±2000 °/s) and writes
   blocks of 338 samples with a checksum to flash, about one every 1.7 s. Screen off while recording, battery voltage once a minute.
2. **Flash layout** (`partitions.csv`): 768 KB for the program, 8 KB for the battery log, **7.18 MB for recordings = 51 min**. No OTA.
3. **`ml/tools/get_log.py`** downloads the blocks, checks them, and saves the CSV, the battery log and a plot. It reports the real sample
   rate, missing samples and clipped samples per axis.
4. **`ml/tools/start_battery_test.py`**, written by the owner: shows the battery voltage and charging status, then starts the battery test.
   The owner also added `charging=` to the logger's status line.

### Results
| Test | Length | Samples | Sample rate | Missing | Checksums |
|---|---|---|---|---|---|
| Short test on battery + power-off (`test_20261228_2036`) | 3 min 12 s | 38,858 | 202.50 Hz | 0 | 115 of 115 blocks OK |
| **Long test on battery + power-off** (`test_20261229_0109`) | **51 min 7.5 s** (stopped by itself, storage full) | 621,244 | 202.52 Hz | **0** | 1838 of 1838 OK |
| **Full charge until empty** (`test_20270101_1523`, last 51 min kept) | **9 h 19 min** | 6,795,490 recorded | 202.54 Hz | 0 in the last 51 min | 1838 of 1838 OK |

**Battery life: 9 h 19 min** (target: 90 min). Voltage: 4.14 V at the start, 3.86 V after 4 h, 3.51 V after 8 h, 2.94 V in the last block.

Also checked:
- Restart in the middle of a recording: 7098 of at least 7112 samples kept, 0 damaged.
- A deliberate 1.5 s pause: all 173 missing samples were found by the download tool.
- Storage full (with a small test version): a normal recording stops and keeps its data, the battery test overwrites its oldest data.

### Good to know
- **The battery run was on a table**, with the screen off and no Bluetooth or model running. The finished wristband will use more power.
- The battery test only keeps the last 51 minutes, so missing samples before that can't be checked. The battery log holds 8.5 h; the total
  length comes from the sample counter in the last block.
- The real sample rate is about 202.5 Hz, not exactly 200. Use the time column, don't assume 5 ms per sample.
- The logger stores raw sensor values without an offset correction, so the gyro does not read exactly 0 at rest (at most about 1 dps).
- Charging: the charger stops at about 4.14 V. With the device switched on, the battery then drained slowly although USB was connected.
  So charge it switched off, or check the voltage before a session.

### Open point for the planner
Battery is no longer the limit, **storage is: 51 minutes**. Enough for step 4b, but a 90-min match needs compression or a download at half time.

### Next
Step 4b, first ball session on court.
