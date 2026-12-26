# Low-Power Wireless E-Paper Office Door Sign

A battery-powered door sign that shows an occupant’s status on a 2.9″ e-paper display. The message is updated over Wi-Fi from a text file, and swiping past two infrared sensors switches to preset messages.

Bachelor thesis, Mechatronics Systems Engineering, Hochschule Rhein-Waal (2026).

## Photos

&nbsp;

&nbsp;

&nbsp;

## Features

- Deep sleep between checks, with timer and `ext1` (sensor) wake-up
- Status message fetched from a Sciebo-hosted plain text file over HTTPS
- Directional gestures: A→B and B→A show different preset messages
- Presets cached in RTC memory, so gestures work without connecting to Wi-Fi
- Wi-Fi off and display hibernated before sleep

## Hardware

| Part | Choice |
|---|---|
| Microcontroller | ESP32-S2 development board |
| Display | Waveshare 2.9″ e-paper |
| Sensors | 2 × reflective IR obstacle modules (FC-51 type) |
| Power | 18650 cell and HT7333 regulator |
| PCB | Two-layer carrier board, designed in Fusion 360 and fabricated |
| Enclosure | Two-part case, designed in Fusion 360 |

### Single-board revision

A single-board ESP32-S3 version has also been designed. The pin mapping and setup below are for the ESP32-S2 build.

### Pin mapping

| Signal | GPIO |
|---|---|
| MOSI | 35 |
| CLK | 36 |
| CS | 34 |
| DC | 37 |
| RST | 38 |
| BUSY | 33 |
| IR sensor A | 5 |
| IR sensor B | 6 |

## How it works

1. The ESP32-S2 wakes on a timer or when a sensor is triggered.
2. On a sensor wake, the wake status shows which sensor fired first, and the matching preset is displayed.
3. On a timer wake, it connects to Wi-Fi and fetches the status and preset files.
4. The display is refreshed if the status has changed, then the board returns to deep sleep.

## Setup

1. Install ESP32 board support and the [GxEPD2](https://github.com/ZinggJM/GxEPD2) library in the Arduino IDE.
2. Copy `secrets.example.h` to `secrets.h` and fill in your Wi-Fi details and file links. Git ignores `secrets.h`.
3. Create a status file, and a preset file with two lines (line 1: A→B, line 2: B→A).
4. Select your ESP32-S2 board and upload.

## Power

The board sleeps between checks, wakes on a timer or sensor, and switches Wi-Fi off before going back to sleep. The always-on IR sensors are the main load.

## Limitations

- The HTTPS connection does not verify the server certificate (`setInsecure`), and there is no message authentication.
