// imu_stream — Step 3 firmware: live stream + unplugged recording.
//
// What it does:
//   1. Sets the BMI270 to ±16 g (accelerometer) and ±2000 °/s (gyroscope).
//   2. Takes one sample every 10 ms (100 Hz), timed by a hardware timer.
//   3. Live mode: prints each sample over USB serial as a CSV line:
//        t_ms,ax,ay,az,gx,gy,gz      (ax..az in g, gx..gz in °/s)
//      Lines starting with '#' are status messages, not data.
//   4. Recording mode (no cable needed): button A (blue, on the front) resets
//      the peaks and starts recording into memory. Press it again to stop.
//      Maximum 5 minutes. Then plug in USB and run ml/tools/get_recording.py.
//
// The recording lives in PSRAM (8 MB of extra memory). PSRAM forgets everything
// when the device powers off or restarts, so the screen shows a reminder until
// the laptop confirms that the recording was saved.
//
// Commands from the laptop (one letter each):
//   i = print status    d<number> = send 100 samples of the recording, starting
//   at that number (e.g. d300)    k = "I saved everything, thanks"
//   r = same as a short press on button A (for testing over USB)
//
// ---------------------------------------------------------------------------
// WHY WE TOUCH THE BMI270 REGISTERS DIRECTLY
// M5Unified has no function to choose the sensor range. Its BMI270 driver
// never writes the range register, so the chip keeps its power-on default of
// ±8 g, and the library converts raw numbers to g assuming ±8 g
// (1 g = 4096 counts). Hard padel smashes can go past 8 g, so we:
//   a) write the BMI270 range registers ourselves over I2C, then
//   b) multiply the library's accel values by 2, because at ±16 g one raw
//      count is worth twice as much (1 g = 2048 counts).
// The gyro is already ±2000 °/s by default and the library assumes that, so
// we only write it to be explicit — no correction needed.
// Sanity check after upload: lying still, |a| on screen must read ~1.00 g.
// If it shows ~0.50 g or ~2.00 g, the scaling is wrong.
// ---------------------------------------------------------------------------

#include <M5Unified.h>
#include <esp_rom_crc.h>   // checksum for the download

// ---- BMI270 registers (from the Bosch BMI270 datasheet) --------------------
const uint8_t BMI270_CHIP_ID   = 0x00;  // reads 0x24 on a BMI270
const uint8_t BMI270_ACC_CONF  = 0x40;  // accel data rate + filter
const uint8_t BMI270_ACC_RANGE = 0x41;  // accel range
const uint8_t BMI270_GYR_CONF  = 0x42;  // gyro data rate + filter
const uint8_t BMI270_GYR_RANGE = 0x43;  // gyro range

// Values we write:
//   ACC_RANGE 0x03 = ±16 g          (0x00=±2, 0x01=±4, 0x02=±8 default)
//   GYR_RANGE 0x00 = ±2000 °/s      (the default, written to be explicit)
//   ACC_CONF  0xA9 = performance filter, normal bandwidth, 200 Hz data rate
//   GYR_CONF  0xE9 = performance filter + low-noise, normal bandwidth, 200 Hz
// The sensor makes new data at 200 Hz but we read it at 100 Hz. That way
// every read gets a fresh sample (at exactly 100 Hz the sensor clock and the
// ESP32 clock drift apart, and we'd sometimes read the same sample twice).
const uint8_t ACC_RANGE_16G   = 0x03;
const uint8_t GYR_RANGE_2000  = 0x00;
const uint8_t ACC_CONF_200HZ  = 0xA9;
const uint8_t GYR_CONF_200HZ  = 0xE9;

// M5Unified assumes ±8 g; we run at ±16 g → multiply its accel values by 2.
const float ACCEL_FIX = 16.0f / 8.0f;

const float CLIP_WARN_G = 15.8f;   // sensor max is 16 g; "probably clipped" from here
const float GYRO_WARN_DPS = 1950.0f;  // gyro max is 2000 °/s; warn from here

// ---- 100 Hz timer ----------------------------------------------------------
// A hardware timer fires every 10 ms and only adds 1 to a counter (an
// interrupt must be tiny). loop() sees the counter and takes the sample.
// This keeps a steady rhythm even if loop() is busy drawing the screen,
// unlike delay(), which just waits and lets timing errors pile up.
hw_timer_t* sampleTimer = nullptr;
volatile uint32_t pendingTicks = 0;

void IRAM_ATTR onSampleTimer() {
  pendingTicks++;
}

// ---- State -----------------------------------------------------------------
uint8_t imuAddr = 0;          // I2C address the BMI270 answered on
bool rangeOk = false;         // true if the range registers read back right
float peakMag = 0;            // biggest |a| since last reset (g)
float peakAxis = 0;           // biggest single-axis |value| since reset (g)
float currentMag = 0;         // latest |a| (g)
float peakGyro = 0;           // biggest single-axis rotation since reset (°/s)
uint32_t lateSamples = 0;     // times we fell behind (should stay 0)
uint32_t lastDrawMs = 0;

// ---- Recording -------------------------------------------------------------
struct Sample {
  uint32_t t_ms;              // time since the recording started
  float ax, ay, az;           // g
  float gx, gy, gz;           // °/s
};                            // 28 bytes

const uint32_t REC_MAX_SECONDS = 300;                    // 5 minutes
const uint32_t REC_MAX_SAMPLES = REC_MAX_SECONDS * 100;  // 30 000 → 840 KB

enum RecState {
  REC_IDLE,        // nothing recorded yet
  REC_RUNNING,     // recording now
  REC_SAVED,       // finished, NOT downloaded yet → don't power off
  REC_DOWNLOADED   // the laptop confirmed it has the file
};
const char* REC_NAMES[] = {"IDLE", "RUNNING", "SAVED", "DOWNLOADED"};

Sample* recBuf = nullptr;     // the PSRAM buffer
RecState recState = REC_IDLE;
uint32_t recCount = 0;        // samples stored
uint32_t recStartMs = 0;
uint32_t recLate = 0;         // 10 ms slots missed during the recording
uint32_t recStale = 0;        // samples where the sensor had no new data
float recPeakAxis = 0;        // max axis of the finished recording
float recPeakGyro = 0;        // max gyro of the finished recording
bool downloadSent = false;    // the last block went out, waiting for 'k'
uint32_t lastBlockMs = 0;     // when we last sent a block of the recording
const uint32_t BLOCK_SAMPLES = 100;

// Find the BMI270 on the internal I2C bus (0x69, or 0x68 on some boards).
uint8_t findBmi270() {
  const uint8_t candidates[] = {0x69, 0x68};
  for (uint8_t addr : candidates) {
    if (M5.In_I2C.readRegister8(addr, BMI270_CHIP_ID, 400000) == 0x24) {
      return addr;
    }
  }
  return 0;
}

// Write the range + rate registers, then read them back to confirm.
bool configureBmi270() {
  imuAddr = findBmi270();
  if (imuAddr == 0) return false;

  M5.In_I2C.writeRegister8(imuAddr, BMI270_ACC_RANGE, ACC_RANGE_16G, 400000);
  M5.In_I2C.writeRegister8(imuAddr, BMI270_GYR_RANGE, GYR_RANGE_2000, 400000);
  M5.In_I2C.writeRegister8(imuAddr, BMI270_ACC_CONF, ACC_CONF_200HZ, 400000);
  M5.In_I2C.writeRegister8(imuAddr, BMI270_GYR_CONF, GYR_CONF_200HZ, 400000);
  delay(5);  // let the new settings take effect (setup only, not sampling)

  uint8_t accRange = M5.In_I2C.readRegister8(imuAddr, BMI270_ACC_RANGE, 400000);
  uint8_t gyrRange = M5.In_I2C.readRegister8(imuAddr, BMI270_GYR_RANGE, 400000);
  return (accRange & 0x03) == ACC_RANGE_16G && (gyrRange & 0x07) == GYR_RANGE_2000;
}

// Throw away timer ticks that piled up while we did something slow on purpose
// (full redraw, download), so they don't count as late samples.
void clearTicks() {
  noInterrupts();
  pendingTicks = 0;
  interrupts();
}

// Print the current settings as '#' status lines (also sent on request).
void printStatus() {
  // Wait up to 100 ms for the laptop, but never while recording.
  if (recState != REC_RUNNING) Serial.setTxTimeoutMs(100);
  Serial.printf("# imu_stream: BMI270 at 0x%02X\n", imuAddr);
  if (imuAddr) {
    Serial.printf("# ACC_RANGE=0x%02X ACC_CONF=0x%02X GYR_RANGE=0x%02X GYR_CONF=0x%02X\n",
                  M5.In_I2C.readRegister8(imuAddr, BMI270_ACC_RANGE, 400000),
                  M5.In_I2C.readRegister8(imuAddr, BMI270_ACC_CONF, 400000),
                  M5.In_I2C.readRegister8(imuAddr, BMI270_GYR_RANGE, 400000),
                  M5.In_I2C.readRegister8(imuAddr, BMI270_GYR_CONF, 400000));
  }
  Serial.printf("# range %s, late samples so far: %lu\n",
                rangeOk ? "OK (+-16 g, +-2000 dps)" : "NOT SET", (unsigned long)lateSamples);
  Serial.printf("# rec state=%s n=%lu late=%lu stale=%lu peak=%.2f gyro=%.0f uptime_s=%lu reset=%d\n",
                recBuf ? REC_NAMES[recState] : "NO_PSRAM", (unsigned long)recCount,
                (unsigned long)recLate, (unsigned long)recStale, recPeakAxis, recPeakGyro,
                (unsigned long)(millis() / 1000), (int)esp_reset_reason());
  Serial.println("t_ms,ax,ay,az,gx,gy,gz");
  Serial.setTxTimeoutMs(0);
}

// ---- Screens (240 x 135) ---------------------------------------------------
void line(const String& text, int y, int size, uint16_t color) {
  M5.Display.setTextDatum(top_left);
  M5.Display.setTextSize(size);
  M5.Display.setTextColor(color, TFT_BLACK);
  M5.Display.drawString(text, 4, y);
}

// Live numbers, redrawn ~5 times per second (not while recording).
void drawLive() {
  bool clipped = peakAxis >= CLIP_WARN_G;
  bool gyroHigh = peakGyro >= GYRO_WARN_DPS;
  M5.Display.startWrite();
  line(rangeOk ? "+-16g / 2000dps OK   " : "RANGE NOT SET!       ", 4, 1, rangeOk ? TFT_GREEN : TFT_RED);
  line("PEAK |a| (g)", 22, 1, TFT_ORANGE);
  line(String(peakMag, 2) + "  ", 36, 4, clipped ? TFT_RED : TFT_ORANGE);
  line("now |a|: " + String(currentMag, 2) + " g   ", 74, 1, TFT_WHITE);
  line("max axis: " + String(peakAxis, 2) + " g" + (clipped ? "  CLIP? near 16 g" : "                 "),
       86, 1, clipped ? TFT_RED : TFT_WHITE);
  line("max gyro: " + String(peakGyro, 0) + " dps" + (gyroHigh ? "  CLIP? near 2000" : "                 "),
       98, 1, gyroHigh ? TFT_RED : TFT_WHITE);
  line("late: " + String(lateSamples) + "  " + (recBuf ? "[A] = record" : "NO PSRAM"), 116, 1, TFT_DARKGREY);
  M5.Display.endWrite();
}

// While recording we only redraw two short lines, once per second. Drawing is
// slow, and a slow redraw would make samples late.
void drawRecording() {
  M5.Display.startWrite();
  line(String((millis() - recStartMs) / 1000) + " s ", 46, 4, TFT_WHITE);
  line("max axis: " + String(peakAxis, 2) + " g   late: " + String(recLate) + "  ", 92, 1, TFT_WHITE);
  M5.Display.endWrite();
}

// Clear the screen and draw everything for the current state.
void drawFullScreen() {
  M5.Display.fillScreen(TFT_BLACK);
  String summary = String(recCount / 100.0f, 1) + " s, " + String(recCount) + " samples, late " + String(recLate);
  String peak = "max axis: " + String(recPeakAxis, 2) + " g" + (recPeakAxis >= CLIP_WARN_G ? "  CLIP? near 16 g" : "");
  String gyro = "max gyro: " + String(recPeakGyro, 0) + " dps" + (recPeakGyro >= GYRO_WARN_DPS ? "  CLIP? near 2000" : "");
  switch (recState) {
    case REC_IDLE:
      drawLive();
      break;
    case REC_RUNNING:
      line("REC", 6, 4, TFT_RED);
      drawRecording();
      line("[A] = stop   (max 5 min)", 116, 1, TFT_DARKGREY);
      break;
    case REC_SAVED:
      line("NOT DOWNLOADED", 4, 2, TFT_ORANGE);
      line("Don't power off!", 26, 2, TFT_ORANGE);
      line(summary, 54, 1, TFT_WHITE);
      line(peak, 68, 1, recPeakAxis >= CLIP_WARN_G ? TFT_RED : TFT_WHITE);
      line(gyro, 82, 1, recPeakGyro >= GYRO_WARN_DPS ? TFT_RED : TFT_WHITE);
      line("Plug in USB, run get_recording.py", 98, 1, TFT_WHITE);
      line("Hold [A] 2 s = delete, record again", 116, 1, TFT_DARKGREY);
      break;
    case REC_DOWNLOADED:
      line("DOWNLOADED", 4, 2, TFT_GREEN);
      line("OK to power off", 30, 1, TFT_GREEN);
      line(summary, 54, 1, TFT_WHITE);
      line(peak, 68, 1, recPeakAxis >= CLIP_WARN_G ? TFT_RED : TFT_WHITE);
      line(gyro, 82, 1, recPeakGyro >= GYRO_WARN_DPS ? TFT_RED : TFT_WHITE);
      line("[A] = record again", 116, 1, TFT_DARKGREY);
      break;
  }
}

// ---- Recording control -----------------------------------------------------
void startRecording() {
  if (!recBuf) return;
  peakMag = 0;
  peakAxis = 0;
  peakGyro = 0;
  recCount = 0;
  recLate = 0;
  recStale = 0;
  recPeakAxis = 0;
  recPeakGyro = 0;
  downloadSent = false;
  recState = REC_RUNNING;
  recStartMs = millis();
  drawFullScreen();          // slow, so do it before the first sample
  recStartMs = millis();
  clearTicks();
}

void stopRecording() {
  recPeakAxis = peakAxis;
  recPeakGyro = peakGyro;
  recState = REC_SAVED;
  drawFullScreen();
  clearTicks();
}

// A short press on button A (or the 'r' command).
void shortPress() {
  if (recState == REC_RUNNING) stopRecording();
  else if (recState != REC_SAVED) startRecording();
  // REC_SAVED: ignored, so a bump can't erase a recording. Hold 2 s instead.
}

// ---- Download --------------------------------------------------------------
// Send bytes, waiting for the laptop when the USB buffer is full.
bool sendAll(const char* data, size_t len) {
  uint32_t lastProgress = millis();
  while (len > 0) {
    size_t sent = Serial.write((const uint8_t*)data, len);
    if (sent > 0) lastProgress = millis();
    else if (millis() - lastProgress > 3000) return false;   // laptop is gone
    data += sent;
    len -= sent;
  }
  return true;
}

// Sends one block of up to 100 samples:
//   # REC_BLOCK start=300
//   ...CSV lines...
//   # REC_END start=300 n=100 crc=1a2b3c4d
// The CRC is a checksum over the block's CSV lines. The laptop calculates it
// too: if even one byte got lost on the way, the two numbers don't match and
// the laptop simply asks for that block again. (Sending everything in one go
// lost a few lines now and then.)
void sendBlock(uint32_t start) {
  if ((recState != REC_SAVED && recState != REC_DOWNLOADED) || start >= recCount) {
    Serial.println("# REC_NONE");
    return;
  }
  Serial.setTxTimeoutMs(100);
  uint32_t stop = min(start + BLOCK_SAMPLES, recCount);
  char text[96];                               // one line is at most ~70 characters
  int len = snprintf(text, sizeof(text), "# REC_BLOCK start=%lu\n", (unsigned long)start);
  bool ok = sendAll(text, len);
  uint32_t crc = 0;
  for (uint32_t i = start; ok && i < stop; i++) {
    const Sample& r = recBuf[i];
    len = snprintf(text, sizeof(text), "%lu,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f\n",
                   (unsigned long)r.t_ms, r.ax, r.ay, r.az, r.gx, r.gy, r.gz);
    crc = esp_rom_crc32_le(crc, (const uint8_t*)text, len);
    ok = sendAll(text, len);
  }
  if (ok) {
    len = snprintf(text, sizeof(text), "# REC_END start=%lu n=%lu crc=%08lx\n",
                   (unsigned long)start, (unsigned long)(stop - start), (unsigned long)crc);
    ok = sendAll(text, len);
  }
  if (ok && stop == recCount) downloadSent = true;
  Serial.setTxTimeoutMs(0);
  lastBlockMs = millis();
  clearTicks();
}

void handleCommand(int c) {
  if (c == 'i') printStatus();
  if (c == 'r') shortPress();
  if (c == 'd') sendBlock(Serial.parseInt());
  if (c == 'k' && downloadSent && recState == REC_SAVED) {
    recState = REC_DOWNLOADED;               // only now is it safe to power off
    Serial.println("# REC_CONFIRMED");
    drawFullScreen();
    clearTicks();
  }
}

void setup() {
  Serial.setTxBufferSize(2048);  // must come before M5.begin(), which starts Serial
  auto cfg = M5.config();
  M5.begin(cfg);           // starts screen, buttons and the IMU (at ±8 g)
  Serial.begin(115200);
  // Never wait for the laptop: if nobody reads the USB port, drop the line.
  // (Waiting is what caused the missed samples on 24 Dec 2026.)
  Serial.setTxTimeoutMs(0);

  M5.Display.setRotation(1);   // landscape, 240 x 135
  M5.BtnA.setHoldThresh(2000); // a "hold" is 2 seconds

  recBuf = (Sample*)ps_malloc(REC_MAX_SAMPLES * sizeof(Sample));
  rangeOk = M5.Imu.isEnabled() && configureBmi270();
  printStatus();
  drawFullScreen();

  // Start the 100 Hz timer: 1 MHz tick, alarm every 10 000 ticks = 10 ms.
  sampleTimer = timerBegin(1000000);
  timerAttachInterrupt(sampleTimer, &onSampleTimer);
  timerAlarm(sampleTimer, 10000, true, 0);
}

void loop() {
  // Take the timer ticks out of the counter safely (interrupts paused briefly).
  noInterrupts();
  uint32_t ticks = pendingTicks;
  pendingTicks = 0;
  interrupts();

  if (ticks == 0) return;          // not time for a sample yet
  if (ticks > 1) {                 // we missed some 10 ms slots
    lateSamples += ticks - 1;
    if (recState == REC_RUNNING) recLate += ticks - 1;
  }

  // ---- Take one sample ----
  uint32_t now = millis();
  bool fresh = M5.Imu.update() & m5::IMU_Class::sensor_mask_accel;
  auto data = M5.Imu.getImuData();
  float ax = data.accel.x * ACCEL_FIX;
  float ay = data.accel.y * ACCEL_FIX;
  float az = data.accel.z * ACCEL_FIX;
  float gx = data.gyro.x, gy = data.gyro.y, gz = data.gyro.z;

  // ---- Peak tracking ----
  currentMag = sqrtf(ax * ax + ay * ay + az * az);
  if (currentMag > peakMag) peakMag = currentMag;
  float axisMax = fmaxf(fabsf(ax), fmaxf(fabsf(ay), fabsf(az)));
  if (axisMax > peakAxis) peakAxis = axisMax;
  float gyroMax = fmaxf(fabsf(gx), fmaxf(fabsf(gy), fabsf(gz)));
  if (gyroMax > peakGyro) peakGyro = gyroMax;

  // ---- Store it (recording) or stream it (live) ----
  if (recState == REC_RUNNING) {
    recBuf[recCount++] = {now - recStartMs, ax, ay, az, gx, gy, gz};
    if (!fresh) recStale++;
    if (recCount >= REC_MAX_SAMPLES) stopRecording();   // 5 minutes: full
  } else if (lastBlockMs == 0 || now - lastBlockMs > 1000) {  // quiet during a download
    Serial.printf("%lu,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f\n", (unsigned long)now,
                  ax, ay, az, gx, gy, gz);
  }

  // ---- Button A ----
  M5.update();
  // The 2 s "delete" hold only counts if the press began on the "NOT DOWNLOADED"
  // screen. Otherwise, pressing too long to STOP would delete what we recorded.
  static bool holdMayDelete = false;
  if (M5.BtnA.wasPressed()) {
    holdMayDelete = (recState == REC_SAVED);
    shortPress();
  } else if (M5.BtnA.wasHold() && holdMayDelete && recState == REC_SAVED) {
    startRecording();
  }

  // ---- Commands from the laptop ----
  while (Serial.available()) handleCommand(Serial.read());

  // ---- Screen ----
  if (recState == REC_RUNNING) {
    if (millis() - lastDrawMs >= 1000) {
      lastDrawMs = millis();
      drawRecording();
    }
  } else if (recState == REC_IDLE && millis() - lastDrawMs >= 200) {
    lastDrawMs = millis();
    drawLive();
  }
}
