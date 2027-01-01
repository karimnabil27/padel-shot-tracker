// logger — Step 4a firmware: records motion at 200 Hz into flash.
//
// The difference to imu_stream: flash memory keeps its contents without power,
// so a recording survives a power-off, and ~51 minutes fit instead of 5.
//
// How to use it:
//   Button A, short press ....... start recording (the screen turns off after 5 s)
//   While recording:
//     short press ............... wake the screen for 5 s
//     press once, then hold 2 s . stop
//   Then plug in USB and run ml/tools/get_log.py.
//   A recording that was not downloaded yet can't be overwritten by a short
//   press. Hold button A for 5 s to delete it and start a new one.
//
// How the data gets from the sensor to flash:
//   BMI270 -> its own FIFO (a 2 KB waiting line inside the sensor, ~0.78 s)
//          -> one 4 KB block in RAM -> flash, about every 1.7 s
// Writing flash pauses the program for a moment (~50 ms). The sensor keeps
// putting samples in its FIFO meanwhile, so nothing gets lost.
//
// Commands from the laptop:
//   i            print status            b<number>  send that block of the recording
//   v            send the battery log    k          "I saved everything, thanks"
//   r            start / stop            e          start the battery test (see below)
//   x<ms>        test only: don't read the sensor for this long, to cause missing samples
//
// Battery test: the same work as a recording, but when flash is full it goes on
// and overwrites the oldest blocks. So it can run until the battery is empty.

#include <M5Unified.h>
#include <Preferences.h>
#include <esp_partition.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>

// ---- BMI270 registers (Bosch datasheet) ------------------------------------
const uint8_t REG_CHIP_ID     = 0x00;  // reads 0x24
const uint8_t REG_SENSORTIME  = 0x18;  // 3 bytes: the sensor's own clock
const uint8_t REG_FIFO_DATA   = 0x26;
const uint8_t REG_ACC_CONF    = 0x40;  // followed by ACC_RANGE, GYR_CONF, GYR_RANGE
const uint8_t REG_FIFO_DOWNS  = 0x45;
const uint8_t REG_FIFO_CONFIG = 0x48;  // 2 bytes
const uint8_t REG_CMD         = 0x7E;
const uint8_t CMD_FIFO_FLUSH  = 0xB0;
const uint32_t I2C_HZ = 400000;

// ACC_CONF, ACC_RANGE, GYR_CONF, GYR_RANGE: 200 Hz, ±16 g, 200 Hz, ±2000 °/s
const uint8_t IMU_SETTINGS[4] = {0xA9, 0x03, 0xE9, 0x00};

// ---- One block of flash = 4096 bytes ---------------------------------------
struct Raw { int16_t gx, gy, gz, ax, ay, az; };   // exactly as the sensor sends it

const uint32_t SECTOR = 4096;              // flash can only be erased in 4 KB pieces
const uint16_t SAMPLES_PER_BLOCK = 338;    // 338 x 12 bytes + 40 bytes header = 4096
const uint32_t MAGIC = 0x314C4450;         // "PDL1": marks a block as ours
const uint16_t FLAG_BATTERY_TEST = 1, FLAG_USB = 2;

struct Block {
  uint32_t magic;
  uint32_t recId;      // which recording (1, 2, 3...)
  uint32_t seq;        // block number inside the recording (0, 1, 2...)
  uint32_t first;      // number of the block's first sample. Missing ones count too.
  uint32_t readIdx;    // samples so far, at the last sensor read...
  uint32_t ticks;      // ...the sensor's clock at that moment (39.0625 µs per tick)...
  uint32_t t10us;      // ...and the ESP32's clock (10 µs steps since the start)
  uint16_t n;          // samples in this block
  uint16_t lost;       // samples missing just before this block
  uint16_t battMv;     // latest battery voltage
  uint16_t flags;
  uint32_t crc;        // checksum over everything else in the block
  Raw s[SAMPLES_PER_BLOCK];
};
static_assert(sizeof(Block) == SECTOR, "a block must be exactly one flash sector");

// One battery reading per minute, in its own small partition (512 fit = 8.5 h).
struct BattEntry { uint32_t recId, seconds; uint16_t mv, flags; uint32_t crc; };
const uint32_t BATT_MAX = 2 * SECTOR / sizeof(BattEntry);

// ---- State -----------------------------------------------------------------
enum State { IDLE, RUNNING, SAVED, DOWNLOADED };
const char* STATE_NAMES[] = {"IDLE", "RUNNING", "SAVED", "DOWNLOADED"};
State state = IDLE;

const esp_partition_t* logPart = nullptr;
const esp_partition_t* battPart = nullptr;
Preferences prefs;             // small settings store, also in flash
uint32_t nSectors = 0;
Block block;                   // the block being filled
Block tmp;                     // for reading blocks back
uint8_t fifo[2300];

uint8_t imuAddr = 0;
bool imuOk = false;
bool batteryTest = false;
uint32_t recId = 0;            // the newest recording
uint32_t firstSeq = 0, nextSeq = 0;   // its blocks in flash: firstSeq .. nextSeq-1
uint32_t sampleIdx = 0;        // samples since the start, missing ones included
uint32_t totalLost = 0;
uint32_t errors = 0;           // failed sensor reads or flash writes (should stay 0)
uint32_t maxWriteMs = 0;       // slowest flash write
uint32_t maxFifo = 0;          // fullest the FIFO ever was (bytes, max 2048)
int64_t startUs = 0;
uint32_t ticks = 0, lastSensorTime = 0;
uint32_t stallUntil = 0;       // for the 'x' test command
uint32_t battCount = 0, nextBattS = 0;
uint16_t battMv = 0;
bool screenOn = true;
uint32_t screenOffAt = 0;

uint32_t elapsedS() { return (esp_timer_get_time() - startUs) / 1000000; }
bool usbPower() { return M5.Power.getVBUSVoltage() > 4000; }
uint32_t samplesSaved() { return state == IDLE ? 0 : sampleIdx; }

uint32_t blockCrc(const Block& b) {
  uint32_t crc = esp_rom_crc32_le(0, (const uint8_t*)&b, offsetof(Block, crc));
  return esp_rom_crc32_le(crc, (const uint8_t*)b.s, sizeof(b.s));
}
uint32_t battCrc(const BattEntry& e) {
  return esp_rom_crc32_le(0, (const uint8_t*)&e, offsetof(BattEntry, crc));
}

// ---- Sensor ----------------------------------------------------------------
bool setupImu() {
  for (uint8_t addr : {0x68, 0x69}) {
    if (M5.In_I2C.readRegister8(addr, REG_CHIP_ID, I2C_HZ) == 0x24) imuAddr = addr;
  }
  if (!imuAddr) return false;
  for (int i = 0; i < 4; i++) M5.In_I2C.writeRegister8(imuAddr, REG_ACC_CONF + i, IMU_SETTINGS[i], I2C_HZ);
  M5.In_I2C.writeRegister8(imuAddr, REG_FIFO_DOWNS, 0x88, I2C_HZ);       // filtered data, keep every sample
  M5.In_I2C.writeRegister8(imuAddr, REG_FIFO_CONFIG, 0x00, I2C_HZ);      // when full: drop the oldest
  M5.In_I2C.writeRegister8(imuAddr, REG_FIFO_CONFIG + 1, 0xD0, I2C_HZ);  // accel + gyro, with frame headers
  delay(20);
  uint8_t back[4] = {0};
  M5.In_I2C.readRegister(imuAddr, REG_ACC_CONF, back, 4, I2C_HZ);
  return memcmp(back, IMU_SETTINGS, 4) == 0;
}

// ---- Writing to flash ------------------------------------------------------
void startBlock(uint16_t lost) {
  block.n = 0;
  block.first = sampleIdx;
  block.lost = lost;
}

void writeBlock() {
  if (block.n == 0) return;
  if (!batteryTest && nextSeq >= nSectors) {   // flash is full: never overwrite the beginning
    sampleIdx = block.first;
    startBlock(0);
    return;
  }
  block.magic = MAGIC;
  block.recId = recId;
  block.seq = nextSeq;
  block.battMv = battMv;
  block.flags = (batteryTest ? FLAG_BATTERY_TEST : 0) | (usbPower() ? FLAG_USB : 0);
  for (int i = block.n; i < SAMPLES_PER_BLOCK; i++) block.s[i] = {};    // unused rest = 0
  block.crc = blockCrc(block);

  uint32_t t0 = millis();
  uint32_t pos = (nextSeq % nSectors) * SECTOR;
  if (esp_partition_erase_range(logPart, pos, SECTOR) != ESP_OK ||
      esp_partition_write(logPart, pos, &block, SECTOR) != ESP_OK) errors++;
  maxWriteMs = max(maxWriteMs, (uint32_t)(millis() - t0));
  nextSeq++;
  if (nextSeq - firstSeq > nSectors) firstSeq++;      // battery test: the oldest block is gone
  startBlock(0);
}

// Adds one battery reading at 0 s, 60 s, 120 s...
void logBattery() {
  battMv = M5.Power.getBatteryVoltage();
  if (battCount < BATT_MAX) {
    BattEntry e = {recId, elapsedS(), battMv, (uint16_t)(usbPower() ? FLAG_USB : 0), 0};
    e.crc = battCrc(e);
    if (esp_partition_write(battPart, battCount * sizeof(e), &e, sizeof(e)) != ESP_OK) errors++;
    battCount++;
  }
  nextBattS += 60;
}

// ---- Reading the FIFO ------------------------------------------------------
void addSample(const uint8_t* data) {
  memcpy(&block.s[block.n++], data, sizeof(Raw));
  sampleIdx++;
  if (block.n == SAMPLES_PER_BLOCK) writeBlock();
}

void readFifo() {
  // Registers 0x18-0x25 in one go: the sensor's clock and how full the FIFO is.
  uint8_t r[14];
  int64_t now = esp_timer_get_time();
  if (!M5.In_I2C.readRegister(imuAddr, REG_SENSORTIME, r, sizeof(r), I2C_HZ)) { errors++; return; }
  uint32_t sensorTime = r[0] | r[1] << 8 | (uint32_t)r[2] << 16;         // 24 bits, wraps after 11 min
  ticks += (sensorTime - lastSensorTime) & 0xFFFFFF;
  lastSensorTime = sensorTime;
  uint32_t len = r[12] | (r[13] & 0x3F) << 8;
  if (len > sizeof(fifo)) { errors++; len = sizeof(fifo); }
  maxFifo = max(maxFifo, len);
  if (len == 0) return;
  if (!M5.In_I2C.readRegister(imuAddr, REG_FIFO_DATA, fifo, len, I2C_HZ)) { errors++; return; }

  // How many samples will we have after this read? The block remembers it
  // together with both clocks, so the laptop can check that nothing is missing.
  uint32_t count = sampleIdx;
  for (int pass = 0; pass < 2; pass++) {        // pass 0 counts, pass 1 stores
    uint32_t i = 0;
    while (i < len) {
      uint8_t type = fifo[i] & 0xFC;
      if (type == 0x8C && i + 13 <= len) {      // one sample: header + 12 bytes
        if (pass) addSample(fifo + i + 1); else count++;
        i += 13;
      } else if (type == 0x40 && i + 2 <= len) {  // the FIFO was full: samples were dropped
        uint8_t lost = fifo[i + 1];
        if (pass) {
          writeBlock();                         // samples in a block must be consecutive
          sampleIdx += lost;
          totalLost += lost;
          startBlock(lost);
        } else count += lost;
        i += 2;
      } else if (type == 0x44) i += 4;          // sensor clock (not used)
      else if (type == 0x48) i += 5;            // "settings changed" note
      else {                                    // 0x80 = end of data, anything else is wrong
        if (pass && fifo[i] != 0x80) errors++;
        break;
      }
    }
    if (pass == 0) {
      block.readIdx = count;
      block.ticks = ticks;
      block.t10us = (now - startUs) / 10;
    }
  }
}

// ---- Screen (240 x 135) ----------------------------------------------------
void line(const String& text, int y, int size, uint16_t color) {
  M5.Display.setTextSize(size);
  M5.Display.setTextColor(color, TFT_BLACK);
  M5.Display.drawString(text, 4, y);
}

String minSec(uint32_t s) {
  char buf[12];
  snprintf(buf, sizeof(buf), "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
  return buf;
}

void draw() {
  M5.Display.startWrite();
  M5.Display.fillScreen(TFT_BLACK);
  String batt = "battery " + String(battMv / 1000.0f, 2) + " V";
  String size = minSec(samplesSaved() / 200) + " min, missing " + String(totalLost);
  if (!imuOk) {
    line("SENSOR ERROR", 4, 3, TFT_RED);
  } else if (state == RUNNING) {
    line(batteryTest ? "BATTERY TEST" : "REC", 4, 3, TFT_RED);
    line(minSec(elapsedS()), 38, 5, TFT_WHITE);
    line(batt + "   missing " + String(totalLost), 88, 1, TFT_WHITE);
    line("Hold [A] 2 s = stop", 108, 2, TFT_ORANGE);
  } else if (state == SAVED) {
    line("NOT DOWNLOADED", 4, 2, TFT_ORANGE);
    line(size, 32, 2, TFT_WHITE);
    line("Safe in flash, power-off is OK", 58, 1, TFT_GREEN);
    line("Plug in USB, run get_log.py", 74, 1, TFT_WHITE);
    line(batt, 90, 1, TFT_WHITE);
    line("Hold [A] 5 s = delete, record again", 116, 1, TFT_DARKGREY);
  } else {
    line(state == DOWNLOADED ? "DOWNLOADED" : "READY", 4, 3, TFT_GREEN);
    if (state == DOWNLOADED) line(size, 36, 2, TFT_WHITE);
    line("200 Hz  +-16 g  2000 dps", 64, 1, TFT_WHITE);
    line(batt, 80, 1, TFT_WHITE);
    line("[A] = record", 108, 2, TFT_ORANGE);
  }
  M5.Display.endWrite();
}

void wakeScreen(uint32_t forMs) {
  if (!screenOn) M5.Display.wakeup();
  screenOn = true;
  screenOffAt = millis() + forMs;
  draw();
}

void updateScreen() {
  static uint32_t lastDraw = 0;
  if (!screenOn) return;
  if ((int32_t)(millis() - screenOffAt) > 0) {
    if (state != RUNNING && usbPower()) {     // on USB, the screen may stay on
      screenOffAt = millis() + 5000;
      return;
    }
    M5.Display.sleep();
    screenOn = false;
  } else if (state == RUNNING && millis() - lastDraw >= 1000) {
    lastDraw = millis();
    draw();
  }
}

// ---- Start and stop --------------------------------------------------------
void startRecording(bool asBatteryTest) {
  if (!imuOk || !logPart || !battPart || state == RUNNING) return;
  esp_partition_erase_range(battPart, 0, 2 * SECTOR);
  batteryTest = asBatteryTest;
  recId++;
  firstSeq = nextSeq = 0;
  sampleIdx = totalLost = errors = maxWriteMs = maxFifo = 0;
  battCount = nextBattS = ticks = 0;
  stallUntil = 0;
  state = RUNNING;
  startUs = esp_timer_get_time();
  battMv = M5.Power.getBatteryVoltage();
  wakeScreen(5000);

  startBlock(0);
  uint8_t t[3];
  M5.In_I2C.writeRegister8(imuAddr, REG_CMD, CMD_FIFO_FLUSH, I2C_HZ);     // start with an empty FIFO
  M5.In_I2C.readRegister(imuAddr, REG_SENSORTIME, t, 3, I2C_HZ);
  lastSensorTime = t[0] | t[1] << 8 | (uint32_t)t[2] << 16;
  startUs = esp_timer_get_time();
}

void stopRecording() {
  if (state != RUNNING) return;
  writeBlock();                               // the last block is only partly full
  state = SAVED;
  wakeScreen(30000);
}

// After power-on: look through flash for the newest recording.
void findRecording() {
  uint32_t lastSeq = 0, endIdx = 0;
  recId = 0;
  for (uint32_t s = 0; s < nSectors; s++) {
    esp_partition_read(logPart, s * SECTOR, &tmp, offsetof(Block, s));
    if (tmp.magic != MAGIC || tmp.recId < recId || tmp.seq % nSectors != s) continue;
    esp_partition_read(logPart, s * SECTOR, &tmp, SECTOR);
    if (blockCrc(tmp) != tmp.crc) continue;   // damaged, e.g. power cut while writing
    if (tmp.recId > recId) {                  // a newer recording: start counting again
      recId = tmp.recId;
      firstSeq = lastSeq = tmp.seq;
      endIdx = totalLost = 0;
    }
    firstSeq = min(firstSeq, tmp.seq);
    lastSeq = max(lastSeq, tmp.seq);
    endIdx = max(endIdx, tmp.first + tmp.n);
    totalLost += tmp.lost;
    batteryTest = tmp.flags & FLAG_BATTERY_TEST;
  }
  if (recId == 0) return;
  nextSeq = lastSeq + 1;
  sampleIdx = endIdx;
  state = prefs.getUInt("downloaded", 0) == recId ? DOWNLOADED : SAVED;
}

// ---- Talking to the laptop -------------------------------------------------
bool sendAll(const uint8_t* data, size_t len) {
  uint32_t lastProgress = millis();
  while (len > 0) {
    size_t sent = Serial.write(data, len);
    if (sent > 0) lastProgress = millis();
    else if (millis() - lastProgress > 3000) return false;   // laptop is gone
    data += sent;
    len -= sent;
  }
  return true;
}

void printStatus() {
  Serial.printf("# log state=%s rec=%lu first=%lu next=%lu n=%lu lost=%lu errors=%lu test=%d "
                "maxwrite_ms=%lu maxfifo=%lu batt_mv=%d usb=%d charging=%d imu=%d sectors=%lu uptime_s=%lu reset=%d\n",
                STATE_NAMES[state], recId, firstSeq, nextSeq, samplesSaved(), totalLost, errors, batteryTest,
                maxWriteMs, maxFifo, M5.Power.getBatteryVoltage(), usbPower(), M5.Power.isCharging(), imuOk, nSectors,
                (uint32_t)(millis() / 1000), (int)esp_reset_reason());
}

// "# BLOCK 12 OK" followed by the 4096 bytes. The block's own checksum also
// protects the trip over USB: the laptop calculates it again.
void sendBlock(uint32_t seq) {
  bool ok = (state == SAVED || state == DOWNLOADED) && seq >= firstSeq && seq < nextSeq &&
            esp_partition_read(logPart, (seq % nSectors) * SECTOR, &tmp, SECTOR) == ESP_OK &&
            tmp.magic == MAGIC && tmp.recId == recId && tmp.seq == seq && blockCrc(tmp) == tmp.crc;
  Serial.printf("# BLOCK %lu %s\n", seq, ok ? "OK" : "BAD");
  if (ok) sendAll((const uint8_t*)&tmp, SECTOR);
}

void sendBatteryLog() {
  BattEntry e;
  for (uint32_t i = 0; battPart && i < BATT_MAX; i++) {
    esp_partition_read(battPart, i * sizeof(e), &e, sizeof(e));
    if (battCrc(e) != e.crc || e.recId != recId) break;
    Serial.printf("# BATT %lu,%u,%u\n", e.seconds, e.mv, e.flags & FLAG_USB ? 1 : 0);
  }
  Serial.println("# BATT_END");
}

void handleCommand(int c) {
  bool running = state == RUNNING;
  Serial.setTxTimeoutMs(running ? 0 : 100);   // never wait for the laptop while recording
  if (c == 'i') printStatus();
  if (c == 'r' && running) stopRecording();
  else if ((c == 'r' || c == 'e') && state != SAVED) startRecording(c == 'e');
  if (c == 'x' && running) stallUntil = millis() + Serial.parseInt();
  if (c == 'b' && !running) sendBlock(Serial.parseInt());
  if (c == 'v' && !running) sendBatteryLog();
  if (c == 'k' && state == SAVED) {
    prefs.putUInt("downloaded", recId);
    state = DOWNLOADED;
    Serial.println("# CONFIRMED");
    wakeScreen(30000);
  }
  Serial.setTxTimeoutMs(0);
}

// ---- Button A --------------------------------------------------------------
void handleButton() {
  static bool mayStop = false, mayDelete = false;   // what holding this press is allowed to do
  if (M5.BtnA.wasPressed()) {
    // A bump under the sweatband must not stop a recording. So stopping needs
    // two steps: one press to wake the screen, then hold for 2 s.
    mayStop = state == RUNNING && screenOn;
    mayDelete = state == SAVED && screenOn;
    if (state == RUNNING || state == SAVED || !screenOn) wakeScreen(state == RUNNING ? 5000 : 30000);
    else startRecording(false);
  }
  if (mayStop && M5.BtnA.pressedFor(2000)) {
    mayStop = false;
    stopRecording();
  }
  if (mayDelete && M5.BtnA.pressedFor(5000)) {
    mayDelete = false;
    startRecording(false);
  }
}

void setup() {
  Serial.setTxBufferSize(8192);
  auto cfg = M5.config();
  cfg.output_power = false;       // no 5 V on the Grove port: nothing is connected, saves battery
  cfg.internal_spk = false;
  cfg.internal_mic = false;
  M5.begin(cfg);
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  Serial.setTimeout(50);
  setCpuFrequencyMhz(80);         // 80 instead of 240 MHz is plenty here and saves battery
  M5.Display.setRotation(1);
  M5.Display.setBrightness(80);

  logPart = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "log");
  battPart = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x41, "batt");
  prefs.begin("logger");
  imuOk = setupImu() && logPart && battPart;
  if (logPart) {
    nSectors = logPart->size / SECTOR;
    findRecording();
  }
  battMv = M5.Power.getBatteryVoltage();
  wakeScreen(30000);
}

void loop() {
  static uint32_t lastRead = 0;
  M5.update();
  handleButton();
  while (Serial.available()) handleCommand(Serial.read());

  if (state == RUNNING && millis() - lastRead >= 100 && (int32_t)(millis() - stallUntil) >= 0) {
    lastRead = millis();
    readFifo();
    if (elapsedS() >= nextBattS) logBattery();
    if (!batteryTest && nextSeq >= nSectors) stopRecording();   // flash is full
  }
  updateScreen();
  delay(10);                      // let the processor rest until the next round
}
