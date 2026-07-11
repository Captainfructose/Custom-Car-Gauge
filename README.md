# Custom-Car-Gauge

A custom digital gauge pod for a Dodge SRT-4 that passively reads the J1850 VPW PCI bus and displays real-time vehicle data on a round 240×240 GC9A01 LCD display powered by an ESP32 and LVGL v8.

> **Note:** Images coming soon!

---

## Features

- **Live sensor display** — RPM, boost/vacuum, coolant temp, intake air temp, throttle position, vehicle speed, and battery voltage
- **Bidirectional boost gauge** — displays both boost (PSI) and vacuum (inHg) on a single arc
- **Auto-dimming** — syncs brightness to the factory dash dimmer knob position and day/night mode
- **Manual brightness presets** — FULL / MED / DIM / DARK, saved across power cycles
- **Last screen memory** — boots back to the last gauge screen you were viewing
- **No Signal / No Bus screens** — clear diagnostic messages with wiring checklists when communication is lost
- **Built-in diagnostic mode** — short-short-hold button sequence shows live sensor values and system health
- **Dual core ESP32** — serial parsing on Core 0, LVGL rendering on Core 1 for smooth 20Hz display
- **Passive bus reading** — reads the J1850 VPW PCI bus without modifying any vehicle wiring

---

## Hardware

| Component | Part | Notes |
|---|---|---|
| Microcontroller (display) | ESP32 DevKit | Main display controller |
| Microcontroller (bus reader) | Arduino Nano (ATmega328P) | J1850 VPW bus decoder |
| Display | GC9A01 Round 240×240 LCD | SPI interface |
| Level converter | YF08E (TXS0108E) | Bidirectional 5V↔3.3V |
| Transistor | 2N2222A NPN | J1850 bus interface circuit |
| Resistor | 1kΩ | Transistor base |
| Resistor | 10kΩ | Transistor collector pull-up |
| Button | Momentary tactile | Single button UI |
| Connector | OBD2 male plug | Vehicle DLC interface |

---

## Wiring

### J1850 Transistor Circuit (Nano side)
```
OBD2 Pin 2 → 1kΩ → 2N2222A Base
                    2N2222A Collector → 10kΩ → 5V
                    2N2222A Collector → Nano Pin 2
                    2N2222A Emitter  → GND (OBD2 Pin 4/5)
```

### Level Converter (Nano → ESP32)
```
Nano Pin 1 (TX) → YF08E B1 → YF08E A1 → ESP32 GPIO25
YF08E VCCA = ESP32 3.3V
YF08E VCCB = Nano 5V
YF08E OE   = VCCA (3.3V)
```

### ESP32 Display Pins (TFT_eSPI User_Setup.h)
```
GPIO16 = TFT_DC    ← Do NOT use for Serial2!
GPIO18 = TFT_SCLK
GPIO19 = TFT_MISO
GPIO21 = TFT_CS
GPIO22 = Backlight (PWM)
GPIO23 = TFT_MOSI
GPIO25 = PCI_SERIAL_RX (from Nano via level converter)
GPIO5  = Button (external pulldown, wired to 3.3V)
```

---

## Software Setup

### Libraries Required

| Library | Version | Platform |
|---|---|---|
| [lvgl](https://github.com/lvgl/lvgl) | **v8.3.11** (NOT v9) | ESP32 |
| [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) | Latest | ESP32 |
| [J1850-VPW-Arduino](https://github.com/matafonoff/J1850-VPW-Arduino-Transceiver-Library) | Latest | Arduino Nano |
| Preferences | Built-in | ESP32 |

### LVGL Configuration (lv_conf.h)

Copy `lv_conf_template.h` from the lvgl library folder to `Documents/Arduino/libraries/` and rename it `lv_conf.h`. Then enable:

```c
#if 1  // Change from 0 to 1

#define LV_FONT_MONTSERRAT_12  1
#define LV_FONT_MONTSERRAT_14  1
#define LV_FONT_MONTSERRAT_16  1
#define LV_FONT_MONTSERRAT_48  1
#define LV_DRAW_COMPLEX        1
```

### Files

| File | Description |
|---|---|
| `futuristic_gauge.ino` | ESP32 gauge display — upload to ESP32 |
| `pci_bridge.ino` | Arduino Nano bus reader — upload to Nano |
| `SRT-4_J1850_PIDs.xlsx` | Complete decoded PCI bus PID reference |
| `SRT4_Gauge_Pod_Documentation.docx` | Full project documentation |

---

## Usage

### Button Controls

| Action | Result |
|---|---|
| Short press | Cycle to next gauge screen |
| Hold 2s | Enter brightness menu |
| Short press (brightness menu) | Cycle preset (FULL/MED/DIM/DARK) |
| Hold 2s (brightness menu) | Exit brightness menu |
| Short-short-hold* | Enter diagnostic mode |
| Hold 2s (diagnostic mode) | Exit diagnostic mode |

*Two taps under 400ms each, then hold 1+ seconds, within an 800ms window.

### Gauge Screens

| Screen | Sensor | Range |
|---|---|---|
| 0 | Coolant Temp | 32–260°F |
| 1 | Boost / Vacuum | ±20 PSI |
| 2 | Throttle Position | 0–100% |
| 3 | Engine RPM | 0–7000 |
| 4 | Vehicle Speed | 0–120 MPH |
| 5 | Battery Voltage | 10–16V |
| 6 | Intake Air Temp | 32–200°F |

---

## SRT-4 J1850 PCI Bus PIDs

A selection of confirmed decoded PIDs. See `SRT-4_J1850_PIDs.xlsx` for the full reference.

| Msg ID | Byte(s) | Data | Formula |
|---|---|---|---|
| 0x10 | B0-B1 | Engine RPM | `((B0×256)+B1) / 4.0` |
| 0x10 | B2-B3 | Vehicle Speed | `((B2×256)+B3) / 207.557` |
| 0x10 | B4 | MAP / Boost | `(B4-100) × 0.145038` PSI |
| 0x1A | B0 | Throttle Position | `B0 × 0.7352` % |
| 0x35 | B1 | Brake Pedal | `(B1 & 0x04) == 0x04` |
| 0x60 | B0 | Dash Dimmer | `B0 / 255 × 100` % |
| 0x60 | B1 | Day/Night Mode | bit7: 0=night, 1=day |
| 0xA5 | B1 | Fuel Level | `B1` (direct %, no formula!) |
| 0xC0 | B0 | Battery Voltage | `B0 × 0.0625` V |
| 0xC0 | B2 | Coolant Temp | `(B2-40) × 1.8 + 32` °F |
| 0xC0 | B3 | Intake Air Temp | `(B3-40) × 1.8 + 32` °F |

---

## Diagnostic Mode

Access by pressing the button twice quickly then holding (short-short-hold sequence).

**Screen 1 — Sensor Values:** All live decoded values, dimmer %, night mode, bus state.

**Screen 2 — System Health:** Signal state, last data age, free heap memory, uptime, brightness levels.

Both screens update every 500ms. Short press toggles between screens. Hold 2s to exit.

---

## Troubleshooting

See the full troubleshooting guide in `SRT4_Gauge_Pod_Documentation.docx`. Quick reference:

- **NO SIGNAL screen** — Check Nano power, USB disconnected, level converter wiring, GPIO25
- **NO BUS screen** — Check key in RUN position, OBD2 Pin 2, transistor circuit, Nano Pin 2
- **Wrong values** — Verify buf[] byte indices; ECT is buf[3] not buf[2] (buf[2] = engine running flag)
- **Compilation error** — Ensure LVGL v8.3.x is installed, not v9

---

## Roadmap

- [ ] Gear indicator (calculate from RPM/speed ratio using T850 ratios)
- [ ] Fuel level gauge (0xA5 B1 — direct % from PCM, ready to display)
- [ ] WiFi settings page for adjusting thresholds without reflashing
- [ ] Engine load gauge (0x5D B4 confirmed: `B4 × 0.1162`)
- [ ] More PIDs — fuel trim, O2 sensor, AC status, ignition timing

---

## Acknowledgements

- [matafonoff/J1850-VPW-Arduino-Transceiver-Library](https://github.com/matafonoff/J1850-VPW-Arduino-Transceiver-Library) — J1850 VPW Arduino library used on the Nano for reading the SRT-4 PCI bus
- [lvgl/lvgl](https://github.com/lvgl/lvgl) — LVGL graphics library
- [Bodmer/TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) — TFT display driver

---

## License

This work is licensed under **Creative Commons Attribution-NonCommercial 4.0 International (CC BY-NC 4.0)**.

You are free to share and adapt this work for non-commercial purposes as long as you give appropriate credit to the original author.

**You may:**
- Share — copy and redistribute in any medium or format
- Adapt — remix, transform, and build upon the material

**Under the following terms:**
- **Attribution** — You must give appropriate credit to Brandon Staley and link to the original repository
- **NonCommercial** — You may not use this work for commercial purposes or financial gain

Full license text: https://creativecommons.org/licenses/by-nc/4.0/

[![CC BY-NC 4.0](https://licensebuttons.net/l/by-nc/4.0/88x31.png)](https://creativecommons.org/licenses/by-nc/4.0/)
