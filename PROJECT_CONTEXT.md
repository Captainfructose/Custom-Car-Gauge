PROJECT CONTEXT

Main application code: futuristic_gauge/futuristic_gauge.ino; pci_bridge/pci_bridge.ino
Tests: No automated tests present.
Configuration: Sketch constants; external Arduino library lv_conf.h and TFT_eSPI User_Setup.h.
Documentation: README.md; SRT4_Gauge_Pod_Booklet.pdf and .docx; LICENSE.

Primary entry point: setup()/loop() in each sketch; upload each to its respective controller.

Architecture:
- Nano passively decodes Dodge SRT-4 J1850 VPW PCI frames and sends decoded values.
- ESP32 Core 0 handles serial/comms; Core 1 handles LVGL, button, and display states; shared data uses dataMutex.
- Seven gauges: coolant, boost/vacuum, throttle, RPM, speed, voltage, IAT. NVS stores brightness preset and last screen.
- Boost gauge live reading preserves the negative sign when converting vacuum from PSI to inHg.

Important modules:
- pci_bridge: PID decoding, change thresholds, dimmer/night state, 3-second status heartbeat.
- futuristic_gauge: sensor/screen definitions, smoothing/peaks, warning states, brightness menu, two diagnostic screens.
- Blue_radial_Gradient.c and yellow_srt4_Logo.c: LVGL image assets beside display sketch.

External services or hardware:
- Arduino Nano ATmega328P; ESP32 DevKit; GC9A01 240x240 SPI LCD.
- Installed 2N2222A receiver inverts the bus signal. OBD2 pin 2 feeds the base through 1 kΩ. The Schottky clamp cathode (striped end) connects at the base after the resistor, and its anode connects to Nano GND. Diode part number unconfirmed.
- Nano D2 connects directly to the collector with a 10 kΩ pull-up to Nano 5V. The emitter connects to OBD2 pin 4 (chassis ground).
- Revised power wiring (PCI_Bridge_Wiring_5V.png): OBD2 pins 16 (+12 V) and 5 (signal ground) feed the buck converter. Regulated 5.0 V OUT+ feeds Nano 5V, YF08E VCCB and the collector pull-up. OUT− connects to common GND. Leave Nano VIN disconnected.
- The owner confirmed the 5 V setting. The physical move from VIN to 5V has not been confirmed.
- A 100 nF (0.1 µF) capacitor decouples the Nano 5V rail to GND.
- TXS0108E/YF08E level converter; active-high GPIO5 button; GPIO22 PWM backlight.

Communication protocols:
- J1850 VPW on OBD2 pin 2; Nano receiver uses setActiveLevel(LOW).
- Nano hardware TX D1 -> level converter -> ESP32 GPIO25, UART 115200 8N1, labeled value per line.
- Labels: RPM, BOOST, TEMP, IAT, TPS, SPD, VOLT, DIMMER, HLIGHT, STATUS (OK/NOBUS).

Build/test commands:
- Arduino IDE: build/upload futuristic_gauge to ESP32 and pci_bridge to Nano; no scripted build commands supplied.
- Dependencies: LVGL 8.3.11, TFT_eSPI, matafonoff J1850-VPW-Arduino library, ESP32 Preferences.
- Hardware validation: short-short-hold opens diagnostics; compare readings with OBD2 reader. No build/hardware validation performed during documentation review.

Important constraints:
- LVGL v8 required; LVGL calls on Core 1 only. Current PWM calls target ESP32 core 3.x APIs.
- GPIO16 is TFT_DC. Serial RX uses GPIO25. The unused TX constant is GPIO17. The NO SIGNAL screen still incorrectly prompts for GPIO16.
- PID B0 maps to buf[1]; ECT is buf[3], IAT buf[4]; trailing CRC is not sensor data.
- Roadmap: fuel level, gear estimate, WiFi settings, engine load, more PIDs; several PID interpretations remain provisional.
- README references absent SRT-4_J1850_PIDs.xlsx.
- CC BY-NC 4.0; attribution to Brandon Staley; noncommercial use.

Receiver wiring reviewed 2026-12-16 against the owner's diagram and confirmation of the installed Schottky clamp and supply capacitor.
