# LinkX Dust Monitor — GP2Y1010AU0F Live PM Density Dashboard

## Hardware Correction
ESP32-S3 GPIOs above 20 are digital-only. This build wires the analog **Vo** output to **GPIO6** (ADC1), corrected from the original IO41. The **LED-drive control pin** doesn't need ADC, so it stays a plain digital output on **GPIO42** as originally planned.

## Objective
Read approximate PM (particulate matter) density from a Sharp GP2Y1010AU0F optical dust sensor, correctly driving its internal IR LED per the datasheet timing, and show it as a live color-coded status ring with a trend chart.

## Real-World Applications
Indoor air quality / dust monitoring, workshop sawdust awareness, wildfire smoke tracking, HVAC filter-change triggers.

## Hardware & Pin Mapping
| Component | Pin | Notes |
|---|---|---|
| RGB, Buzzer | built-in | |
| GP2Y1010AU0F Vo (analog) | **GPIO6** | ADC1, corrected from the original IO41 |
| GP2Y1010AU0F LED control | GPIO42 | digital output, no correction needed |

## Wiring
| Sensor Pin | ESP32-S3 Pin |
|---|---|
| V-LED | 5V (through the sensor's onboard 150Ω resistor + your own smoothing capacitor per the datasheet's application circuit — most breakout boards already include this) |
| LED-GND, GND | GND |
| Vo | GPIO6 |
| ILED (LED control) | GPIO42 |

## Why the LED Timing Matters
The GP2Y1010AU0F doesn't just sit there outputting a voltage — it has an **internal infrared LED** that must be pulsed in a precise sequence for the reading to mean anything: LED on, wait 280µs for the photodiode response to settle, sample the analog output, wait 40µs more, then turn the LED off for the rest of a 10ms cycle. This firmware reproduces that exact sequence (`readOneDustCycle()`), matching the widely-used Sharp reference implementation, and averages 20 of these cycles (~200ms) per displayed reading to smooth out noise.

## Accuracy Note
The voltage-to-density conversion used here (`density = 0.17×V − 0.1 mg/m³`) is Sharp's own application-note approximation, not a per-unit lab calibration — like the MQ-135/MQ-2 projects earlier in this series, treat this as a **relative trend indicator** (did the air get dustier?) rather than a certified PM2.5 meter.

## Dashboard
- Color-coded **status ring** (green/orange/red) matching the RGB LED, with the live PM value in the center
- Self-contained trend chart (canvas, no external CDN — works fully offline)
- Data log + CSV download

## Status Bands
| PM (approx µg/m³) | Band | Color |
|---|---|---|
| < 35 | Good | Green |
| 35–75 | Moderate | Orange |
| > 75 | Unhealthy | Red (+ double-beep alert) |

## RGB / Buzzer
- Green = good, Orange = moderate, **Red = unhealthy** (with a double-beep the moment it crosses into that band), Purple = boot

## Performance Note
Each reading intentionally blocks for ~200ms (20 × 10ms LED-drive cycles) to satisfy the sensor's timing requirements — this happens once per second, and WebSocket/OTA housekeeping still runs between bursts, so the dashboard stays responsive.

## Data Logging & OTA
`/dust_log.csv` gets a row every 5 minutes (`millis,pm_ugm3_approx`); general events go to `/log.csv`. OTA via `ArduinoOTA` hostname `linkx-dustmonitor`.

## Testing Procedure
1. Wire the sensor exactly per the pin table (LED control pin especially — a swapped Vo/LED pin will give garbage readings), flash + upload `/data`, power on
2. Confirm the dashboard shows a low, green "Good" reading in clean air
3. Blow a small puff of incense smoke or dust near the sensor's intake — confirm the reading rises and the ring shifts through orange toward red
4. Let the air clear — confirm the reading drops back and "back to acceptable" logs
5. Watch the trend chart build up over a minute or two

## Folder Structure
```
dust_monitor/
├── dust_monitor.ino
├── data/
│   └── index.html
└── README.md
```

## Libraries
`ESPAsyncWebServer`, `AsyncTCP`, `ArduinoJson`, `LittleFS`, `ArduinoOTA` (all bundled with the ESP32 core). No extra library needed — plain `analogRead()`/`digitalWrite()` bit-banged per the datasheet timing.

## Future Improvements
- Add a proper per-unit calibration against a reference PM2.5 meter for more trustworthy absolute numbers
- Add a small cooling fan control (via a spare GPIO + relay/MOSFET) to actively draw air through the sensor's optical chamber for more consistent readings, as Sharp's reference design recommends
- Combine with the MQ-135 project for a combined "particulates + gas" air-quality dashboard
