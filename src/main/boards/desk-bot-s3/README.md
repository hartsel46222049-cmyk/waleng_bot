# Desk Bot S3 (桌面摇头机器人, ESP32-S3)

ESP32-S3 variant of the desk head-robot. It shares all behavior code with
[`desk-bot-c3`](../desk-bot-c3/README.md) (in `../desk-bot-common/`); only the
pins and chip target differ. The pin map matches the original "waleng_robot"
hardware, so this build drops straight onto that board.

## Hardware

| Function | GPIO | Notes |
|---|---|---|
| Pan (yaw) servo | 38 | SG90, 50 Hz PWM, powered from 5 V |
| Tilt (pitch) servo | 39 | SG90 |
| IR left / right | 12 / 13 | FC-51 style, output LOW when blocked |
| Touch pad | 11 | TTP223 style, output HIGH while touched |
| OLED SDA / SCL | 9 / 10 | SH1106 128×64 (1.3"); set `DISPLAY_SH1106 0` for a 0.96" SSD1306 |
| BOOT button | 0 | gestures below |

Power the servos from 5 V (not 3V3) and share ground. A ~1000 µF cap across the
servo supply reduces brown-outs from current spikes.

## Behavior (ported from the original firmware)

- **IR follow** — the head turns toward a blocked sensor and tracks it while
  your hand stays, then eases back to center when clear.
- **Touch to look up** — touching the head (or one IR side) raises it.
- **OLED eyes** — the face shows neutral / look-left / look-right / happy
  (touch) / sleep (zero mode).

## BOOT button

| Gesture | Action |
|---|---|
| Click | Enter Wi-Fi config (while starting) / toggle chat |
| Double-click | Toggle zero mode (servos hold still at center) |
| Long press | Reboot into the **JT_CAT** calibration hotspot |

## Calibration (JT_CAT)

Long-press BOOT to reboot into calibration mode. The board brings up a Wi-Fi
hotspot **JT_CAT** (password `12345678`) with a captive portal. Open
`http://192.168.4.1/`, adjust the pan/tilt center and range (the head moves
live, values saved to NVS), then power-cycle to return to normal operation.

## Build

```sh
python scripts/build.py desk-bot-s3 --name desk-bot-s3
```
