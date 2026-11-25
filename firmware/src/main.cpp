// Serial monitor commands (115200 baud):
//   LEDs:    b = blue on, a = amber on, o = all off
//            c = auto cycle (blue -> off -> amber -> off)
//            + / - = LED brightness up / down 10 %
//   Sensor:  r = one reading with the current LED state
//            m = continuous readings on / off
//            t = test sequence: dark, blue, dark, amber (with differences)
//            g / G = sensor gain down / up
//            s = I2C scan
//   ? = help and current state

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <Wire.h>
#include <Adafruit_AS7341.h>

const uint8_t  BLUE_PIN      = D5;
const uint8_t  AMBER_PIN     = D6;
const uint16_t PWM_MAX       = 1023;
const uint32_t PWM_FREQ_HZ   = 1000;   // 1 kHz suits the PNP high-side driver
const uint32_t CYCLE_STEP_MS = 2000;
const uint32_t LED_SETTLE_MS = 20;     // wait after switching LEDs before reading

enum Bank { NONE, BLUE, AMBER };

Bank activeBank = NONE;
int brightnessPct = 100;
bool cycleMode = false;
uint8_t cycleStep = 0;
unsigned long lastCycleStep = 0;

// ---------------- AS7341 ----------------
Adafruit_AS7341 as7341;
bool sensorOk = false;

// Integration time = (ATIME + 1) * (ASTEP + 1) * 2.78 us = 30 * 600 * 2.78 us ~ 50 ms
const uint8_t  ATIME_VAL = 29;
const uint16_t ASTEP_VAL = 599;
const uint32_t MAX_COUNT = (uint32_t)(ATIME_VAL + 1) * (ASTEP_VAL + 1);  // 18000 = saturated

const as7341_gain_t GAINS[] = {
  AS7341_GAIN_0_5X, AS7341_GAIN_1X,  AS7341_GAIN_2X,  AS7341_GAIN_4X,
  AS7341_GAIN_8X,   AS7341_GAIN_16X, AS7341_GAIN_32X, AS7341_GAIN_64X,
  AS7341_GAIN_128X, AS7341_GAIN_256X, AS7341_GAIN_512X
};
const char* GAIN_NAMES[] = {
  "0.5x", "1x", "2x", "4x", "8x", "16x", "32x", "64x", "128x", "256x", "512x"
};
const int NUM_GAINS = sizeof(GAINS) / sizeof(GAINS[0]);
int gainIndex = 7;  // start at 64x

const int NUM_CH = 10;
const as7341_color_channel_t CHANNELS[NUM_CH] = {
  AS7341_CHANNEL_415nm_F1, AS7341_CHANNEL_445nm_F2, AS7341_CHANNEL_480nm_F3,
  AS7341_CHANNEL_515nm_F4, AS7341_CHANNEL_555nm_F5, AS7341_CHANNEL_590nm_F6,
  AS7341_CHANNEL_630nm_F7, AS7341_CHANNEL_680nm_F8, AS7341_CHANNEL_CLEAR,
  AS7341_CHANNEL_NIR
};
const char* CH_NAMES[NUM_CH] = {
  "415", "445", "480", "515", "555", "590", "630", "680", "Clear", "NIR"
};

struct Reading {
  uint16_t ch[NUM_CH];
};

bool monitorMode = false;
unsigned long lastMonitorRead = 0;
const uint32_t MONITOR_INTERVAL_MS = 500;
int monitorRows = 0;


uint16_t dutyFromPct(int pct) {
  return (uint32_t)pct * PWM_MAX / 100;
}

const char* bankName(Bank b) {
  switch (b) {
    case BLUE:  return "BLUE";
    case AMBER: return "AMBER";
    default:    return "OFF";
  }
}

void setBank(Bank b) {
  activeBank = b;
  uint16_t duty = dutyFromPct(brightnessPct);
  analogWrite(BLUE_PIN,  b == BLUE  ? duty : 0);
  analogWrite(AMBER_PIN, b == AMBER ? duty : 0);
}

void runCycle() {
  if (millis() - lastCycleStep < CYCLE_STEP_MS) return;
  lastCycleStep = millis();
  const Bank sequence[] = { BLUE, NONE, AMBER, NONE };
  setBank(sequence[cycleStep]);
  cycleStep = (cycleStep + 1) % 4;
  Serial.printf("[cycle] LEDs: %s\n", bankName(activeBank));
}

bool takeReading(Reading &r) {
  if (!sensorOk) {
    Serial.println(F("Sensor not available. Check wiring and type s to scan."));
    return false;
  }
  if (!as7341.readAllChannels()) {
    Serial.println(F("Sensor read failed."));
    return false;
  }
  for (int i = 0; i < NUM_CH; i++) {
    r.ch[i] = as7341.getChannel(CHANNELS[i]);
  }
  return true;
}

void printHeader() {
  Serial.printf("%-12s", "nm:");
  for (int i = 0; i < NUM_CH; i++) Serial.printf("%7s", CH_NAMES[i]);
  Serial.println();
}

void printReading(const char* label, const Reading &r) {
  Serial.printf("%-12s", label);
  for (int i = 0; i < NUM_CH; i++) {
    if (r.ch[i] >= MAX_COUNT) Serial.printf("%7s", "SAT");
    else Serial.printf("%7u", r.ch[i]);
  }
  Serial.println();
}

void printDifference(const char* label, const Reading &on, const Reading &off) {
  Serial.printf("%-12s", label);
  for (int i = 0; i < NUM_CH; i++) {
    if (on.ch[i] >= MAX_COUNT) Serial.printf("%7s", "SAT");
    else Serial.printf("%7ld", (long)on.ch[i] - (long)off.ch[i]);
  }
  Serial.println();
}

void setGainIndex(int idx) {
  gainIndex = constrain(idx, 0, NUM_GAINS - 1);
  if (sensorOk) as7341.setGain(GAINS[gainIndex]);
}

void singleReading() {
  Reading r;
  if (!takeReading(r)) return;
  printHeader();
  printReading(bankName(activeBank), r);
}

void testSequence() {
  cycleMode = false;
  monitorMode = false;
  Bank previous = activeBank;
  Reading dark1, blueOn, dark2, amberOn;

  Serial.printf("\nTest sequence | gain %s | integration ~%lu ms | LED brightness %d %%\n",
                GAIN_NAMES[gainIndex],
                (unsigned long)(MAX_COUNT * 278UL / 100000UL), brightnessPct);

  setBank(NONE);  delay(LED_SETTLE_MS); if (!takeReading(dark1))   return;
  setBank(BLUE);  delay(LED_SETTLE_MS); if (!takeReading(blueOn))  { setBank(previous); return; }
  setBank(NONE);  delay(LED_SETTLE_MS); if (!takeReading(dark2))   { setBank(previous); return; }
  setBank(AMBER); delay(LED_SETTLE_MS); if (!takeReading(amberOn)) { setBank(previous); return; }
  setBank(previous);

  printHeader();
  printReading("dark", dark1);
  printReading("blue on", blueOn);
  printDifference("blue-dark", blueOn, dark1);
  printReading("dark", dark2);
  printReading("amber on", amberOn);
  printDifference("amber-dark", amberOn, dark2);
  Serial.println(F("Blue:  scatter in 480, chlorophyll fluorescence in 680"));
  Serial.println(F("Amber: scatter in 590, phycocyanin fluorescence in 630 (and 680)"));
}

void i2cScan() {
  Serial.println(F("Scanning I2C (SDA = D2, SCL = D1)..."));
  int found = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf("  Device at 0x%02X%s\n", addr, addr == 0x39 ? " (AS7341)" : "");
      found++;
    }
  }
  if (found == 0) Serial.println(F("  No devices found. Check power, SDA/SCL and GND."));
}

bool initSensor() {
  if (!as7341.begin()) return false;
  as7341.setATIME(ATIME_VAL);
  as7341.setASTEP(ASTEP_VAL);
  as7341.setGain(GAINS[gainIndex]);
  as7341.enableLED(false);  // keep any onboard white LED off
  return true;
}

void printState() {
  Serial.printf("LEDs: %-5s | brightness: %3d %% | auto cycle: %s | sensor: %s | gain: %s | monitor: %s\n",
                bankName(activeBank), brightnessPct, cycleMode ? "ON" : "OFF",
                sensorOk ? "OK" : "NOT FOUND", GAIN_NAMES[gainIndex],
                monitorMode ? "ON" : "OFF");
}

void printHelp() {
  Serial.println(F("\nLEDs:   b = blue, a = amber, o = off, c = auto cycle, + / - = brightness"));
  Serial.println(F("Sensor: r = read once, m = continuous, t = test sequence,"));
  Serial.println(F("        g / G = gain down / up, s = I2C scan"));
  Serial.println(F("? = help"));
  printState();
}

void handleCommand(char c) {
  switch (c) {
    case 'b': cycleMode = false; setBank(BLUE);  break;
    case 'a': cycleMode = false; setBank(AMBER); break;
    case 'o': cycleMode = false; setBank(NONE);  break;
    case 'c':
      cycleMode = !cycleMode;
      cycleStep = 0;
      lastCycleStep = millis() - CYCLE_STEP_MS;
      if (!cycleMode) setBank(NONE);
      break;
    case '+': brightnessPct = min(100, brightnessPct + 10); setBank(activeBank); break;
    case '-': brightnessPct = max(0, brightnessPct - 10);   setBank(activeBank); break;

    case 'r': singleReading(); return;
    case 'm':
      monitorMode = !monitorMode;
      monitorRows = 0;
      break;
    case 't': testSequence(); return;
    case 'g': setGainIndex(gainIndex - 1); break;
    case 'G': setGainIndex(gainIndex + 1); break;
    case 's':
      i2cScan();
      if (!sensorOk) {
        sensorOk = initSensor();
        Serial.println(sensorOk ? F("AS7341 found and initialised.") : F("AS7341 still not found."));
      }
      return;

    case '?': printHelp(); return;
    case '\r': case '\n': case ' ': return;
    default:
      Serial.printf("Unknown command '%c'. Type ? for help.\n", c);
      return;
  }
  printState();
}

void runMonitor() {
  if (millis() - lastMonitorRead < MONITOR_INTERVAL_MS) return;
  lastMonitorRead = millis();
  Reading r;
  if (!takeReading(r)) { monitorMode = false; return; }
  if (monitorRows % 15 == 0) printHeader();
  printReading(bankName(activeBank), r);
  monitorRows++;
}



void setup() {
  // Outputs low first so neither bank flashes on at boot
  pinMode(BLUE_PIN, OUTPUT);
  pinMode(AMBER_PIN, OUTPUT);
  digitalWrite(BLUE_PIN, LOW);
  digitalWrite(AMBER_PIN, LOW);

  analogWriteRange(PWM_MAX);
  analogWriteFreq(PWM_FREQ_HZ);

  WiFi.mode(WIFI_OFF);

  Serial.begin(115200);
  delay(200);
  Serial.println(F("\nLED + AS7341 test"));

  Wire.begin();  // SDA = D2, SCL = D1
  sensorOk = initSensor();
  if (!sensorOk) {
    Serial.println(F("AS7341 not found. Check wiring, then type s to scan and retry."));
  }

  printHelp();
}

void loop() {
  while (Serial.available()) {
    handleCommand(Serial.read());
  }
  if (cycleMode) runCycle();
  if (monitorMode) runMonitor();
}