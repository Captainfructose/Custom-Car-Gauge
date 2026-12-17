/*
 * ╔══════════════════════════════════════════════════════════════╗
 * ║   SRT-4 PCI Bus → ESP32 Bridge — Arduino Nano               ║
 * ║   Reads J1850 VPW PCI bus, decodes sensor values,           ║
 * ║   and sends them to the ESP32 gauge pod over serial.        ║
 * ╚══════════════════════════════════════════════════════════════╝
 *
 * Board: Arduino Nano (ATmega328P)
 *
 * Wiring:
 * OBD2 Pin 2 → 1kΩ → Base of 2N2222A NPN transistor
 * Schottky clamp cathode (striped end) → Base, after the 1kΩ resistor
 * Schottky clamp anode → Nano GND
 * 100 nF decoupling capacitor across Nano 5V and GND
 * Transistor Collector → 10kΩ → 5V
 * Transistor Collector → Nano Pin 2 (J1850 RX)
 * Transistor Emitter   → Chassis GND (OBD2 Pin 4)
 * OBD2 Pin 16 (+12V) and Pin 5 (signal GND) → Buck IN+ and IN−
 * Buck OUT+ (regulated 5.0 V) → Nano 5V and YF08E VCCB
 * Buck OUT− → Nano GND. Leave Nano VIN disconnected.
 * Disconnect vehicle power before programming the Nano over USB.
 *
 * Nano Pin 1 (TX) → Level converter → ESP32 GPIO25 (RX2)
 * Nano GND        → ESP32 GND
 *
 * NOTE: GPIO16 is used by TFT_DC on the GC9A01 display — do not use!
 * NOTE: Uses hardware Serial (pins 0/1) — SoftwareSerial conflicts with
 * the J1850 library interrupt vectors. Disconnect USB from Nano
 * when wired to ESP32 — USB and the ESP32 wire share pins 0/1.
 *
 * Serial format sent to ESP32 (one value per line):
 * RPM:950.0
 * BOOST:-10.1
 * TEMP:185.2
 * VOLT:14.1
 * TPS:45.0
 * SPD:35.0
 * HLIGHT:1
 * DIMMER:85
 */

#include <j1850vpw.h>


// ── Pin definitions ──────────────────────────────────────────────
#define J1850_RX_PIN    2    // J1850 receive — must be pin 2 on Nano

// ── Change thresholds — suppress noise on each sensor ────────────
// Only transmit when the value changes by more than these amounts
#define RPM_THRESHOLD    10.0f   // RPM
#define BOOST_THRESHOLD   0.1f   // PSI
#define TEMP_THRESHOLD    1.0f   // degrees F
#define VOLT_THRESHOLD    0.05f  // Volts
#define TPS_THRESHOLD     1.0f   // percent
#define SPD_THRESHOLD     0.5f   // MPH

J1850VPW       vpw;

// ── Last-sent values — only transmit when changed ────────────────
float lastRPM    = -9999.0f;
float lastBoost  = -9999.0f;
float lastTemp   = -9999.0f;
float lastVolt   = -9999.0f;
float lastTPS    = -9999.0f;
float lastSpeed  = -9999.0f;
float lastIAT    = -9999.0f;
int8_t  lastDimmer = -1;  // int8_t saves 1 byte vs int (range -128..127 covers 0-100)
int8_t  lastHLight = -1;  // int8_t saves 1 byte vs int (range covers 0/1/-1)

// ── Heartbeat — tells ESP32 whether J1850 frames are visible ─────
// Sends STATUS:OK every 3s when receiving frames, STATUS:NOBUS if not
#define HEARTBEAT_MS       3000
unsigned long lastFrameMs  = 0;   // last time a valid J1850 frame was received
unsigned long lastHeartbeat = 0;  // last time heartbeat was sent

// ── Formula: Engine Coolant Temp from 0xC0 buf[3] (their B2) ─────
// SAE J1979 standard scaling — confirmed via OBD2
float ectTempF(uint8_t b) {
  return ((float)b - 40.0f) * 1.8f + 32.0f;  // was incorrectly (b*1.8)-40
}

// ── Formula: Intake Air Temp from 0xC0 buf[4] (their B3) ─────────
// SAE J1979 standard scaling — same formula as ECT
float iatTempF(uint8_t b) {
  return ((float)b - 40.0f) * 1.8f + 32.0f;
}

// ── Formula: MAP/Boost from 0x10 buf[5] ──────────────────────────
// SAE standard: buf[5]=100 is atmospheric (0 PSI relative)
// Positive = boost (PSI), Negative = vacuum (PSI)
// Bidirectional gauge handles both sides
float mapToPSI(uint8_t kpa) {
  return ((float)kpa - 100.0f) * 0.145038f;
}

// ── Formula: Battery voltage from 0xC0 byte 1 ────────────────────
float battVoltage(uint8_t byte1) {
  return (float)byte1 * 0.0625f;
}

// ── Formula: Vehicle speed from 0x10 bytes 2-3 (B2-B3) ──────────
// Calibrated against 3 known speeds:
//   40 mph → 39.78 mph ✓   60 mph → 60.14 mph ✓   70 mph → 69.77 mph ✓
// Constant derived from average of empirical and theoretical calculations
float vehicleSpeed(uint8_t b3, uint8_t b4) {
  uint16_t raw = ((uint16_t)b3 << 8) | b4;
  return (float)raw / 207.557f;
}

// ── Formula: Engine RPM from 0x10 bytes 1-2 ──────────────────────
// (b1*256+b2) / 4.0 = RPM
float engineRPM(uint8_t b1, uint8_t b2) {
  return (((uint16_t)b1 << 8) | b2) / 4.0f;
}

// ── Formula: Throttle position from 0x1A byte 1 ──────────────────
// Raw 0-156 scaled to 0-100%
float throttlePct(uint8_t byte1) {
  return constrain((float)byte1 * 0.7352f, 0.0f, 100.0f);
}

// ── Send value to ESP32 if changed beyond threshold ───────────────
// Uses const __FlashStringHelper* so labels live in Flash via F()
// instead of RAM — saves ~32 bytes of precious Nano SRAM
void sendIfChanged(const __FlashStringHelper* label, float newVal,
                   float& lastVal, float threshold) {
  if (fabsf(newVal - lastVal) >= threshold) {
    lastVal = newVal;
    Serial.print(label);
    Serial.print(':');
    Serial.println(newVal, 1);
  }
}

void setup() {
  // Hardware Serial on pins 0(RX)/1(TX) — sends data to ESP32
  // Disconnect USB when wired to ESP32 as they share the same pins
  Serial.begin(115200);

  vpw.setActiveLevel(LOW); // Transistor inverts the signal: When the bus is HIGH, the transistor pin is LOW
  vpw.init(J1850_RX_PIN);
  vpw.listenAll();
}

void loop() {
  static uint8_t buf[8];  // max frame we process is 7 bytes (0xC0: ID+4data+CRC)
  uint8_t len;
  bool gotFrame = false;  // did we receive at least one frame this loop iteration?

  // ── Process all available J1850 frames ──────────────────────────
  while ((len = vpw.tryGetReceivedFrame(buf)) > 0) {
    gotFrame  = true;
    lastFrameMs = millis();

    switch (buf[0]) {

      // ── 0x10 — RPM, vehicle speed, MAP/Boost ─────────────────
      case 0x10:
        if (len >= 6) {
          float rpm   = engineRPM(buf[1], buf[2]);
          float spd   = vehicleSpeed(buf[3], buf[4]);
          float boost = mapToPSI(buf[5]);
          sendIfChanged(F("RPM"),   rpm,   lastRPM,   RPM_THRESHOLD);
          sendIfChanged(F("SPD"),   spd,   lastSpeed, SPD_THRESHOLD);
          sendIfChanged(F("BOOST"), boost, lastBoost, BOOST_THRESHOLD);
        }
        break;

      // ── 0x1A — Throttle position (byte 1) ───────────────────────
      // Note: byte 4 was previously thought to be coolant/IAT temp
      // but source is unconfirmed — now reading ECT from 0xC0 byte 2
      case 0x1A:
        if (len >= 2) {
          float tps = throttlePct(buf[1]);
          sendIfChanged(F("TPS"), tps, lastTPS, TPS_THRESHOLD);
        }
        break;

      // ── 0xC0 — Battery voltage (buf[1]) + ECT (buf[3]) + IAT (buf[4]) ──
      // buf[1]=voltage, buf[2]=engine running flag, buf[3]=ECT, buf[4]=IAT
      case 0xC0:
        if (len >= 2) {
          float volt = battVoltage(buf[1]);
          sendIfChanged(F("VOLT"), volt, lastVolt, VOLT_THRESHOLD);
        }

        if (len >= 5) {
          // buf[3] = ECT (SAE J1979: (B-40)*1.8+32)
          float temp = ectTempF(buf[3]);
          sendIfChanged(F("TEMP"), temp, lastTemp, TEMP_THRESHOLD);

          // buf[4] = IAT (SAE J1979: (B-40)*1.8+32)
          float iat = iatTempF(buf[4]);
          sendIfChanged(F("IAT"), iat, lastIAT, TEMP_THRESHOLD);
        }
        break;

      // ── 0x60 — Dash dimmer (buf[1]) + Lighting/Night state (buf[2]) ──
      // buf[1] B0: factory dash dimmer knob (0-255, 6 discrete steps)
      // buf[2] B1: lighting bitmask
      //   bit7 (0x80): 1=day mode, 0=night mode
      //   bit6 (0x40): marker/parking lights active
      //   bit4 (0x10): headlamps active
      //   0x84=off(day), 0xC4=markers(day), 0x44=markers(night), 0xD4=headlights(day)
      case 0x60:
        if (len >= 2) {
          // Factory dimmer as 0-100%
          int dimPct = (int)((float)buf[1] / 255.0f * 100.0f);
          if (dimPct != lastDimmer) {
            lastDimmer = dimPct;
            Serial.print(F("DIMMER:"));
            Serial.println(dimPct);
          }
        }
        if (len >= 3) {
          // Night mode: bit7=0 AND at least one light is on (bit6 or bit4 set)
          bool lightsOn  = (buf[2] & 0x40) || (buf[2] & 0x10);
          bool nightMode = (buf[2] & 0x80) == 0x00;
          int curHLight  = (nightMode && lightsOn) ? 1 : 0;
          if (curHLight != lastHLight) {
            lastHLight = curHLight;
            Serial.print(F("HLIGHT:")); // Matches the parsing token on ESP32
            Serial.println(curHLight);
          }
        }
        break;
    }
  }

  // ── Heartbeat — send bus status to ESP32 every 3 seconds ────────
  // STATUS:OK   = J1850 frames are being received normally
  // STATUS:NOBUS = Nano is running but no J1850 frames seen from car
  unsigned long now = millis();
  if (now - lastHeartbeat >= HEARTBEAT_MS) {
    lastHeartbeat = now;
    bool busActive = (now - lastFrameMs) < (HEARTBEAT_MS * 2);
    Serial.println(busActive ? F("STATUS:OK") : F("STATUS:NOBUS"));
  }
}
