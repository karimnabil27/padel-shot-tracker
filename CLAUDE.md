# Padel Shot Tracker — Project Brief

> This file is the shared memory for the project. Claude (chat) is the **planner** and Claude Code is the **coder**. Keep this file up to date: when a step is finished or a decision changes, update the "Status" and "Decision log" sections.

---

## 1. Why this project exists

- Owner: Computer Science student (GUC Cairo, semesters 5–7 at GIU Berlin until 22 Jan 2027, then back in Egypt for the thesis and the last semesters).
- Career goal: **AI/ML engineering with an edge-AI (embedded) angle**, targeting jobs in **Germany** first, **Saudi Arabia (Jeddah)** second, USA later.
- This is the **flagship portfolio project**: it proves sensors + embedded + ML on a real device + honest testing, built around a sport the owner actually plays (padel).
- Possible extension later (thesis level): a court camera system that tracks ball/players and combines with the wristband.

- **Focus:** the owner's goal is **AI/ML engineer**. Put most effort into the ML side (data quality, model, honest evaluation, optimisation for the device); firmware and the app only need to work well enough to support the ML.

## 2. What we are building

A wristband worn on the **hitting wrist** that:
1. Reads motion data (accelerometer + gyroscope) at 100 Hz.
2. Detects the moment of each shot.
3. Classifies the shot type with a small neural network **running on the device**.
4. Shows the shot on the screen and sends stats to a phone app over Bluetooth.

**Shot classes (v1, 7 classes):** `FOREHAND`, `BACKHAND`, `VOLLEY_FH` (forehand volley), `VOLLEY_BH` (backhand volley), `SMASH`, `LOB`, `BANDEJA` (= bandeja **and** víbora combined: the controlled sliced overhead, the most common padel shot).
Later candidates (after v1 works): split `BANDEJA` into bandeja vs víbora, `RULO` (topspin smash), `BAJADA` (attacking shot after the ball comes off the back glass), other wall shots. The v1 set of 7 is final for now. Expected hardest pairs: bandeja vs smash, volley vs backhand. Volleys are expected to be the hardest class (known from wrist-sensor research) — document this honestly.

## 3. Roles and working rules

| Who | Does what |
|---|---|
| **Owner** | Plays, records data, labels shots, runs tests, reports results back. |
| **Claude (chat)** | The brain: plans each step, explains concepts, reviews results, decides next step, updates this brief. |
| **Claude Code** | The coder: writes and runs firmware, Python scripts, the app; keeps the repo clean; reports what it did. |

Rules:
- **One step at a time.** Finish a step, report how it went (what worked, what failed, numbers), then plan the next one.
- Claude Code should **not jump ahead** to later phases unless asked.
- Every step ends with something **testable** and a short note in `docs/log.md`.
- Prefer simple, readable code with comments; the owner is learning embedded + ML from zero.
- **Commits: no AI attribution.** Do not add `Co-Authored-By: Claude` (or any other AI credit line) to commit messages or PR descriptions in this repo — it is a personal portfolio repo.
- **Push after every step.** The repo is linked to GitHub (`origin` = https://github.com/karimnabil27/padel-shot-tracker, branch `main`). After each step's commit, run `git push`. Never commit or push raw session CSVs or videos (they are git-ignored).

## 4. Hardware

| Item | Why | Where | Approx. price |
|---|---|---|---|
| **M5StickS3** (M5Stack, model **K150**) | Main device: ESP32-S3, 8 MB flash, 8 MB PSRAM, BMI270 IMU (±16 g, ±2000 °/s), 250 mAh battery, 1.14" LCD, Grove port, Bluetooth LE + Wi-Fi. Size 48 × 24 × 15 mm, 20 g, magnetic back. | Reichelt (in stock, 1–2 days): https://www.reichelt.com/de/en/shop/product/sticks3_esp32-s3_iot_development_kit-441238 · Amazon.de: https://www.amazon.de/dp/B0GT7N11B4 · OpenELAB (pre-order): https://openelab.io/products/m5sticks3-esp32s3-mini-iot-dev-kit | €25–29 |
| **Adafruit LSM6DSO32** (STEMMA QT, product 4692) | Backup sensor: accelerometer up to **±32 g** (gyro still ±2000 °/s). Only used if the week-1 test shows clipping. | Electrokit: https://electrokit.com/en/rorelsegivare-6dof-lsm6dso32 | ~€12 |
| **Qwiic/STEMMA QT ↔ Grove cable** (100 mm) | Connects the LSM6DSO32 to the StickS3 Grove port, no soldering. | Berrybase: https://www.berrybase.de/en/sparkfun-qwiic-grove-adapter-cable-100mm | ~€2 |
| USB-C **data** cable | Programming + charging (not included with the StickS3). | — | — |
| Velcro straps (15–20 mm) ×2, wrist sweatband | Mounting. | — | — |
| **M5Stack Stick Watch Accessory Kit (A173)** | Official nylon watch strap + watch mount for the M5Stick series (ordered Dec 2026). | OpenELAB / TinyTronics | ~€4–6 |
| 3M VHB tape (19 mm), old plastic card | Backup mounting plate if the A173 clip doesn't fit the StickS3 (see §5). | — | — |
| Phone tripod with clamp | Filming sessions for labeling. | — | — |

Notes:
- The older **M5StickC Plus2** (and its watch kit) is **discontinued**; StickS3 is its official successor.
- The LSM6DSO32 board is about 25 × 18 mm.
- **⚠ LSM6DSO32 wiring: do NOT plug the Qwiic-Grove cable straight into the StickS3.** (Checked 28 Dec 2026.)
  - Adafruit's schematic: SDA and SCL on the connector are pulled up to **VIN** (called VCC there) with 10 kΩ each, **not to 3.3 V**. Only the sensor side of the level shifter is at 3.3 V.
  - The StickS3 Grove port supplies **5 V** on the red wire, and M5Unified switches it on by default. SDA/SCL (G9/G10) go straight to the ESP32-S3 with no level shifter, and its pins are made for 3.3 V (maximum VDD + 0.3 V ≈ 3.6 V).
  - So a direct connection pulls the ESP32 pins up toward 5 V. The 10 kΩ keeps the current small, so it may seem to work, but it is outside the chip's limits.
  - **Safe: power VIN from 3.3 V**, then the pull-ups are at 3.3 V too. The StickS3 has 3.3 V on the top Hat2 connector, the pin labelled **`3V3_L2`**. ⚠ **Go by the label, never by a pin number:** M5Stack's tables have been read both as pin 7 and as pin 13 for it, and its two neighbours are `BAT` and `5V_IN`. Find it with a multimeter before connecting anything. The Grove red wire must stay disconnected and insulated. Adafruit allows 3–5 V on VIN.
  - Alternative: keep 5 V and add an I2C level shifter between the StickS3 and the sensor.
  - Setting the Grove 5 V off in software is not a fix: the sensor then has no power, and the 5 V comes back on with a default `M5.begin()`.
  - Before connecting: with nothing powered, measure VIN to SDA and VIN to SCL on the real board (about 10 kΩ expected), and with only the StickS3 on, confirm 3.3 V on the Hat2 pin labelled `3V3_L2`. Adafruit publishes one schematic for all boards in this guide and none specific to product 4692.
  - Sources: Adafruit guide "LSM6DSOX, ISM330DHC, & LSM6DSO32", `github.com/adafruit/Adafruit-LSM6DSOX-PCB`, M5Stack StickS3 schematic V0.6, ESP32-S3-PICO-1 datasheet table 3-4.

## 5. Mounting (decided)

- **Primary:** M5Stack Stick Watch Accessory Kit (A173). Check the fit on arrival: the StickS3 is 15 mm thick (older sticks 13.5 mm), so the clip may be tight. For padel, always add a narrow **safety velcro strap** over the device and wear it over a sweatband.
- **Backup (if the A173 clip doesn't fit):** the plastic-plate method below.
- **Do not** super-glue the device.
- Cut a **64 × 32 mm plate** from an old plastic card. Two slits (strap width + 2 mm long, 3 mm wide, 4 mm from each short edge).
- Clean with isopropyl alcohol; stick the StickS3 to the plate with **40 × 19 mm of 3M VHB tape**; leave USB-C, Grove port and buttons free. Cure 24 h (full strength ~72 h).
- Thread the strap through the slits, wear over a sweatband, add a narrow **safety velcro strap** over the device.
- **Fixed orientation forever** (e.g. USB-C toward the elbow, on the back of the hitting wrist). Changing orientation changes the data.
- Removal: dental floss under the device, clean residue with alcohol.

## 6. Owner's laptop (Windows)

- Arduino IDE, VS Code, Git installed.
- Python **3.14.6** managed by **uv** (`~/.local/bin`). Only `python3.14` is on PATH; run `uv python install 3.14 --default` to get `python`.
- Use **uv projects** for Python work (`uv init`, `uv add numpy pandas matplotlib torch ...`).
- Firmware: Arduino IDE or PlatformIO with the **M5Unified** + **M5GFX** libraries (official StickS3 docs).

## 7. Technical specification (v1)

### Data format
- Sample rate: **record at 200 Hz** (decided 28 Dec 2026; the step 3 tests used 100 Hz), 6 channels: `ax, ay, az` (g), `gx, gy, gz` (°/s), stored as int16. Every 200 Hz sensor sample is read once (BMI270 FIFO), with nothing skipped. The first model uses data reduced to 100 Hz (low-pass filter first, then keep every 2nd sample); 200 Hz vs 100 Hz is compared in step 7.
- Session file: `data/raw/session_XX.csv` with columns
  `t_ms, ax, ay, az, gx, gy, gz, imu` (`imu` = `bmi270` or `lsm6dso32`).
- Data rate at 200 Hz: 12 bytes per sample = 2.4 KB/s ≈ **8.6 MB per hour**. About 6 MB of free flash holds ~42 min uncompressed; a 90-min match needs 13 MB, so matches need lossless compression (difference + Rice coding took 100 Hz test recordings from 12 to about 3–7 bytes per sample).
- Each session starts with a **sync tap**: 3 sharp taps on the device in front of the camera (visible on video and as 3 spikes) to align video and sensor time.
- Filming: phone behind the owner, high (2–2.5 m) in a back corner of their half, whole half-court + net in frame, 1080p 60 fps, Do Not Disturb on.
- Labels: `data/labels/session_XX_labels.csv` with columns
  `shot_time_ms, shot_type, notes` (time relative to the sync tap).
- **Labelling tool (to build in step 5):** uses the sensor peaks to jump straight to each detected shot in the video; the owner presses one key per shot (F forehand, B backhand, V forehand volley, X backhand volley, S smash, L lob, D bandeja/víbora). U = unclear (mishit, hidden on video, not a real shot): kept in the file but excluded from training. Every detected shot gets exactly one key; a shot outside the 7 classes (e.g. rulo, bajada) gets the closest class (rulo → S, bajada → F or B) plus a note in the `notes` column. Rule: label more detail than the model needs; classes can always be merged later, but never split without relabelling. After the first model exists, the tool pre-fills its guess and the owner only confirms or corrects (model-assisted labelling); later, only low-confidence shots need checking.
- Sweatband can go **over** the device for data-collection sessions (no screen needed); for the clipping test the screen and button A must stay reachable.
- **Data collection plan:** (1) start with 1–2 **drill sessions** (50–100 of each shot in blocks, varied positions/speeds; label a whole block at once, mark mishits U) to get a first model fast; (2) then mostly **real matches**, which must make up most of the dataset; (3) always report accuracy on an **unseen match**, never on drills. Compare drill vs match accuracy in the results (domain shift).
- **Multiple players:** after the first model works, record 1–2 friends (with their consent; use 'Player 2' etc. in the public repo). Same wrist position and orientation. Note handedness (left-handers = mirrored motion). Honest generalisation test: train on owner + player A, test on player B.
- Keep a `data/sessions.md` with date, court, partner, duration, notes.

### Shot detection
- Compute acceleration magnitude; detect peaks above a threshold (tune on real data).
- Cut a **1.0 s window**: 0.5 s before + 0.5 s after the peak → **100 × 6** input per example at 100 Hz (200 × 6 at 200 Hz).

### Model
- Baseline first: simple features + Random Forest / logistic regression (to have a reference number).
- Main model: small **1D CNN** in PyTorch (Conv → Conv → Dense → 7 softmax outputs).
- Split **by session** (not by shot): ~70% train / 15% validation / 15% test.
- Report: accuracy, per-class precision/recall, **confusion matrix**.
- Target: **~85%+ accuracy on a session the model has never seen** (similar wrist-sensor research reports ~88–91%).

### On-device
- Quantize to **int8** (TFLite Micro or ESP-DL), target model size **< 100 KB**, prediction **< 50 ms** after impact, sensor keeps sampling at 100 Hz.
- Show the predicted shot on the LCD.

### Phone app
- BLE link; per-match summary: shot counts per type, per set; smash power trend across sets.
- Flutter (one codebase Android + iPhone) or a simple web app.

## 8. Roadmap (step by step)

| # | Step | When | Done when |
|---|---|---|---|
| 1 | Order hardware | now | Everything ordered, delivery before 22 Jan |
| 2 | Laptop setup | while waiting | Arduino/PlatformIO + M5Unified compile a blank sketch; uv Python project created |
| 3 | First contact + clipping test | week 1 | Live plot of 6 values; 10 full-power smashes checked for flat tops at ±16 g → decide if LSM6DSO32 is needed |
| 4 | Data logger + battery test | weeks 3–4 | A full session saved to CSV; battery lasts a 90-min match (else: screen off / log locally / extra battery) |
| 5 | Collect + label data | month 2 | 100+ examples per shot type from several sessions, labeled via video |
| 6 | Shot detection | month 3 | Windows cut automatically, checked against labels |
| 7 | Train model on laptop | month 3 | Baseline + 1D CNN trained, results logged |
| 8 | Test on unseen session | month 3 | Confusion matrix; weak classes identified; more data collected if needed |
| 9 | On-device AI | months 4–5 | int8 model runs live on the StickS3 |
| 10 | Phone app | months 5–6 | Match summary on the phone via BLE |
| 11 | Final tests | month 6 | Checklist in §9 passed |
| 12 | Portfolio | month 6 | README, demo video, results write-up |

Expected effort: **8–10 h per week**.

## 9. Final test checklist

- [ ] Accuracy on a brand-new session ≥ 85% (report per class)
- [ ] No clipping on hard smashes (peaks below sensor limit)
- [ ] Battery lasts a full match (≥ 90 min)
- [ ] Prediction speed < 50 ms
- [ ] Tested on a second player
- [ ] Known limits written down (e.g. volleys vs backhands)

## 10. Suggested repo structure

```
padel-shot-tracker/
├── CLAUDE.md            # this file
├── firmware/            # StickS3 code (Arduino/PlatformIO)
├── data/
│   ├── raw/             # session CSVs (not huge; consider git-lfs or .gitignore)
│   ├── labels/
│   └── sessions.md
├── ml/                  # uv project: loading, detection, training, evaluation
├── app/                 # phone app
└── docs/
    ├── log.md           # short note after every step
    └── results.md
```

## 11. Open risks

- **Clipping:** BMI270 tops out at ±16 g; hard smashes may exceed it → LSM6DSO32 backup (accelerometer only; gyro still ±2000 °/s).
- **Battery:** 250 mAh may not last a full match with streaming.
- **Similar shots** (volley/backhand, bandeja/víbora vs smash) are hard to separate from the wrist.
- **Generalisation:** model must work on new sessions and ideally other players → collect varied data.
- **Mount slipping** corrupts data → VHB plate + safety strap + sweatband, fixed orientation.

## 12. Status

- **Step 1 done (21 Dec 2026):** M5StickS3 ordered from Amazon, arriving ~29 Dec. Still to buy locally: 1 narrow velcro strap (15–20 mm) and a wrist sweatband. VHB tape, alcohol and plastic card only needed if the A173 clip doesn't fit. Programming cable: the owner's PS5 controller cable (USB-A to USB-C, carries data).
- **LSM6DSO32 + Qwiic-Grove cable ordered (24 Dec 2026)** from Electrokit (Sweden), needed before 22 Jan. Reason: a tightly strapped full-power smash without a ball clipped at ±16 g (seen by the owner, not recorded). **Do not plug it straight into the Grove port when it arrives:** the 5 V check is done and SDA/SCL are pulled up to VIN, so it must be powered from 3.3 V (see the warning in §4). How to wire that for the wrist is still to be decided. No driver yet.
- **Step 2 done (21 Dec 2026):** python works, repo + folders created, arduino-cli + M5Stack core 3.3.10 + M5Unified 0.3.1 installed, FQBN `m5stack:esp32:m5stack_sticks3`, `firmware/hello_sticks3` compiles, `ml/` uv project ready. Details in `docs/log.md`.
- **Watch strap ordered (22 Dec 2026):** M5Stack Stick Watch Accessory Kit (A173). Test the fit with the StickS3 when both have arrived.
- **Step 3 prep done (21 Dec 2026):** `firmware/imu_stream` (±16 g / ±2000 °/s set via BMI270 registers — M5Unified can't; 100 Hz hardware timer; peak |a| on screen, button A resets) compiles; `ml/tools/live_plot.py` (live plot, CLIP flag, save with `s`) tested on demo data; checklist in `docs/step3_clipping_test.md`.
- **StickS3 arrived; step 3 sections A + B run (24 Dec 2026):** `imu_stream` uploaded (COM4). Measured: ±16 g / ±2000 °/s confirmed, 1.014 g at rest, 10.000 ms mean sample spacing, live plotter connected. The missed samples while nothing read the USB port are fixed (28 Dec 2026).
- **Unplugged recording works (28 Dec 2026):** button A starts/stops a recording at 100 Hz in PSRAM (max 5 min, lost on power-off); `ml/tools/get_recording.py` downloads it in checked blocks, saves the CSV and marks flat tops. Table test on battery passed: 71.2 s, 7121 samples, 0 late, no gaps, no restart when plugging in. Max gyro is tracked too (warning from 1950 dps).
- **Clipping test recorded (28 Dec 2026):** 12 full-power smashes, max axis 15.57 g, max gyro 1744 dps, no flat tops. One smash on 24 Dec did clip (`CLIP?` on screen, confirmed by the owner). So the hardest smashes are right at the ±16 g limit. Details in `docs/log.md`.
- **Step 3 closed (28 Dec 2026).** Planner checked the raw files: 0 late, no gaps, max axis 15.57 g, no flat tops. All swings were without a ball.
- **Current step: step 4a, data logger + battery test at home** (no court needed):
  1. Read the BMI270 through its FIFO at 200 Hz, ±16 g / ±2000 °/s. The FIFO also covers the pauses while flash is being written.
  2. Log to flash, so a recording survives a power-off. Custom partition with as much data space as possible (no OTA). Save in blocks with a checksum, so a crash loses at most ~2 s.
  3. Screen off while recording (button A wakes it briefly); log battery voltage once a minute.
  4. Download tool: same CSV format, plus the measured sample rate, missing samples and clipped samples per axis.
  5. **Done when:** a 40-min recording on battery has 0 missing samples, survives a power-off and downloads with checksums OK; and a run from full charge until empty gives the battery life (target ≥ 90 min).
- **Next: step 4b, first ball session on court** (short: ~10 of each shot + 10 full smashes, 3 sync taps at the start and end, filmed). It answers the clipping question with ball contact.

## 13. Decision log

- Dec 2026: Specialization = AI/ML engineering with edge-AI angle.
- Dec 2026: Project = padel shot tracker; wristband instead of racket (racket mount could get damaged).
- Dec 2026: Board = M5StickS3 (Plus2 discontinued).
- Dec 2026: Mount = plastic plate + VHB tape + velcro; no super glue.
- 22 Dec 2026: Added `BANDEJA` (bandeja + víbora combined) as a 6th class, because it is the most played padel shot.
- 22 Dec 2026: Split `VOLLEY` into `VOLLEY_FH` and `VOLLEY_BH` (7 classes). If data is short, they can be merged back into one volley class.
- 22 Dec 2026: Mount changed to the official A173 watch strap kit + safety velcro strap; VHB plate kept as backup.
- Dec 2026: Workflow = Claude plans, Claude Code codes, one step at a time.
- 21 Dec 2026: Backup sensor (LSM6DSO32) postponed until the clipping test shows it is needed.
- Dec 2026: Filming angle = behind the owner, high (2–2.5 m) in a back corner of their half; 1080p 60 fps; 3 sharp taps on the device in view of the camera as sync at the start of each session.
- 21 Dec 2026: Toolchain = arduino-cli + M5Stack core + M5Unified; Python in `ml/` via uv.
- 21 Dec 2026: Raw session CSVs and videos are git-ignored (backed up separately); labels and code are tracked.
- 21 Dec 2026: BMI270 range set by writing its registers directly (M5Unified has no API and assumes ±8 g); accel values ×2 to correct the library's scaling. Sensor ODR 200 Hz, read at 100 Hz.
- 24 Dec 2026: Clipping decision uses `max axis` (largest single-axis value), not `PEAK |a|`, because each axis clips separately at 16 g.
- 24 Dec 2026: No swinging with the USB cable attached (unsafe). The clipping test runs on battery and is read from the device's screen.
- 24 Dec 2026: LSM6DSO32 (±32 g) ordered, because a smash clipped the BMI270 at ±16 g.
- 28 Dec 2026: Clipping test uses unplugged recordings in PSRAM, downloaded over USB afterwards.
- 28 Dec 2026: LSM6DSO32 must be powered from 3.3 V (Hat2 pin labelled `3V3_L2`), not from the 5 V Grove pin, because its SDA/SCL pull-ups go to VIN.
- 28 Dec 2026: **The built-in BMI270 is the v1 sensor; data collection does not wait for the LSM6DSO32.** All v1 data comes from one sensor. The LSM6DSO32 stays unconnected as a backup: a loose 3.3 V wire won't hold in play, and a reliable one means soldering.
- 28 Dec 2026: Rule for switching sensor, decided after step 4b and before the main data collection: only if more than 1 in 10 smashes has 3 or more samples in a row at the limit on one axis. One or two clipped samples are accepted and counted.
- 28 Dec 2026: Record at 200 Hz instead of 100 Hz. Keeping only every 2nd sample of the 100 Hz smashes lowered the biggest peak from 15.6 to 11.3 g, so peak heights depend on the sample rate. 200 Hz can be reduced later, but 100 Hz can't be increased.
