/*
 * ╔══════════════════════════════════════════════════════════════╗
 * ║      FUTURISTIC ESP32 LVGL GAUGE — Round LCD (GC9A01)        ║
 * ║      Single full-screen gauges with bidirectional boost      ║
 * ╚══════════════════════════════════════════════════════════════╝
 * Created By: Brandon Staley
 * Design Year: 2026
 * For more information on each section, libraries used, and hardware used, or information on functions, see readme.
 */

#pragma GCC diagnostic ignored "-Wshift-count-overflow"
#include <lvgl.h>
#include <TFT_eSPI.h>
#include <Preferences.h>   // NVS — saves dim preset between power cycles

// Centre circle background image (148×148, TRUE_COLOR)
// Place Blue_radial_Gradient.c and yellow_srt4_Logo.c in the same folder as this .ino file
LV_IMG_DECLARE(Blue_radial_Gradient);
LV_IMG_DECLARE(yellow_srt4_Logo);

// ── Serial2 — receives decoded PCI bus values from Nano ──────────
// Nano TX (pin 9) → level converter → ESP32 GPIO16 (RX2)
#define PCI_SERIAL_RX  25
#define PCI_SERIAL_TX  17    // unused — Nano only sends, never receives
#define PCI_BAUD    115200

// ── Backlight PWM — dims when headlights are on ──────────────────
#define BACKLIGHT_PIN    22   // BL pin on GC9A01 breakout
#define BACKLIGHT_CH      0   // LEDC channel
#define BACKLIGHT_FREQ 5000   // PWM frequency Hz
#define BACKLIGHT_RES     8   // 8-bit resolution: 0-255

// ── Timing ───────────────────────────────────────────────────────
#define SIGNAL_CHECK_MS   5000  // comms task checks signal every 5s
#define HOLD_TIME_MS      2000  // button hold duration to enter dim menu
#define DIAG_TAP_MAX_MS    400  // max duration for a "short" tap in diag sequence
#define DIAG_HOLD_MIN_MS  1000  // min hold duration for final part of diag sequence
#define DIAG_SEQ_RESET_MS  800  // inactivity window before sequence resets
#define DIM_MENU_TIMEOUT  10000  // auto-exit dim menu after 3s inactivity

// ── Dim presets — 4 levels each with day and night brightness ────
#define DIM_PRESET_COUNT  4
const uint8_t dimDayLevels[]   = {220, 160, 100,  40};  // daytime brightness
const uint8_t dimNightLevels[] = { 60,  45,  30,  12};  // headlights-on brightness
const char* dimPresetNames[] = {"FULL", "MED", "DIM", "DARK"};

// ── Signal and display states ─────────────────────────────────────
enum SignalState  { SIG_NORMAL, SIG_NO_SIGNAL, SIG_NO_BUS };
enum DisplayState { DS_GAUGE, DS_NO_SIGNAL, DS_NO_BUS, DS_DIM_MENU, DS_DIAG };

// ════════════════════════════════════════════════════════════════
//  SECTION 1 — HARDWARE & DISPLAY CONFIGURATION
// ════════════════════════════════════════════════════════════════

#define SCREEN_WIDTH    240
#define SCREEN_HEIGHT   240
#define BUTTON_PIN        5
#define DEBOUNCE_MS     50
#define LV_BUF_LINES    (SCREEN_WIDTH * 20)
#define MAX_SENSORS      10

// ── Tick mark geometry ───────────────────────────────────────────
#define TICK_INNER_R    FULL_PEAK_INNER_R
#define TICK_LENGTH     FULL_PEAK_LENGTH

// ── Custom Settings ─────────────────────────────────────────────
//  Edit these to change the look and feel of all gauges at once.
// ────────────────────────────────────────────────────────────────

// ── Full gauge ───────────────────────────────────────────────────
#define FULL_ARC_SIZE     240     // Full gauge arc widget size (px)
#define ARC_WIDTH          44     // Full gauge arc track thickness (px)
#define FULL_ARC_OFFSET_X   0     // Full gauge horizontal offset (+right, -left)
#define FULL_ARC_OFFSET_Y   0     // Full gauge vertical offset   (+down,  -up)
#define FULL_PEAK_INNER_R  75     // Peak line inner radius (px from centre)
#define FULL_PEAK_LENGTH   40     // Peak line length (px, should cover arc width)
#define FULL_ACCENT_RING_WIDTH  3 // Accent ring width for full gauge (px)

// Tick marks
#define TICK_COUNT    13          // Number of tick marks (9 = one every 33.75°)
#define TICK_COLOR    0xFFFFFF    // Tick mark color (hex RGB)
#define TICK_WIDTH    2           // Width of the tick marks

// Peak line
#define PEAK_LINE_WIDTH      4    // Peak hold line thickness (px)
#define PEAK_LINE_COLOR 0xFF1A00  // Peak hold line color (hex RGB)
#define BIDIR_ZERO_LINE_WIDTH 4   // Zero marker line width on bidirectional gauges (px)

// Background & decorative rings
#define BG_COLOR           0x04080F // Screen background color (hex RGB)
#define SELECTOR_DOT_COLOR 0x1E437B // Screen selector dots and center divider color

// Warning thresholds — set per sensor in Section 2
#define WARN_COLOR    0xFF9900    // Warning color (hex RGB)
#define DANGER_COLOR  0xFF1A00    // Danger color  (hex RGB)

// Smoothing — controls how fast the gauge needle responds to changes
// 0.05 = very smooth/slow   |   0.10 = default   |   0.50 = fast/twitchy
#define SMOOTHING_ALPHA   0.30f


// ════════════════════════════════════════════════════════════════
//  SECTION 2 — SENSOR DEFINITIONS
// ════════════════════════════════════════════════════════════════

struct SensorConfig {
  const char* name;
  const char* shortName;
  const char* unit;
  float       minVal;
  float       maxVal;
  int         pin;
  lv_color_t  color;
  float       warnVal;    // Value at which arc turns warning color
  float       dangerVal;  // Value at which arc turns danger color
  bool        isBidir;    // true = bidirectional gauge (e.g. boost/vacuum)
  bool        lowWarn;    // true = warn when value falls BELOW warnVal (e.g. voltage)
};

SensorConfig sensors[] = {
  //  Full name         Short    Unit   Min    Max  Pin  Colour                    Warn   Danger  Bidir  LowWarn
  { "COOLANT TEMP",  "COOL",    "F",    32,   260,  -1, lv_color_hex(0x1E90FF),   210,    230,   false, false },
  { "BOOST",         "BOOST",   "",    -20,    20,  -1, lv_color_hex(0x1E90FF),    16,     18,   true,  false },
  { "THROTTLE",      "TPS",     "%",     0,   100,  -1, lv_color_hex(0x1E90FF),    80,     95,   false, false },
  { "ENGINE RPM",    "RPM",     "",      0,  7000,  -1, lv_color_hex(0x1E90FF),  5500,   6500,   false, false },
  { "SPEED",         "MPH",     "MPH",   0,   120,  -1, lv_color_hex(0x1E90FF),    80,    100,   false, false },
  { "VOLTAGE",       "VOLTS",   "V",    10,    16,  -1, lv_color_hex(0x1E90FF),  11.8f,  11.0f, false, true  },
  { "INTAKE AIR",    "IAT",     "F",    32,   200,  -1, lv_color_hex(0x1E90FF),   150,    170,   false, false },
  //        ↑ lowWarn=true — voltage warns when it falls BELOW warnVal
};
const int SENSOR_COUNT = sizeof(sensors) / sizeof(sensors[0]);


// ════════════════════════════════════════════════════════════════
//  SECTION 3 — SCREEN DEFINITIONS
// ════════════════════════════════════════════════════════════════

// Each screen shows one sensor. Add or remove entries to change
// which sensors cycle through on the button press.
const int screens[] = { 0, 1, 2, 3, 4, 5, 6 };  // sensor indices — 6=IAT
const int SCREEN_COUNT = sizeof(screens) / sizeof(screens[0]);


// ════════════════════════════════════════════════════════════════
//  SECTION 4 — GLOBAL STATE
// ════════════════════════════════════════════════════════════════

TFT_eSPI tft = TFT_eSPI();
static lv_disp_draw_buf_t draw_buf;
static lv_color_t         lv_buf[LV_BUF_LINES];

static float displayValues[MAX_SENSORS];
static float peakValues[MAX_SENSORS];

// ── PCI bus values received from Nano over Serial2 ───────────────
// Indexed to match sensors[]: 0=temp, 1=boost, 2=tps, 3=rpm, 4=spd, 5=volt
static float pciValues[MAX_SENSORS];

// ── FreeRTOS — protects pciValues[], signalState, lastDataMs ─────
SemaphoreHandle_t dataMutex;

// ── Signal state (shared Core 0 ↔ Core 1 via mutex) ─────────────
volatile SignalState   signalState  = SIG_NO_SIGNAL;
volatile unsigned long lastDataMs   = 0;      // last time any serial byte received
volatile bool          busDetected  = false;  // Nano reports J1850 frames OK
volatile int           headlightsOn = 0;      // headlight status from 0x60
volatile int           physicalDimmerPct = 100; // Physical SRT-4 dash dimmer wheel percentage (0-100%)

// ── Display state (Core 1 only — no mutex needed) ────────────────
DisplayState displayState     = DS_NO_SIGNAL;
DisplayState prevDisplayState = DS_GAUGE;   // restored when exiting dim menu
bool         warningDismissed = false;      // suppresses re-show after manual dismiss

// ── Dim preset (NVS-backed) ──────────────────────────────────────
int      currentDimPreset = 0;
Preferences prefs;

// ── Dim menu LVGL widgets — updated in place when preset changes ──
static lv_obj_t* dim_menu_label  = nullptr;
static lv_obj_t* dim_level_label = nullptr;

// ── Button state ─────────────────────────────────────────────────
unsigned long buttonDownTime      = 0;
bool          holdHandled         = false;
unsigned long dimMenuLastActivity = 0;

// ── Diagnostic mode state ─────────────────────────────────────────
int           diagScreen          = 0;      // 0=sensor values, 1=system health
unsigned long diagLastUpdate      = 0;      // last live-update refresh

// ── Short-short-long sequence tracker ────────────────────────────
int           diagSeqCount        = 0;      // how many short taps so far (0, 1, 2)
unsigned long diagSeqLastMs       = 0;      // time of last tap/activity in sequence
bool          diagSeqHolding      = false;  // true when final hold is in progress

// Full-screen gauge widgets
static lv_obj_t* full_arc;
static lv_obj_t* full_label_value;
static lv_obj_t* full_label_unit;
static lv_obj_t* full_label_name;
static lv_obj_t* full_peak_dot;
static lv_obj_t* full_label_peak;

static int  currentScreenIdx = 0;
static bool buttonWasDown    = false;
static unsigned long lastButtonTime = 0;

// ── Tick mark point storage ──────────────────────────────────────
static lv_point_t tickPts[TICK_COUNT][2];
static int        tickPtIdx = 0;

// ── Peak line point storage ──────────────────────────────────────
static lv_point_t fullPeakPts[2];

// ════════════════════════════════════════════════════════════════
//  SECTION 5 — SERIAL PARSING, BRIGHTNESS & SCREEN HELPERS
// ════════════════════════════════════════════════════════════════

// ── Apply current brightness based on preset + headlight state ───
// Call from Core 1 only. day/night level is chosen by headlightsOn,
// then scaled by the physical dimmer wheel step (0-100%) if headlights are on.
void applyBrightness() {
  uint8_t level;
  if (headlightsOn) {
    // Scale your chosen night preset level based on the factory dash dimmer wheel.
    // Minimum duty cycle of 5 ensures the gauge remains visible in all lighting configurations.
    uint8_t baseNightLevel = dimNightLevels[currentDimPreset];
    level = (uint16_t)(baseNightLevel * physicalDimmerPct) / 100;
    if (level < 5) level = 5;
  } else {
    level = dimDayLevels[currentDimPreset];
  }
  ledcWrite(BACKLIGHT_PIN, level);
}

// ── Parse one line from Serial2 (called from commsTask, Core 0) ──
// Expected format: "LABEL:value\n"  e.g. "RPM:950.0\n"
void parsePCISerial() {
  static char serialLineBuf[32];
  static int  serialLinePos = 0;

  while (Serial2.available()) {
    char c = (char)Serial2.read();

    // Any byte received means Nano is alive — update timestamp (Atomic write)
    lastDataMs = millis();

    if (c == '\n') {
      // Strip trailing carriage return if present (\r\n line endings from Arduino)
      if (serialLinePos > 0 && serialLineBuf[serialLinePos - 1] == '\r') {
        serialLinePos--;
      }
      serialLineBuf[serialLinePos] = '\0';
      serialLinePos = 0;

      char* colon = strchr(serialLineBuf, ':');
      if (!colon) continue;
      *colon = '\0';
      char* label  = serialLineBuf;
      char* valStr = colon + 1;
      float value  = atof(valStr);

      xSemaphoreTake(dataMutex, portMAX_DELAY);
      if      (strcmp(label, "TEMP")   == 0) pciValues[0] = value;
      else if (strcmp(label, "BOOST")  == 0) pciValues[1] = value;
      else if (strcmp(label, "TPS")    == 0) pciValues[2] = value;
      else if (strcmp(label, "RPM")    == 0) pciValues[3] = value;
      else if (strcmp(label, "SPD")    == 0) pciValues[4] = value;
      else if (strcmp(label, "VOLT")   == 0) pciValues[5] = value;
      else if (strcmp(label, "STATUS") == 0) {
        // STATUS:OK = J1850 frames detected; STATUS:NOBUS = Nano alive but no frames
        busDetected = (strcmp(valStr, "OK") == 0);
      }
      else if (strcmp(label, "HLIGHT") == 0) headlightsOn = (int)value;
      else if (strcmp(label, "DIMMER") == 0) physicalDimmerPct = (int)value;
      else if (strcmp(label, "IAT")    == 0) pciValues[6] = value;
      xSemaphoreGive(dataMutex);

    } else if (serialLinePos < 31) {
      serialLineBuf[serialLinePos++] = c;
    }
  }
}

// ── Core 0 communications task ───────────────────────────────────
// Runs continuously on Core 0 — handles all Serial2 I/O and signal
// state monitoring so Core 1 (LVGL) is never blocked by serial work.
void commsTask(void* param) {
  for (;;) {
    // Drain all available serial data
    parsePCISerial();

    // Check signal state every SIGNAL_CHECK_MS
    static unsigned long lastCheck = 0;
    unsigned long now = millis();
    if (now - lastCheck >= SIGNAL_CHECK_MS) {
      lastCheck = now;

      xSemaphoreTake(dataMutex, portMAX_DELAY);
      bool dataRecent = (now - lastDataMs) < SIGNAL_CHECK_MS;
      bool busOK      = busDetected;
      xSemaphoreGive(dataMutex);

      SignalState newState;
      if (!dataRecent)    newState = SIG_NO_SIGNAL;
      else if (!busOK)    newState = SIG_NO_BUS;
      else                newState = SIG_NORMAL;

      xSemaphoreTake(dataMutex, portMAX_DELAY);
      signalState = newState;
      xSemaphoreGive(dataMutex);
    }

    vTaskDelay(pdMS_TO_TICKS(10));  // yield — keeps Core 0 from starving other tasks
  }
}

// ── Return latest PCI value — all conversion done on Nano side ───
float getRawReading(int idx) {
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  float v = pciValues[idx];
  xSemaphoreGive(dataMutex);
  return v;
}

float convertSensorReading(int idx, float rawValue) {
  (void)idx;
  return rawValue;  // Nano sends ready-to-display values
}

float readSensor(int idx) {
  float raw       = getRawReading(idx);
  float converted = convertSensorReading(idx, raw);
  return constrain(converted, sensors[idx].minVal, sensors[idx].maxVal);
}

// ════════════════════════════════════════════════════════════════
//  SECTION 5b — WARNING & DIM MENU SCREENS
// ════════════════════════════════════════════════════════════════

// ── Helper: styled label ─────────────────────────────────────────
static lv_obj_t* makeLabel(lv_obj_t* scr, const char* text,
                            uint32_t color, const lv_font_t* font,
                            lv_align_t align, int16_t x, int16_t y) {
  lv_obj_t* l = lv_label_create(scr);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
  lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
  lv_obj_align(l, align, x, y);
  return l;
}

// ── NO SIGNAL screen — Nano not talking to ESP32 ─────────────────
void createNoSignalScreen() {
  lv_obj_t* scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG_COLOR), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);

  makeLabel(scr, LV_SYMBOL_WARNING " NO SIGNAL",
            0xFF6600, &lv_font_montserrat_16, LV_ALIGN_TOP_MID, 0, 20);
  makeLabel(scr, "Nano not detected",
            0xDFF0FF, &lv_font_montserrat_12, LV_ALIGN_TOP_MID, 0, 48);
  makeLabel(scr, "CHECK:",
            0xF7B638, &lv_font_montserrat_12, LV_ALIGN_TOP_MID, 0, 70);

  // Wiring checklist
  const char* checks[] = {
    "Nano powered on?",
    "USB disconnected?",
    "Level converter wired?",
    "GPIO16 connected?"
  };
  for (int i = 0; i < 4; i++) {
    makeLabel(scr, checks[i],
              0xADD8E6, &lv_font_montserrat_12, LV_ALIGN_TOP_MID, 0, 88 + i * 16);
  }

  makeLabel(scr, "Hold for brightness",
            0x666666, &lv_font_montserrat_12, LV_ALIGN_BOTTOM_MID, 0, -28);
  makeLabel(scr, "Press to dismiss",
            0x888888, &lv_font_montserrat_12, LV_ALIGN_BOTTOM_MID, 0, -12);
}

// ── NO BUS screen — Nano running but no J1850 frames seen ────────
void createNoBusScreen() {
  lv_obj_t* scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG_COLOR), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);

  makeLabel(scr, LV_SYMBOL_WARNING " NO BUS",
            0xFF6600, &lv_font_montserrat_16, LV_ALIGN_TOP_MID, 0, 20);
  makeLabel(scr, "Nano OK, no PCI data",
            0xDFF0FF, &lv_font_montserrat_12, LV_ALIGN_TOP_MID, 0, 48);
  makeLabel(scr, "CHECK:",
            0xF7B638, &lv_font_montserrat_12, LV_ALIGN_TOP_MID, 0, 70);

  // Wiring checklist
  const char* checks[] = {
    "Key in RUN position?",
    "OBD2 Pin 2 connected?",
    "Transistor circuit ok?",
    "Nano Pin 2 connected?"
  };
  for (int i = 0; i < 4; i++) {
    makeLabel(scr, checks[i],
              0xADD8E6, &lv_font_montserrat_12, LV_ALIGN_TOP_MID, 0, 88 + i * 16);
  }

  makeLabel(scr, "Hold for brightness",
            0x666666, &lv_font_montserrat_12, LV_ALIGN_BOTTOM_MID, 0, -28);
  makeLabel(scr, "Press to dismiss",
            0x888888, &lv_font_montserrat_12, LV_ALIGN_BOTTOM_MID, 0, -12);
}

// ── DIM MENU screen — brightness preset selector ─────────────────
void createDimMenuScreen() {
  lv_obj_t* scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG_COLOR), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);

  makeLabel(scr, "BRIGHTNESS",
            0xDFF0FF, &lv_font_montserrat_14, LV_ALIGN_TOP_MID, 0, 25);

  // Large preset name — stored globally so short press can update it
  dim_menu_label = lv_label_create(scr);
  lv_label_set_text(dim_menu_label, dimPresetNames[currentDimPreset]);
  lv_obj_set_style_text_color(dim_menu_label, sensors[0].color, LV_PART_MAIN);
  lv_obj_set_style_text_font(dim_menu_label, &lv_font_montserrat_48, LV_PART_MAIN);
  lv_obj_align(dim_menu_label, LV_ALIGN_CENTER, 0, -10);

  // Day / Night level info
  char levelStr[32];
  snprintf(levelStr, sizeof(levelStr), "Day: %d  Night: %d",
           dimDayLevels[currentDimPreset], dimNightLevels[currentDimPreset]);
  dim_level_label = lv_label_create(scr);
  lv_label_set_text(dim_level_label, levelStr);
  lv_obj_set_style_text_color(dim_level_label, lv_color_hex(0x888888), LV_PART_MAIN);
  lv_obj_set_style_text_font(dim_level_label, &lv_font_montserrat_12, LV_PART_MAIN);
  lv_obj_align(dim_level_label, LV_ALIGN_CENTER, 0, 42);

  // Selector dots — one per preset
  int totalW = DIM_PRESET_COUNT * 10 - 4;
  for (int i = 0; i < DIM_PRESET_COUNT; i++) {
    lv_obj_t* dot = lv_obj_create(scr);
    lv_obj_set_size(dot, 6, 6);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_border_width(dot, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(dot,
      (i == currentDimPreset) ? sensors[0].color : lv_color_hex(SELECTOR_DOT_COLOR),
      LV_PART_MAIN);
    lv_obj_align(dot, LV_ALIGN_BOTTOM_MID, -totalW/2 + i*10, -28);
  }

  makeLabel(scr, "Press: next  Hold: exit",
            0x666666, &lv_font_montserrat_12, LV_ALIGN_BOTTOM_MID, 0, -10);
}

// ── Enter dim menu from any screen ───────────────────────────────
void enterDimMenu() {
  prevDisplayState  = displayState;
  displayState      = DS_DIM_MENU;
  dimMenuLastActivity = millis();
  lv_obj_clean(lv_scr_act());
  createDimMenuScreen();
}

// ── Exit dim menu — restore previous screen ───────────────────────
void exitDimMenu() {
  displayState = prevDisplayState;
  lv_obj_clean(lv_scr_act());
  switch (prevDisplayState) {
    case DS_NO_SIGNAL: createNoSignalScreen(); break;
    case DS_NO_BUS:    createNoBusScreen();    break;
    default:           createGaugeUI(screens[currentScreenIdx]); break;
  }
}

// ── Handle short button press depending on current display state ──
// ════════════════════════════════════════════════════════════════
//  SECTION 5c — DIAGNOSTIC SCREENS
//  Accessed via short-short-long button sequence.
//  Two screens: sensor values and system health.
//  Both live-update every 500ms.
// ════════════════════════════════════════════════════════════════

// ── Enter / exit diagnostic mode ─────────────────────────────────
void enterDiagMode() {
  prevDisplayState = displayState;
  displayState     = DS_DIAG;
  diagScreen       = 0;
  diagLastUpdate   = 0;   // force immediate first draw
  lv_obj_clean(lv_scr_act());
  createDiagScreen();
}

void exitDiagMode() {
  displayState = prevDisplayState;
  lv_obj_clean(lv_scr_act());
  switch (prevDisplayState) {
    case DS_NO_SIGNAL: createNoSignalScreen(); break;
    case DS_NO_BUS:    createNoBusScreen();    break;
    default:           createGaugeUI(screens[currentScreenIdx]); break;
  }
}

// ── Build diagnostic screen (called on entry and screen switch) ───
void createDiagScreen() {
  lv_obj_t* scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, lv_color_black(), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);
  // Header updated at create time; values updated in updateDiagScreen()
  updateDiagScreen();
}

// ── Live-update diagnostic screen content ────────────────────────
void updateDiagScreen() {
  lv_obj_t* scr = lv_scr_act();
  lv_obj_clean(scr);  // clear and redraw — simple and reliable at 2Hz
  lv_obj_set_style_bg_color(scr, lv_color_black(), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);

  // ── Helper lambda-style: create a white left-aligned label ───
  auto mkLabel = [&](const char* text, int x, int y) {
    lv_obj_t* l = lv_label_create(scr);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_pos(l, x, y);
  };

  char buf[40];

  if (diagScreen == 0) {
    // ── Screen 1: Sensor Values ──────────────────────────────────
    // Title
    lv_obj_t* title = lv_label_create(scr);
    lv_label_set_text(title, "SENSOR VALUES");
    lv_obj_set_style_text_color(title, lv_color_hex(0x1E90FF), LV_PART_MAIN);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

    // Two-column layout — left col x=15, right col x=125
    // Row spacing: 18px, starting y=32
    const int lx = 15, rx = 125, y0 = 32, dy = 18;

    xSemaphoreTake(dataMutex, portMAX_DELAY);
    float rpm   = pciValues[3];
    float spd   = pciValues[4];
    float ect   = pciValues[0];
    float iat   = pciValues[6];
    float boost = pciValues[1];
    float tps   = pciValues[2];
    float volt  = pciValues[5];
    xSemaphoreGive(dataMutex);

    snprintf(buf, sizeof(buf), "RPM: %.0f",   rpm);   mkLabel(buf, lx, y0);
    snprintf(buf, sizeof(buf), "SPD: %.1f",   spd);   mkLabel(buf, rx, y0);
    snprintf(buf, sizeof(buf), "ECT: %.1fF",  ect);   mkLabel(buf, lx, y0+dy);
    snprintf(buf, sizeof(buf), "IAT: %.1fF",  iat);   mkLabel(buf, rx, y0+dy);
    snprintf(buf, sizeof(buf), "BST: %.2f",   boost); mkLabel(buf, lx, y0+dy*2);
    snprintf(buf, sizeof(buf), "TPS: %.1f%%", tps);   mkLabel(buf, rx, y0+dy*2);
    snprintf(buf, sizeof(buf), "VLT: %.2fV",  volt);  mkLabel(buf, lx, y0+dy*3);

    // Dimmer and night mode on same row
    xSemaphoreTake(dataMutex, portMAX_DELAY);
    int dimPct  = physicalDimmerPct;
    int nightMd = headlightsOn;
    xSemaphoreGive(dataMutex);
    snprintf(buf, sizeof(buf), "DIM: %d%%", dimPct);
    mkLabel(buf, rx, y0+dy*3);
    snprintf(buf, sizeof(buf), "NGT: %s", nightMd ? "YES" : "NO");
    mkLabel(buf, lx, y0+dy*4);

    // Signal state
    xSemaphoreTake(dataMutex, portMAX_DELAY);
    SignalState sig = signalState;
    xSemaphoreGive(dataMutex);
    const char* sigStr = (sig == SIG_NORMAL) ? "OK" :
                         (sig == SIG_NO_BUS)  ? "NO BUS" : "NO SIG";
    snprintf(buf, sizeof(buf), "BUS: %s", sigStr);
    mkLabel(buf, rx, y0+dy*4);

  } else {
    // ── Screen 2: System Health ──────────────────────────────────
    lv_obj_t* title = lv_label_create(scr);
    lv_label_set_text(title, "SYSTEM HEALTH");
    lv_obj_set_style_text_color(title, lv_color_hex(0x1E90FF), LV_PART_MAIN);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

    const int lx = 15, y0 = 32, dy = 18;

    // Signal state
    xSemaphoreTake(dataMutex, portMAX_DELAY);
    SignalState sig    = signalState;
    unsigned long age  = millis() - lastDataMs;
    xSemaphoreGive(dataMutex);
    const char* sigStr = (sig == SIG_NORMAL) ? "OK" :
                         (sig == SIG_NO_BUS)  ? "NO BUS" : "NO SIGNAL";
    snprintf(buf, sizeof(buf), "Signal:  %s", sigStr);
    mkLabel(buf, lx, y0);

    // Last data age
    snprintf(buf, sizeof(buf), "Data age: %lums", age);
    mkLabel(buf, lx, y0+dy);

    // Free heap
    snprintf(buf, sizeof(buf), "Heap: %u bytes", (unsigned)esp_get_free_heap_size());
    mkLabel(buf, lx, y0+dy*2);

    // Min free heap ever (useful for spotting memory pressure)
    snprintf(buf, sizeof(buf), "MinHeap: %u", (unsigned)esp_get_minimum_free_heap_size());
    mkLabel(buf, lx, y0+dy*3);

    // Uptime
    unsigned long sec  = millis() / 1000;
    unsigned long mins = sec / 60;
    sec %= 60;
    snprintf(buf, sizeof(buf), "Uptime: %lum %02lus", mins, sec);
    mkLabel(buf, lx, y0+dy*4);

    // Current brightness
    snprintf(buf, sizeof(buf), "Brightness: %d/%d",
             dimDayLevels[currentDimPreset], dimNightLevels[currentDimPreset]);
    mkLabel(buf, lx, y0+dy*5);

    // Dim preset name
    snprintf(buf, sizeof(buf), "Preset: %s", dimPresetNames[currentDimPreset]);
    mkLabel(buf, lx, y0+dy*6);

    // Core 0 / Core 1 indicator
    mkLabel("Core1: LVGL  Core0: Comms", lx, y0+dy*7);
  }

  // Footer — screen indicator and exit hint
  snprintf(buf, sizeof(buf), "[%d/2]  Hold 2s: exit", diagScreen + 1);
  lv_obj_t* footer = lv_label_create(scr);
  lv_label_set_text(footer, buf);
  lv_obj_set_style_text_color(footer, lv_color_hex(0x666666), LV_PART_MAIN);
  lv_obj_set_style_text_font(footer, &lv_font_montserrat_12, LV_PART_MAIN);
  lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, -8);
}

void handleShortPress() {
  switch (displayState) {
    case DS_GAUGE:
      switchToNextScreen();
      break;

    case DS_NO_SIGNAL:
    case DS_NO_BUS:
      warningDismissed = true;
      displayState     = DS_GAUGE;
      lv_obj_clean(lv_scr_act());
      createGaugeUI(screens[currentScreenIdx]);
      break;

    case DS_DIM_MENU:
      currentDimPreset = (currentDimPreset + 1) % DIM_PRESET_COUNT;
      prefs.putInt("dimPreset", currentDimPreset);
      applyBrightness();
      dimMenuLastActivity = millis();
      lv_obj_clean(lv_scr_act());
      createDimMenuScreen();
      break;

    case DS_DIAG:
      // Cycle between the two diagnostic screens
      diagScreen = (diagScreen + 1) % 2;
      lv_obj_clean(lv_scr_act());
      createDiagScreen();
      break;
  }
}

// ════════════════════════════════════════════════════════════════
//  SECTION 6 — LVGL DISPLAY DRIVER
// ════════════════════════════════════════════════════════════════

void my_disp_flush(lv_disp_drv_t* disp, const lv_area_t* area, lv_color_t* color_p) {
  uint32_t w = (area->x2 - area->x1 + 1);
  uint32_t h = (area->y2 - area->y1 + 1);
  tft.startWrite();
  tft.setAddrWindow(area->x1, area->y1, w, h);
  tft.pushColors((uint16_t*)&color_p->full, w * h, true);
  tft.endWrite();
  lv_disp_flush_ready(disp);
}


// ════════════════════════════════════════════════════════════════
//  SECTION 7a — TICK MARK HELPER
// ════════════════════════════════════════════════════════════════

void drawTickMarks(lv_obj_t* scr, int cx, int cy,
                   int count, float startDeg, float sweepDeg,
                   int innerR, int tickLen, lv_color_t color) {
  for (int i = 0; i < count && tickPtIdx < TICK_COUNT; i++) {

    // Space ticks evenly: first tick at startDeg, last at startDeg+sweepDeg
    float angle = startDeg + (sweepDeg / (float)(count - 1)) * (float)i;
    float rad   = angle * (float)PI / 180.0f;
    float cosA  = cosf(rad);
    float sinA  = sinf(rad);

    // Inner point — starts at the inner edge of the arc track (radius 80)
    tickPts[tickPtIdx][0].x = (int16_t)(cx + (float)innerR           * cosA);
    tickPts[tickPtIdx][0].y = (int16_t)(cy + (float)innerR           * sinA);
    // Outer point — extends tickLen px outward across the full arc track (radius 105)
    tickPts[tickPtIdx][1].x = (int16_t)(cx + (float)(innerR+tickLen) * cosA);
    tickPts[tickPtIdx][1].y = (int16_t)(cy + (float)(innerR+tickLen) * sinA);

    lv_obj_t* line = lv_line_create(scr);
    lv_line_set_points(line, tickPts[tickPtIdx], 2);
    lv_obj_set_style_line_color(line, color, LV_PART_MAIN);
    lv_obj_set_style_line_width(line, TICK_WIDTH, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(line, false, LV_PART_MAIN);  // sharp tick ends

    tickPtIdx++;
  }
}


// ════════════════════════════════════════════════════════════════
//  SECTION 7b — PEAK LINE POINT HELPER
// ════════════════════════════════════════════════════════════════

void calcPeakLinePts(float pct, int cx, int cy,
                     float startDeg, float sweepDeg,
                     lv_point_t* pts) {
  float angleDeg = startDeg + pct * sweepDeg;
  float angleRad = angleDeg * (float)PI / 180.0f;
  float cosA     = cosf(angleRad);
  float sinA     = sinf(angleRad);

  pts[0].x = (int16_t)(cx + (float)FULL_PEAK_INNER_R                * cosA);
  pts[0].y = (int16_t)(cy + (float)FULL_PEAK_INNER_R                * sinA);
  pts[1].x = (int16_t)(cx + (float)(FULL_PEAK_INNER_R + FULL_PEAK_LENGTH) * cosA);
  pts[1].y = (int16_t)(cy + (float)(FULL_PEAK_INNER_R + FULL_PEAK_LENGTH) * sinA);
}

// ════════════════════════════════════════════════════════════════
//  SECTION 8 — SINGLE GAUGE CREATION
//  Single-sensor 270° sweep gauge. All your style choices preserved.
// ════════════════════════════════════════════════════════════════

void createGaugeUI(int sensorIdx) {
  SensorConfig& s   = sensors[sensorIdx];
  lv_obj_t* scr = lv_scr_act();
  // Apply offset so arc position is tunable from Custom Settings
  int cx = SCREEN_WIDTH  / 2 + FULL_ARC_OFFSET_X;
  int cy = SCREEN_HEIGHT / 2 + FULL_ARC_OFFSET_Y;

  // Reset tick point index — points array is reused each screen build
  tickPtIdx = 0;

  lv_obj_set_style_bg_color(scr, lv_color_hex(BG_COLOR), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);

  // Gauge track
  lv_obj_t* track = lv_arc_create(scr);
  lv_obj_set_style_opa(track, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_size(track, FULL_ARC_SIZE, FULL_ARC_SIZE);
  lv_obj_set_pos(track, cx - FULL_ARC_SIZE/2, cy - FULL_ARC_SIZE/2);
  lv_arc_set_bg_angles(track, 135, 405); lv_arc_set_value(track, 0);
  lv_obj_remove_style(track, NULL, LV_PART_KNOB);
  lv_obj_clear_flag(track, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(track, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_arc_color(track, lv_color_hex(0x0A1E30), LV_PART_MAIN);
  lv_obj_set_style_arc_width(track, ARC_WIDTH, LV_PART_MAIN);
  lv_obj_set_style_arc_opa(track, LV_OPA_TRANSP, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(track, false, LV_PART_MAIN);    // flat/angular ends

  // Main coloured sweep arc
  full_arc = lv_arc_create(scr);
  lv_obj_set_size(full_arc, FULL_ARC_SIZE, FULL_ARC_SIZE);
  lv_obj_set_pos(full_arc, cx - FULL_ARC_SIZE/2, cy - FULL_ARC_SIZE/2);
  lv_arc_set_range(full_arc, 0, 270);
  // Bidir sensors start with arc collapsed at zero point (270°)
  // Non-bidir sensors start at 0 and grow clockwise from 135°
  if (s.isBidir) {
    lv_arc_set_angles(full_arc, 270, 270);
  } else {
    lv_arc_set_value(full_arc, 0);
  }
  lv_arc_set_bg_angles(full_arc, 135, 405);
  lv_obj_remove_style(full_arc, NULL, LV_PART_KNOB);
  lv_obj_clear_flag(full_arc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(full_arc, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_arc_opa(full_arc, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_arc_color(full_arc, s.color, LV_PART_INDICATOR);
  lv_obj_set_style_arc_width(full_arc, ARC_WIDTH, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(full_arc, false, LV_PART_INDICATOR);

  // Blue radial gradient image — fixed color, clipped to circle
  lv_obj_t* full_img = lv_img_create(scr);
  lv_img_set_src(full_img, &Blue_radial_Gradient);
  lv_obj_center(full_img);
  lv_obj_set_style_radius(full_img, LV_RADIUS_CIRCLE, LV_PART_MAIN);
  lv_obj_set_style_clip_corner(full_img, true, LV_PART_MAIN);

  // Accent ring (152×152, 2px, 80% opacity)
  lv_obj_t* ar = lv_arc_create(scr);
  lv_obj_set_size(ar, 152, 152); lv_obj_center(ar);
  lv_arc_set_bg_angles(ar, 0, 360); lv_arc_set_value(ar, 0);
  lv_obj_remove_style(ar, NULL, LV_PART_KNOB);
  lv_obj_clear_flag(ar, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(ar, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_arc_color(ar, s.color, LV_PART_MAIN);
  lv_obj_set_style_arc_width(ar, FULL_ACCENT_RING_WIDTH, LV_PART_MAIN);
  lv_obj_set_style_arc_opa(ar, LV_OPA_90, LV_PART_MAIN);
  lv_obj_set_style_arc_opa(ar, LV_OPA_TRANSP, LV_PART_INDICATOR);

  // Sensor name
  full_label_name = lv_label_create(scr);
  lv_label_set_text(full_label_name, s.name);
  lv_obj_set_style_text_color(full_label_name, lv_color_hex(0xDFF0FF), LV_PART_MAIN);
  lv_obj_set_style_text_font(full_label_name, &lv_font_montserrat_14, LV_PART_MAIN);
  lv_obj_align(full_label_name, LV_ALIGN_CENTER, 0, -42);

  // Large value
  full_label_value = lv_label_create(scr);
  lv_label_set_text(full_label_value, "--");
  lv_obj_set_style_text_color(full_label_value, lv_color_hex(0xDFF0FF), LV_PART_MAIN);
  lv_obj_set_style_text_font(full_label_value, &lv_font_montserrat_48, LV_PART_MAIN);
  lv_obj_align(full_label_value, LV_ALIGN_CENTER, 0, -4);

  // Unit — for bidir sensors starts blank, set dynamically in updateFullGauge
  full_label_unit = lv_label_create(scr);
  lv_label_set_text(full_label_unit, s.isBidir ? "PSI" : s.unit);
  lv_obj_set_style_text_color(full_label_unit, s.color, LV_PART_MAIN);
  lv_obj_set_style_text_font(full_label_unit, &lv_font_montserrat_16, LV_PART_MAIN);
  lv_obj_align(full_label_unit, LV_ALIGN_CENTER, 0, 34);

  // Peak MAX label
  full_label_peak = lv_label_create(scr);
  lv_label_set_text(full_label_peak, "MAX --");
  lv_obj_set_style_text_color(full_label_peak, lv_color_hex(0xDFF0FF), LV_PART_MAIN);
  lv_obj_set_style_text_font(full_label_peak, &lv_font_montserrat_12, LV_PART_MAIN);
  lv_obj_align(full_label_peak, LV_ALIGN_CENTER, 0, 52);

  // Min/Max arc endpoint labels
  // For bidir sensors show VAC/BST instead of raw numbers
  char minStr[10], maxStr[10];
  if (s.isBidir) {
    snprintf(minStr, sizeof(minStr), "VAC");
    snprintf(maxStr, sizeof(maxStr), "BST");
  } else {
    const char* fmt = (s.maxVal-s.minVal >= 20.f) ? "%.0f" : "%.1f";
    snprintf(minStr, sizeof(minStr), fmt, s.minVal);
    snprintf(maxStr, sizeof(maxStr), fmt, s.maxVal);
  }

  lv_obj_t* lmin = lv_label_create(scr);
  lv_label_set_text(lmin, minStr);
  lv_obj_set_style_text_color(lmin, s.color, LV_PART_MAIN);
  lv_obj_set_style_text_font(lmin, &lv_font_montserrat_12, LV_PART_MAIN);
  lv_obj_align(lmin, LV_ALIGN_BOTTOM_LEFT, 45, -28);

  lv_obj_t* lmax = lv_label_create(scr);
  lv_label_set_text(lmax, maxStr);
  lv_obj_set_style_text_color(lmax, s.color, LV_PART_MAIN);
  lv_obj_set_style_text_font(lmax, &lv_font_montserrat_12, LV_PART_MAIN);
  lv_obj_align(lmax, LV_ALIGN_BOTTOM_RIGHT, -45, -28);

  // For bidir sensors add the actual min/max values just above VAC/BST
  if (s.isBidir) {
    char minValStr[10], maxValStr[10];
    snprintf(minValStr, sizeof(minValStr), "%.0f", fabsf(s.minVal));
    snprintf(maxValStr, sizeof(maxValStr), "%.0f", s.maxVal);

    lv_obj_t* lminVal = lv_label_create(scr);
    lv_label_set_text(lminVal, minValStr);
    lv_obj_set_style_text_color(lminVal, s.color, LV_PART_MAIN);
    lv_obj_set_style_text_font(lminVal, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(lminVal, LV_ALIGN_BOTTOM_LEFT, 60, -42);

    lv_obj_t* lmaxVal = lv_label_create(scr);
    lv_label_set_text(lmaxVal, maxValStr);
    lv_obj_set_style_text_color(lmaxVal, s.color, LV_PART_MAIN);
    lv_obj_set_style_text_font(lmaxVal, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(lmaxVal, LV_ALIGN_BOTTOM_RIGHT, -60, -42);
  }

  // Tick marks — drawn before peak dot so dot renders on top
  drawTickMarks(scr, cx, cy, TICK_COUNT, 135.f, 270.f,
                TICK_INNER_R, TICK_LENGTH, lv_color_hex(TICK_COLOR));

  // Zero marker for bidirectional sensors — bright white line at 270° (12 o'clock)
  // This marks the centre of the arc where vacuum meets boost.
  if (s.isBidir) {
    static lv_point_t zeroPts[2];
    float zeroRad = 270.f * (float)PI / 180.f;
    zeroPts[0].x = (int16_t)(cx + (float)TICK_INNER_R               * cosf(zeroRad));
    zeroPts[0].y = (int16_t)(cy + (float)TICK_INNER_R               * sinf(zeroRad));
    zeroPts[1].x = (int16_t)(cx + (float)(TICK_INNER_R + TICK_LENGTH) * cosf(zeroRad));
    zeroPts[1].y = (int16_t)(cy + (float)(TICK_INNER_R + TICK_LENGTH) * sinf(zeroRad));
    lv_obj_t* zeroLine = lv_line_create(scr);
    lv_line_set_points(zeroLine, zeroPts, 2);
    lv_obj_set_style_line_color(zeroLine, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_line_width(zeroLine, BIDIR_ZERO_LINE_WIDTH, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(zeroLine, false, LV_PART_MAIN);

    // "0" label at the zero marker
    lv_obj_t* zeroLabel = lv_label_create(scr);
    lv_label_set_text(zeroLabel, "0");
    lv_obj_set_style_text_color(zeroLabel, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_font(zeroLabel, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(zeroLabel, LV_ALIGN_TOP_MID, 0, 45);
  }

  // Peak hold line (created last → renders on top of arc and ticks)
  // Spans full arc track width at the peak angle, 2px wide, red.
  full_peak_dot = lv_line_create(scr);
  lv_obj_set_style_line_color(full_peak_dot, lv_color_hex(PEAK_LINE_COLOR), LV_PART_MAIN);
  lv_obj_set_style_line_width(full_peak_dot, PEAK_LINE_WIDTH, LV_PART_MAIN);
  lv_obj_set_style_line_rounded(full_peak_dot, false, LV_PART_MAIN);
  {
    float ip = constrain((peakValues[sensorIdx]-s.minVal)/(s.maxVal-s.minVal), 0.f, 1.f);
    calcPeakLinePts(ip, cx, cy, 135.f, 270.f, fullPeakPts);
    lv_line_set_points(full_peak_dot, fullPeakPts, 2);
  }

  // Screen selector dots
  int totalW = SCREEN_COUNT * 10 - 4;
  for (int i = 0; i < SCREEN_COUNT; i++) {
    lv_obj_t* dot = lv_obj_create(scr);
    lv_obj_set_size(dot, 6, 6);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_border_width(dot, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(dot,
      (i == currentScreenIdx) ? s.color : lv_color_hex(SELECTOR_DOT_COLOR), LV_PART_MAIN);
    lv_obj_align(dot, LV_ALIGN_BOTTOM_MID, -totalW/2 + i*10, -10);
  }
}


// ════════════════════════════════════════════════════════════════
//  SECTION 11 — FULL GAUGE UPDATE  (~20 Hz)
// ════════════════════════════════════════════════════════════════

void updateFullGauge(int sensorIdx) {
  SensorConfig& s  = sensors[sensorIdx];
  int cx = SCREEN_WIDTH  / 2 + FULL_ARC_OFFSET_X;
  int cy = SCREEN_HEIGHT / 2 + FULL_ARC_OFFSET_Y;

  const float alpha = SMOOTHING_ALPHA;
  displayValues[sensorIdx] = displayValues[sensorIdx] * (1.f - alpha)
                            + readSensor(sensorIdx)   * alpha;
  float dv  = displayValues[sensorIdx];
  float pct = constrain((dv - s.minVal) / (s.maxVal - s.minVal), 0.f, 1.f);

  if (s.isBidir) {
    // Arc sweeps from zero point (270°) outward in either direction.
    // Positive (boost): sweeps clockwise  270° → up to 405°
    // Negative (vacuum): sweeps counter-clockwise 270° → down to 135°
    float halfRange = (s.maxVal - s.minVal) / 2.f; // 30
    if (dv >= 0.f) {
      // Boost — grow clockwise from 270
      float boostPct = dv / s.maxVal;  // 0.0–1.0 of positive half
      int   endAngle = (int)(270.f + boostPct * 135.f);
      lv_arc_set_angles(full_arc, 270, endAngle);
    } else {
      // Vacuum — grow counter-clockwise from 270
      float vacPct   = fabsf(dv) / fabsf(s.minVal);  // 0.0–1.0 of negative half
      int   startAngle = (int)(270.f - vacPct * 135.f);
      lv_arc_set_angles(full_arc, startAngle, 270);
    }
  } else {
    lv_arc_set_value(full_arc, (int)(pct * 270.f));
  }

  // ── Value label — bidir sensors show converted value + dynamic unit ──
  if (s.isBidir) {
    if (dv >= 0.f) {
      // Positive = boost in PSI
      char valStr[16];
      snprintf(valStr, sizeof(valStr), "%.1f", dv);
      lv_label_set_text(full_label_value, valStr);
      lv_label_set_text(full_label_unit, "PSI");
    } else {
      // Negative = vacuum — convert PSI to inHg (1 PSI = 2.036 inHg)
      float inHg = fabsf(dv) * 2.036f;
      char valStr[16];
      snprintf(valStr, sizeof(valStr), "%.1f", inHg);
      lv_label_set_text(full_label_value, valStr);
      lv_label_set_text(full_label_unit, "inHg");
    }
  } else {
    char valStr[16];
    snprintf(valStr, sizeof(valStr), (s.maxVal - s.minVal < 20.f) ? "%.1f" : "%.0f", dv);
    lv_label_set_text(full_label_value, valStr);
  }

  // ── Arc and warning colours ──────────────────────────────────────
  // lowWarn=true  → warn when value falls BELOW threshold (e.g. voltage)
  // lowWarn=false → warn when value rises ABOVE threshold (e.g. temp, boost)
  lv_color_t c;
  if (s.lowWarn) {
    if      (dv > s.warnVal)   c = s.color;
    else if (dv > s.dangerVal) c = lv_color_hex(WARN_COLOR);
    else                       c = lv_color_hex(DANGER_COLOR);
  } else {
    if      (dv < s.warnVal)   c = s.color;
    else if (dv < s.dangerVal) c = lv_color_hex(WARN_COLOR);
    else                       c = lv_color_hex(DANGER_COLOR);
  }
  lv_obj_set_style_arc_color(full_arc, c, LV_PART_INDICATOR);

  // ── Peak hold ────────────────────────────────────────────────────
  if (dv > peakValues[sensorIdx]) {
    peakValues[sensorIdx] = dv;
    if (s.isBidir) {
      // Peak line tracks from zero point outward — same direction as arc
      float boostPct = dv >= 0.f
        ? dv / s.maxVal                      // positive half
        : fabsf(dv) / fabsf(s.minVal);       // negative half (also tracked as peak)
      float peakAngle = dv >= 0.f
        ? 270.f + boostPct * 135.f           // clockwise from 270
        : 270.f - boostPct * 135.f;          // counter-clockwise from 270
      calcPeakLinePts(0.f, cx, cy, peakAngle, 0.f, fullPeakPts);
    } else {
      float pp = constrain((dv - s.minVal) / (s.maxVal - s.minVal), 0.f, 1.f);
      calcPeakLinePts(pp, cx, cy, 135.f, 270.f, fullPeakPts);
    }
    lv_line_set_points(full_peak_dot, fullPeakPts, 2);
    char ps[20];
    if (s.isBidir && dv >= 0.f)
      snprintf(ps, sizeof(ps), "MAX %.1f PSI", dv);
    else if (s.isBidir)
      snprintf(ps, sizeof(ps), "MAX %.1f inHg", fabsf(dv) * 2.036f);
    else
      snprintf(ps, sizeof(ps), (s.maxVal - s.minVal < 20.f) ? "MAX %.1f" : "MAX %.0f", dv);
    lv_label_set_text(full_label_peak, ps);
  }
}


// ════════════════════════════════════════════════════════════════
//  SECTION 13 — SCREEN SWITCHING
// ════════════════════════════════════════════════════════════════

void switchToNextScreen() {
  currentScreenIdx = (currentScreenIdx + 1) % SCREEN_COUNT;
  prefs.putInt("lastScreen", currentScreenIdx);  // persist across power cycles
  int sensorIdx    = screens[currentScreenIdx];

  peakValues[sensorIdx] = sensors[sensorIdx].minVal;

  lv_obj_clean(lv_scr_act());
  createGaugeUI(sensorIdx);
}

// ════════════════════════════════════════════════════════════════
//  SECTION 14 — STARTUP ANIMATION
// ════════════════════════════════════════════════════════════════

// LVGL anim setter — moves the arc indicator value
static void setArcValue(void* obj, int32_t val) {
  lv_arc_set_value((lv_obj_t*)obj, (int16_t)val);
}

// LVGL anim setter — sets object opacity
static void setOpaValue(void* obj, int32_t val) {
  lv_obj_set_style_opa((lv_obj_t*)obj, (lv_opa_t)val, LV_PART_MAIN);
}

// Runs LVGL tick loop for the given duration (ms)
static void tickFor(uint32_t durationMs) {
  uint32_t start = millis();
  uint32_t prev  = start;
  while (millis() - start < durationMs) {
    uint32_t now = millis();
    lv_tick_inc(now - prev);  // advance LVGL internal clock
    prev = now;
    lv_timer_handler();       // process animations and redraws
  }
}

void runStartupAnimation() {
  lv_obj_t* scr = lv_scr_act();

  // ── Background ──────────────────────────────────────────────────
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG_COLOR), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);

  // ── Logo image — starts fully transparent ──────────────────────
  lv_obj_t* title = lv_img_create(scr);
  lv_img_set_src(title, &yellow_srt4_Logo);
  lv_obj_set_style_opa(title, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_center(title);

  // ── Stage 1: Title fade-in (1000ms) ────────────────────────────
  lv_anim_t a1;
  lv_anim_init(&a1);
  lv_anim_set_var(&a1, title);
  lv_anim_set_exec_cb(&a1, setOpaValue);
  lv_anim_set_values(&a1, LV_OPA_TRANSP, LV_OPA_COVER);
  lv_anim_set_time(&a1, 1000);
  lv_anim_set_path_cb(&a1, lv_anim_path_ease_in_out);
  lv_anim_start(&a1);
  tickFor(1000);

  // ── Stage 2: Pause (1000ms) ─────────────────────────────────────
  tickFor(2000);

  // ── Stage 3: Title fade-out (800ms) ────────────────────────────
  lv_anim_t a3;
  lv_anim_init(&a3);
  lv_anim_set_var(&a3, title);
  lv_anim_set_exec_cb(&a3, setOpaValue);
  lv_anim_set_values(&a3, LV_OPA_COVER, LV_OPA_TRANSP);
  lv_anim_set_time(&a3, 800);
  lv_anim_set_path_cb(&a3, lv_anim_path_ease_in_out);
  lv_anim_start(&a3);
  tickFor(1000);

  // ── Stage 4: Full gauge fade in (800ms) ─────────────────────────
  // Arc track — starts invisible
  lv_obj_t* track = lv_arc_create(scr);
  lv_obj_set_size(track, FULL_ARC_SIZE, FULL_ARC_SIZE); lv_obj_center(track);
  lv_arc_set_bg_angles(track, 135, 405); lv_arc_set_value(track, 0);
  lv_obj_remove_style(track, NULL, LV_PART_KNOB);
  lv_obj_clear_flag(track, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(track, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_arc_color(track, lv_color_hex(0x0A1E30), LV_PART_MAIN);
  lv_obj_set_style_arc_width(track, ARC_WIDTH, LV_PART_MAIN);
  lv_obj_set_style_arc_opa(track, LV_OPA_TRANSP, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(track, false, LV_PART_MAIN);
  lv_obj_set_style_opa(track, LV_OPA_TRANSP, LV_PART_MAIN);

  // Sweep arc — starts at 0, animated in stage 5
  lv_obj_t* sweepArc = lv_arc_create(scr);
  lv_obj_set_size(sweepArc, FULL_ARC_SIZE, FULL_ARC_SIZE); lv_obj_center(sweepArc);
  lv_arc_set_range(sweepArc, 0, 270); lv_arc_set_value(sweepArc, 0);
  lv_arc_set_bg_angles(sweepArc, 135, 405);
  lv_obj_remove_style(sweepArc, NULL, LV_PART_KNOB);
  lv_obj_clear_flag(sweepArc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(sweepArc, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_arc_opa(sweepArc, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_arc_color(sweepArc, sensors[0].color, LV_PART_INDICATOR);
  lv_obj_set_style_arc_width(sweepArc, ARC_WIDTH, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(sweepArc, false, LV_PART_INDICATOR);
  lv_obj_set_style_opa(sweepArc, LV_OPA_TRANSP, LV_PART_MAIN);

  // Centre circle image — starts invisible
  lv_obj_t* circle = lv_img_create(scr);
  lv_img_set_src(circle, &Blue_radial_Gradient);
  lv_obj_center(circle);
  lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, LV_PART_MAIN);
  lv_obj_set_style_clip_corner(circle, true, LV_PART_MAIN);
  lv_obj_set_style_opa(circle, LV_OPA_TRANSP, LV_PART_MAIN);

  // Accent ring — starts invisible
  lv_obj_t* acRing = lv_arc_create(scr);
  lv_obj_set_size(acRing, 152, 152); lv_obj_center(acRing);
  lv_arc_set_bg_angles(acRing, 0, 360); lv_arc_set_value(acRing, 0);
  lv_obj_remove_style(acRing, NULL, LV_PART_KNOB);
  lv_obj_clear_flag(acRing, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(acRing, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_arc_color(acRing, sensors[0].color, LV_PART_MAIN);
  lv_obj_set_style_arc_width(acRing, 2, LV_PART_MAIN);
  lv_obj_set_style_arc_opa(acRing, LV_OPA_TRANSP, LV_PART_INDICATOR);
  lv_obj_set_style_opa(acRing, LV_OPA_TRANSP, LV_PART_MAIN);

  // Fade track, circle and accent ring in — sweep arc stays hidden
  lv_obj_t* fadeTargets[] = { track, circle, acRing };
  for (int i = 0; i < 3; i++) {
    lv_anim_t af;
    lv_anim_init(&af);
    lv_anim_set_var(&af, fadeTargets[i]);
    lv_anim_set_exec_cb(&af, setOpaValue);
    lv_anim_set_values(&af, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_time(&af, 1000);
    lv_anim_set_path_cb(&af, lv_anim_path_ease_in_out);
    lv_anim_start(&af);
  }
  tickFor(1000);

  // ── Stage 5: Arc sweep out (1000ms) then back (1000ms) ──────────
  // Make sweep arc visible now that gauge is fully faded in
  lv_obj_set_style_opa(sweepArc, LV_OPA_COVER, LV_PART_MAIN);

  // "CALIBRATING" label — visible during sweep, cleared with screen after
  lv_obj_t* calLabel = lv_label_create(scr);
  lv_label_set_text(calLabel, "CALIBRATING...");
  lv_obj_set_style_text_font(calLabel, &lv_font_montserrat_12, LV_PART_MAIN);
  lv_obj_set_style_text_color(calLabel, lv_color_hex(0xDFF0FF), LV_PART_MAIN);
  lv_obj_align(calLabel, LV_ALIGN_CENTER, 0, 0);
  lv_anim_t a5;
  lv_anim_init(&a5);
  lv_anim_set_var(&a5, sweepArc);
  lv_anim_set_exec_cb(&a5, setArcValue);
  lv_anim_set_values(&a5, 0, 270);
  lv_anim_set_time(&a5, 2000);
  lv_anim_set_playback_time(&a5, 800);
  lv_anim_set_path_cb(&a5, lv_anim_path_ease_in_out);
  lv_anim_start(&a5);
  tickFor(3500);

  // ── Transition: check signal state and load appropriate screen ──
  lv_obj_clean(scr);
  lastButtonTime = millis();

  // Read signal state established during animation (Core 0 has had
  // ~4 seconds to receive heartbeats from the Nano)
  xSemaphoreTake(dataMutex, portMAX_DELAY);
  SignalState initSig = signalState;
  xSemaphoreGive(dataMutex);

  if (initSig == SIG_NO_BUS) {
    displayState = DS_NO_BUS;
    createNoBusScreen();
  } else if (initSig == SIG_NO_SIGNAL) {
    displayState = DS_NO_SIGNAL;
    createNoSignalScreen();
  } else {
    displayState = DS_GAUGE;
    createGaugeUI(screens[currentScreenIdx]);  // restore last viewed screen
  }
}


void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_PIN, INPUT_PULLDOWN);  // external pulldown — button connects to 3.3V

  // ── Create FreeRTOS mutex — protects shared data between cores ──
  dataMutex = xSemaphoreCreateMutex();

  // ── NVS — load saved dim preset (defaults to 0=FULL) ────────────
  prefs.begin("gauge", false);
  currentDimPreset = prefs.getInt("dimPreset", 0);
  currentDimPreset = constrain(currentDimPreset, 0, DIM_PRESET_COUNT - 1);
  currentScreenIdx = prefs.getInt("lastScreen", 0);
  currentScreenIdx = constrain(currentScreenIdx, 0, SCREEN_COUNT - 1);

  // ── Serial2 — receives PCI bus values from Nano ──────────────────
  Serial2.begin(PCI_BAUD, SERIAL_8N1, PCI_SERIAL_RX, PCI_SERIAL_TX);

  // ── Backlight PWM — starts at saved preset day brightness ────────
  ledcAttach(BACKLIGHT_PIN, BACKLIGHT_FREQ, BACKLIGHT_RES);
  ledcWrite(BACKLIGHT_PIN, dimDayLevels[currentDimPreset]);

  // ── Initialise pciValues and display arrays to sensor minimums ───
  for (int i = 0; i < SENSOR_COUNT && i < MAX_SENSORS; i++) {
    pciValues[i]      = sensors[i].minVal;
    displayValues[i]  = sensors[i].minVal;
    peakValues[i]     = sensors[i].minVal;
  }

  // ── Start comms task on Core 0 ───────────────────────────────────
  // Handles all Serial2 I/O and signal monitoring independently of
  // the display loop on Core 1 — no rendering delays from serial work.
  xTaskCreatePinnedToCore(
    commsTask,    // task function
    "commsTask",  // name for debugging
    4096,         // stack size (bytes)
    nullptr,      // parameter
    1,            // priority
    nullptr,      // task handle (not needed)
    0             // Core 0
  );

  tft.begin();
  tft.setRotation(0);
  tft.fillScreen(TFT_BLACK);

  lv_init();
  lv_disp_draw_buf_init(&draw_buf, lv_buf, NULL, LV_BUF_LINES);
  static lv_disp_drv_t disp_drv;
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res  = SCREEN_WIDTH;
  disp_drv.ver_res  = SCREEN_HEIGHT;
  disp_drv.flush_cb = my_disp_flush;
  disp_drv.draw_buf = &draw_buf;
  lv_disp_drv_register(&disp_drv);

  // Run startup animation — decides which screen to show when done
  runStartupAnimation();
}


// ════════════════════════════════════════════════════════════════
//  SECTION 16 — MAIN LOOP  (Core 1 — display & button only)
//  Serial parsing and signal monitoring run on Core 0 (commsTask).
//  This loop handles LVGL rendering, button input, and state transitions.
// ════════════════════════════════════════════════════════════════

void loop() {
  static unsigned long lastTick   = 0;
  static unsigned long lastUpdate = 0;
  static unsigned long lastSigCheck = 0;
  static int           lastHeadlights = -1;  // detect headlight state changes
  static int           lastDimmerVal  = -1;  // detect interior dimmer changes
  unsigned long now = millis();

  // ── LVGL tick and render ─────────────────────────────────────────
  lv_tick_inc(now - lastTick);
  lastTick = now;
  lv_timer_handler();

  // ── Apply brightness if headlight or physical dimmer state changed ──
  int curHeadlights = headlightsOn;     // volatile read
  int curDimmerVal  = physicalDimmerPct; // volatile read
  
  if (curHeadlights != lastHeadlights || (curHeadlights == 1 && curDimmerVal != lastDimmerVal)) {
    lastHeadlights = curHeadlights;
    lastDimmerVal  = curDimmerVal;
    applyBrightness();
  }

  // ── Signal state monitoring — auto-show/dismiss warning screens ──
  // Checks every second for fast auto-dismiss when signal recovers
  if (now - lastSigCheck >= 1000 && displayState != DS_DIM_MENU && displayState != DS_DIAG) {
    lastSigCheck = now;

    xSemaphoreTake(dataMutex, portMAX_DELAY);
    SignalState curSig = signalState;
    xSemaphoreGive(dataMutex);

    if (displayState == DS_GAUGE) {
      // Signal dropped while showing gauge — show warning screen
      if (curSig != SIG_NORMAL && !warningDismissed) {
        lv_obj_clean(lv_scr_act());
        if (curSig == SIG_NO_BUS) {
          displayState = DS_NO_BUS;
          createNoBusScreen();
        } else {
          displayState = DS_NO_SIGNAL;
          createNoSignalScreen();
        }
      }
    } else if (displayState == DS_NO_SIGNAL || displayState == DS_NO_BUS) {
      // Signal recovered — auto-dismiss warning and return to gauge
      if (curSig == SIG_NORMAL) {
        warningDismissed = false;  // clear so future drops will show the warning again
        displayState = DS_GAUGE;
        lv_obj_clean(lv_scr_act());
        createGaugeUI(screens[currentScreenIdx]);
      }
      // Signal changed type (e.g. NO_SIGNAL → NO_BUS) — switch screens
      else if (curSig == SIG_NO_BUS && displayState == DS_NO_SIGNAL) {
        displayState = DS_NO_BUS;
        lv_obj_clean(lv_scr_act());
        createNoBusScreen();
      } else if (curSig == SIG_NO_SIGNAL && displayState == DS_NO_BUS) {
        displayState = DS_NO_SIGNAL;
        lv_obj_clean(lv_scr_act());
        createNoSignalScreen();
      }
    }
  }

  // ── Auto-exit dim menu after inactivity timeout ──────────────────
  if (displayState == DS_DIM_MENU && (now - dimMenuLastActivity >= DIM_MENU_TIMEOUT)) {
    exitDimMenu();
  }

  // ── Button handling — short press, hold, and diag sequence ──────
  bool buttonDown = (digitalRead(BUTTON_PIN) == HIGH);

  if (buttonDown && !buttonWasDown) {
    // Fresh press
    buttonDownTime   = now;
    holdHandled      = false;
    diagSeqHolding   = false;
    if (displayState == DS_DIM_MENU) dimMenuLastActivity = now;

    // ── Sequence tracker — short-short-long for diagnostic entry ──
    // Only track sequence from gauge and warning screens
    bool seqEligible = (displayState == DS_GAUGE ||
                        displayState == DS_NO_SIGNAL ||
                        displayState == DS_NO_BUS);
    if (seqEligible) {
      // Reset sequence if too much time has passed since last press
      if (diagSeqCount > 0 && (now - diagSeqLastMs) > DIAG_SEQ_RESET_MS) {
        diagSeqCount = 0;
      }
      diagSeqLastMs = now;
    }
  }

  if (buttonDown && !holdHandled) {
    unsigned long heldMs = now - buttonDownTime;

    // ── Check for diagnostic sequence final hold (short-short-HOLD) ──
    bool seqEligible = (displayState == DS_GAUGE ||
                        displayState == DS_NO_SIGNAL ||
                        displayState == DS_NO_BUS);
    if (seqEligible && diagSeqCount == 2 && heldMs >= DIAG_HOLD_MIN_MS && !diagSeqHolding) {
      diagSeqHolding = true;
      holdHandled    = true;
      diagSeqCount   = 0;
      enterDiagMode();
    }
    // ── Normal hold — enter dim menu or exit diagnostic ───────────
    else if (heldMs >= HOLD_TIME_MS && !diagSeqHolding) {
      holdHandled    = true;
      lastButtonTime = now;
      diagSeqCount   = 0;
      if (displayState == DS_DIAG) {
        exitDiagMode();
      } else if (displayState == DS_DIM_MENU) {
        exitDimMenu();
      } else if (displayState == DS_GAUGE) {
        enterDimMenu();
      }
    }

    // ── Visual hold feedback in dim menu ─────────────────────────
    if (displayState == DS_DIM_MENU && dim_menu_label != nullptr) {
      uint32_t elapsed = now - buttonDownTime;
      uint8_t t = (uint8_t)min(255UL, elapsed * 255UL / HOLD_TIME_MS);
      lv_obj_set_style_text_color(dim_menu_label,
        lv_color_mix(lv_color_white(), sensors[0].color, t),
        LV_PART_MAIN);
    }
  }

  if (!buttonDown && buttonWasDown && !holdHandled) {
    // Short press released — fire if debounced
    if (now - buttonDownTime >= DEBOUNCE_MS) {
      lastButtonTime = now;

      // Track sequence taps (short-short before the final hold)
      bool seqEligible = (displayState == DS_GAUGE ||
                          displayState == DS_NO_SIGNAL ||
                          displayState == DS_NO_BUS);
      if (seqEligible && now - buttonDownTime < DIAG_TAP_MAX_MS) {
        if (diagSeqCount < 2) {
          diagSeqCount++;
          diagSeqLastMs = now;
          // Still fire the normal short press action (cycles gauge screen)
          handleShortPress();
        }
      } else {
        // Normal short press — reset sequence
        diagSeqCount = 0;
        handleShortPress();
      }
    }
  }

  // Reset dim menu label color on release
  if (!buttonDown && buttonWasDown && displayState == DS_DIM_MENU && dim_menu_label != nullptr) {
    lv_obj_set_style_text_color(dim_menu_label, sensors[0].color, LV_PART_MAIN);
  }

  // Reset sequence if 800ms passes with no button activity
  if (diagSeqCount > 0 && !buttonDown && (now - diagSeqLastMs) > DIAG_SEQ_RESET_MS) {
    diagSeqCount = 0;
  }

  buttonWasDown = buttonDown;

  // ── Gauge update at 20Hz — only when showing gauge screen ────────
  if (displayState == DS_GAUGE && (now - lastUpdate >= 50)) {
    lastUpdate = now;
    updateFullGauge(screens[currentScreenIdx]);
  }

  // ── Diagnostic live update at 2Hz (every 500ms) ──────────────────
  if (displayState == DS_DIAG && (now - diagLastUpdate >= 500)) {
    diagLastUpdate = now;
    updateDiagScreen();
  }
}
