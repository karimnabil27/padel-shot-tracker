// imu_stream — Step 3 firmware: first contact + clipping test.
//
// What it does:
//   1. Sets the BMI270 to ±16 g (accelerometer) and ±2000 °/s (gyroscope).
//   2. Takes one sample every 10 ms (100 Hz), timed by a hardware timer.
//   3. Prints each sample over USB serial as a CSV line:
//        t_ms,ax,ay,az,gx,gy,gz      (ax..az in g, gx..gz in °/s)
//      Lines starting with '#' are status messages, not data.
//   4. Shows the biggest |a| (acceleration magnitude) seen so far on the
//      screen. Button A (the big front button) resets it.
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
uint32_t lateSamples = 0;     // times we fell behind (should stay 0)
uint32_t lastDrawMs = 0;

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

// Print the current settings as '#' status lines (also sent on request).
void printStatus() {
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
  Serial.println("t_ms,ax,ay,az,gx,gy,gz");
}

// Redraw the screen (called ~5 times per second, not every sample).
void drawScreen() {
  auto& d = M5.Display;
  d.startWrite();
  d.setTextDatum(top_left);

  // Line 1: range status
  d.setTextSize(1);
  d.setTextColor(rangeOk ? TFT_GREEN : TFT_RED, TFT_BLACK);
  d.drawString(rangeOk ? "+-16g / 2000dps OK   " : "RANGE NOT SET!       ", 4, 4);

  // Big number: peak |a|
  bool clipped = peakAxis >= CLIP_WARN_G;
  d.setTextColor(clipped ? TFT_RED : TFT_ORANGE, TFT_BLACK);
  d.setTextSize(1);
  d.drawString("PEAK |a| (g)", 4, 22);
  d.setTextSize(4);
  d.drawString(String(peakMag, 2) + "  ", 4, 36);

  // Small lines: current |a|, max axis, clip warning, late samples
  d.setTextSize(1);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.drawString("now |a|: " + String(currentMag, 2) + " g   ", 4, 76);
  d.drawString("max axis: " + String(peakAxis, 2) + " g   ", 4, 88);
  d.setTextColor(clipped ? TFT_RED : TFT_DARKGREY, TFT_BLACK);
  d.drawString(clipped ? "CLIP? axis near 16 g " : "no clipping          ", 4, 100);
  d.setTextColor(TFT_DARKGREY, TFT_BLACK);
  d.drawString("late: " + String(lateSamples) + "  [A]=reset", 4, 116);
  d.endWrite();
}

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);           // starts screen, buttons and the IMU (at ±8 g)
  Serial.begin(115200);

  M5.Display.setRotation(1);   // landscape, 240 x 135
  M5.Display.fillScreen(TFT_BLACK);

  rangeOk = M5.Imu.isEnabled() && configureBmi270();
  printStatus();
  drawScreen();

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
  if (ticks > 1) lateSamples += ticks - 1;  // we missed some 10 ms slots

  // ---- Take one sample ----
  M5.Imu.update();
  auto data = M5.Imu.getImuData();
  float ax = data.accel.x * ACCEL_FIX;
  float ay = data.accel.y * ACCEL_FIX;
  float az = data.accel.z * ACCEL_FIX;
  float gx = data.gyro.x, gy = data.gyro.y, gz = data.gyro.z;

  Serial.printf("%lu,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f\n", (unsigned long)millis(),
                ax, ay, az, gx, gy, gz);

  // ---- Peak tracking ----
  currentMag = sqrtf(ax * ax + ay * ay + az * az);
  if (currentMag > peakMag) peakMag = currentMag;
  float axisMax = fmaxf(fabsf(ax), fmaxf(fabsf(ay), fabsf(az)));
  if (axisMax > peakAxis) peakAxis = axisMax;

  // ---- Buttons ----
  M5.update();
  if (M5.BtnA.wasPressed()) {
    peakMag = 0;
    peakAxis = 0;
    Serial.println("# peak reset");
  }

  // ---- Commands from the laptop: send 'i' to reprint the status ----
  while (Serial.available()) {
    if (Serial.read() == 'i') printStatus();
  }

  // ---- Screen, about 5 times per second ----
  if (millis() - lastDrawMs >= 200) {
    lastDrawMs = millis();
    drawScreen();
  }
}
