# Step 3 — First contact + clipping test (checklist)

Goal: see the 6 IMU values live, and find out whether full-power smashes go past
the BMI270's **±16 g** limit. If they do, the signal gets a **flat top** (it sticks at
16 g), and we need the LSM6DSO32 backup sensor (±32 g, ordered 24 Dec 2026).

Tools: `firmware/imu_stream/` (sketch), `ml/tools/live_plot.py` (live plotter, cable in) and
`ml/tools/get_recording.py` (downloads and plots a recording made without the cable).

---

## A. Upload the firmware

- [x] Plug the StickS3 into the laptop with the PS5 cable.
- [x] Find its port (Windows calls it `USB Serial Device`; ours was `COM3` with the factory
  firmware and is `COM4` with ours):
  ```powershell
  arduino-cli board list
  ```
- [x] Compile + upload (replace `COM4` with your port):
  ```powershell
  arduino-cli compile --fqbn m5stack:esp32:m5stack_sticks3 firmware/imu_stream
  arduino-cli upload  --fqbn m5stack:esp32:m5stack_sticks3 -p COM4 firmware/imu_stream
  ```
  If the upload can't connect (`Write timeout`), put the board in **download mode**: with USB plugged in,
  hold the power button on the side for ~2 s until the green LED blinks, then let go. The port number can
  change, so run `board list` again before uploading. If the board stays silent after the upload,
  click the power button once to restart it.
- [ ] Screen check:
  - first line is **green** `+-16g / 2000dps OK` (red `RANGE NOT SET!` = stop, report it),
  - lying still on the table, `now |a|` reads **~1.00 g** (0.97–1.03 is fine).
    ~0.50 g or ~2.00 g means the ±16 g scaling is wrong — stop and report.
  - `late:` stays at **0** (it counts missed 10 ms samples).
- [x] Press **button A** (blue, on the front): recording starts. Press it again: it stops.

## B. Run the live plotter

The plotter and `arduino-cli monitor` can't use the port at the same time — close the monitor first.

- [x] ```powershell
      cd ml
      uv run python tools/live_plot.py
      ```
  (or `--port COM4` if it can't find the board; `--demo` runs it without the device).
- [x] The console prints the `#` status lines, including
  `ACC_RANGE=0x03 ... GYR_RANGE=0x00` (0x03 = ±16 g, 0x00 = ±2000 °/s).
- [ ] Tilt the device slowly: one accel axis reads +1 g when it points up, −1 g pointing down.
- [ ] Keys (click the plot window first): **s** start/stop saving to
  `data/raw/test_YYYYMMDD_HHMM.csv`, **c** clear the clip counter, **q** quit.
- [ ] Save 10 s lying still, then check the timing: the `t_ms` steps should be ~10 ms
  (100 Hz).

## C. The test (no cable)

Mount the device with the **A173 watch strap** (CLAUDE.md §5), **USB-C toward the elbow, back of the
hitting wrist**. Keep this orientation forever.

- [ ] Check that the A173 clip holds the StickS3 firmly (it is 15 mm thick, older sticks were 13.5 mm).
  If it doesn't fit, use the backup plastic plate from CLAUDE.md §5.
- [ ] Wear it over the sweatband and add the narrow **safety velcro strap** over the device. Keep the
  screen and button A reachable.
- [ ] Shake your wrist hard: the device must not slide or rattle.

**Never swing with the USB cable attached.** The device records by itself on battery. Make sure nobody
is in swing range.

**How recording works**
- Press button A: the peaks reset and recording starts (`REC` + seconds). Press again to stop. Maximum 5 minutes.
- The screen then says `NOT DOWNLOADED - Don't power off!`. The recording is lost if the device powers off,
  so don't double-click the power button (left side) and don't let the battery run empty.
- Plug in USB and run this from the `ml/` folder. It saves the CSV and a plot to `data/raw/`:
  ```powershell
  uv run python tools/get_recording.py
  ```
- When the screen says `DOWNLOADED`, it is OK to power off or record again.
- To delete a recording without downloading it, hold button A for 2 s.

- [x] **1. Table test (28 Dec 2026):** 71.2 s on battery, 7121 samples, 0 late, no gaps, checksums OK, no restart.
- [x] **2. Baseline — 10 shadow swings** in one recording (no ball, normal forehand / backhand / smash motions),
  ~3 s between them. Download it.
- [x] **3. 10 full-power smashes** in one recording (as hard as in a match; with a ball if you are on court),
  ~3 s between them. Download it.
- [x] **4. Read the result** for each recording: `Max axis`, `Max gyro` and `Flat tops`.
  Result (28 Dec 2026): swings 3.77 g / 663 dps, smashes 15.57 g / 1744 dps, no flat tops. See `docs/log.md`.
  - a **flat top** = 2 or more samples in a row at the ±16 g limit on one axis (marked red in the plot),
  - `Max gyro` from **1950 dps** gives a warning: the gyro limit is 2000 dps, and the LSM6DSO32 has the same limit.

## D. Decide

Decide with **`max axis`**, not `PEAK |a|`. Each axis clips on its own at 16 g. `PEAK |a|` combines all
three axes, so it can pass 16 g with no clipping (12 g on two axes gives |a| ≈ 17 g). The live plotter's
title shows peak |a| too, so don't use that number for the decision.

**Decided on 24 Dec 2026:** a smash clipped, so the LSM6DSO32 is ordered. The recordings now show how often
and how long the signal clips.

| Result on the 10 full-power smashes | Meaning | Action (suggested — confirm with the planner) |
|---|---|---|
| `max axis` always < 14 g, no CLIP | BMI270 is enough | Don't order the LSM6DSO32 |
| `max axis` 14–15.8 g | Close to the limit; real match smashes could go higher | Probably order it (≈ €14) |
| Any CLIP | Clipping | Order the LSM6DSO32 + Grove cable by ~5 Jan 2027 |

## E. Report back

- [ ] `Max axis`, `Max gyro` and `Flat tops` for the recordings from C.2 and C.3.
- [ ] The file names in `data/raw/` (git-ignored, so back them up).
- [ ] Anything odd: wrong gravity reading, upload trouble.
- [ ] Add a short note in `docs/log.md`.
