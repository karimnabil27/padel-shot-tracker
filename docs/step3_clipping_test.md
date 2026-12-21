# Step 3 — First contact + clipping test (checklist)

Goal: see the 6 IMU values live, and find out whether full-power smashes go past
the BMI270's **±16 g** limit. If they do, the signal gets a **flat top** (it sticks at
16 g), and we need the LSM6DSO32 backup sensor (±32 g) — order by **~5 Jan 2027**.

Tools: `firmware/imu_stream/` (sketch) and `ml/tools/live_plot.py` (plotter).

---

## A. Upload the firmware

- [ ] Plug the StickS3 into the laptop with the PS5 cable.
- [ ] Find its port (look for `ESP32` / `USB JTAG/serial`, e.g. `COM5`):
  ```powershell
  arduino-cli board list
  ```
- [ ] Compile + upload (replace `COM5` with your port):
  ```powershell
  arduino-cli compile --fqbn m5stack:esp32:m5stack_sticks3 firmware/imu_stream
  arduino-cli upload  --fqbn m5stack:esp32:m5stack_sticks3 -p COM5 firmware/imu_stream
  ```
  If the upload can't connect, put the board in download mode (see the StickS3 page
  on docs.m5stack.com) and try again.
- [ ] Screen check:
  - first line is **green** `+-16g / 2000dps OK` (red `RANGE NOT SET!` = stop, report it),
  - lying still on the table, `now |a|` reads **~1.00 g** (0.97–1.03 is fine).
    ~0.50 g or ~2.00 g means the ±16 g scaling is wrong — stop and report.
  - `late:` stays at **0** (it counts missed 10 ms samples).
- [ ] Press **button A** (big front button): `PEAK |a|` goes back to ~1.

## B. Run the live plotter

The plotter and `arduino-cli monitor` can't use the port at the same time — close the monitor first.

- [ ] ```powershell
      cd ml
      uv run python tools/live_plot.py
      ```
  (or `--port COM5` if it can't find the board; `--demo` runs it without the device).
- [ ] The console prints the `#` status lines, including
  `ACC_RANGE=0x03 ... GYR_RANGE=0x00` (0x03 = ±16 g, 0x00 = ±2000 °/s).
- [ ] Tilt the device slowly: one accel axis reads +1 g when it points up, −1 g pointing down.
- [ ] Keys (click the plot window first): **s** start/stop saving to
  `data/raw/test_YYYYMMDD_HHMM.csv`, **c** clear the clip counter, **q** quit.
- [ ] Save 10 s lying still, then check the timing: the `t_ms` steps should be ~10 ms
  (100 Hz).

## C. The test

Mount the device as in CLAUDE.md §5 (plate + VHB + strap over a sweatband,
**USB-C toward the elbow, back of the hitting wrist**). Keep this orientation forever.

The data only reaches the laptop over the USB cable, so for the recorded part
the cable stays plugged in. Tape it along the forearm with slack, keep the laptop
close, and make sure nobody is in swing range.

- [ ] **1. Baseline — 10 shadow swings** (no ball, normal forehand / backhand / smash motions)
  - press A on the device, press **s** in the plotter,
  - do 10 swings with ~3 s between them, press **s** again to save,
  - write down the `PEAK |a|` and `max axis` values from the device screen.
- [ ] **2. 10 full-power smashes** (device strapped on, as hard as in a match)
  - press A, press **s**, do 10 smashes with ~3 s between them, press **s** to save,
  - write down `PEAK |a|`, `max axis` and whether `CLIP?` appeared on the screen.
- [ ] **3. Check for flat tops** in the smash file
  - live: a red **x** on the plot and `CLIP!` in the title = an axis within 0.2 g of 16 g,
  - from the saved file (from the `ml/` folder, put in your file name):
    ```powershell
    uv run python -c "import pandas as pd; d=pd.read_csv('../data/raw/test_YYYYMMDD_HHMM.csv'); a=d[['ax','ay','az']].abs(); print('max per axis (g):'); print(a.max()); print('samples >= 15.8 g:', int((a>=15.8).any(axis=1).sum()))"
    ```
  - a **flat top** = 2 or more samples in a row stuck at ~16.0 g on the same axis.

Optional, on court without the laptop: the device runs on its battery and still
shows `PEAK |a|`, `max axis` and `CLIP?` on screen. Read the numbers after each smash
(and press A between them). There's no recording, but you get the peaks from real
smashes with a ball.

## D. Decide

| Result on the 10 full-power smashes | Meaning | Action (suggested — confirm with the planner) |
|---|---|---|
| `max axis` always < 14 g, no CLIP | BMI270 is enough | Don't order the LSM6DSO32 |
| `max axis` 14–15.8 g | Close to the limit; real match smashes could go higher | Probably order it (≈ €14) |
| Any CLIP / flat top | Clipping | Order the LSM6DSO32 + Grove cable by ~5 Jan 2027 |

## E. Report back

- [ ] The numbers from C.1 and C.2 (peak |a| and max axis), CLIP yes/no, flat tops yes/no.
- [ ] The saved file names in `data/raw/` (they are git-ignored — back them up).
- [ ] Anything odd: `late:` above 0, wrong gravity reading, upload trouble.
- [ ] Add a short note in `docs/log.md`.
