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
