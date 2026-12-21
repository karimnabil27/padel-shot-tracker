// hello_sticks3.ino
// Step 2 test sketch for the M5StickS3 (K150).
//  - Shows "Hello padel" on the screen.
//  - Reads the built-in IMU (BMI270) and prints 6 values to Serial at 100 Hz:
//      ax, ay, az  = acceleration in g        (1 g = gravity)
//      gx, gy, gz  = rotation speed in deg/s
//  - Output is CSV, one line per sample:  t_ms,ax,ay,az,gx,gy,gz
//    Open Tools > Serial Monitor (or Serial Plotter) at 115200 baud to see it.

#include <M5Unified.h>

const uint32_t SAMPLE_PERIOD_US = 10000;  // 10 000 µs = 10 ms -> 100 samples per second
uint32_t nextSampleUs = 0;                // when the next sample is due

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);          // starts screen, buttons, power chip and IMU
  Serial.begin(115200);   // USB serial link to the laptop

  // --- Screen ---
  M5.Display.setRotation(1);            // landscape
  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.setTextColor(TFT_ORANGE, TFT_BLACK);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextSize(2);
  M5.Display.drawString("Hello padel", M5.Display.width() / 2, M5.Display.height() / 2);

  // --- IMU check ---
  if (!M5.Imu.isEnabled()) {
    Serial.println("# ERROR: IMU not found");
  }

  Serial.println("t_ms,ax,ay,az,gx,gy,gz");  // CSV header
  nextSampleUs = micros();
}

void loop() {
  // Wait until the next 10 ms slot. Using a running target (instead of delay(10))
  // keeps the rate at 100 Hz even if printing takes a little time.
  if ((int32_t)(micros() - nextSampleUs) < 0) {
    return;
  }
  nextSampleUs += SAMPLE_PERIOD_US;

  M5.Imu.update();                       // fetch the newest reading from the sensor
  auto d = M5.Imu.getImuData();          // d.accel.* in g, d.gyro.* in deg/s

  Serial.printf("%lu,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f\n",
                (unsigned long)millis(),
                d.accel.x, d.accel.y, d.accel.z,
                d.gyro.x,  d.gyro.y,  d.gyro.z);
}
