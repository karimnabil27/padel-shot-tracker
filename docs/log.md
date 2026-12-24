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
