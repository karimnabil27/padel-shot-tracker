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
