# ShadeRemote

Handheld ESP-NOW remote for the roller shades (firmware in the separate repo `ShadeMCU_CONFIGURE`).

## Hardware

- ESP32-C3 SuperMini (HW-466AB)
- Waveshare 1.54" e-paper, 200x200, SPI (8-pin)
- Three momentary buttons: Select, Up, Down
- Later: EEMB 1100 mAh LiPo through a protected TP4056 module, power switch, battery-voltage divider

Design and reasons: `DECISIONS.md` in the `ShadeMCU_CONFIGURE` repo (2026-11-13 channel sweep, 2026-11-18 e-paper + Select).

## Pins

| Function | GPIO |
|---|---|
| Select button (to GND) | 0 |
| Up button (to GND) | 1 |
| Down button (to GND) | 3 |
| Battery voltage (1 MΩ / 1 MΩ divider + 0.1 µF) | 4 |
| E-paper BUSY | 5 |
| E-paper CLK | 6 |
| E-paper DIN | 7 |
| E-paper CS | 21 |
| E-paper DC | 20 |
| E-paper RST | 10 |
| E-paper VCC / GND | 3.3 / G |
| Leave free (boot strapping, onboard LED, BOOT button) | 2, 8, 9 |

Only GPIO 0-5 can wake the C3 from deep sleep, so the buttons are there.

Wire each 4-leg tactile button by **diagonally opposite legs** (one to the GPIO, one to GND). Legs on the same side are always connected inside the button, so a button turned 90° shorts its pin to GND permanently: every button reads pressed at boot and the board wakes from deep sleep immediately.

Power: USB while developing. Battery later goes TP4056 OUT+ -> switch -> **5V** pin (never 3.3). Don't plug USB into the C3 while the battery is connected.

## Building

- Board: **ESP32C3 Dev Module** (esp32 by Espressif Systems), **USB CDC On Boot: Enabled**
- Libraries: `ShadeRemoteProtocol` (lives in the ShadeMCU_CONFIGURE repo; linked into the Arduino libraries folder), `HomeNetwork.h` with `SHADE_REMOTE_KEY` (same key as the shades), later GxEPD2 for the display
- While the board sleeps its USB port disappears. To upload: press a button and upload within 15 s, or hold BOOT, tap RESET, release BOOT.

## Steps

1. Button + deep-sleep test - done 2026-11-18 (buttons, sleep and wake-by-button all work)
2. E-paper test (current): `EpaperTest/EpaperTest.ino`. Module is V2 (Rev2.1) = GxEPD2_154_D67; needs the GxEPD2 library
3. Remote: Select cycles shades learned from acks, Up/Down send with the 1/6/11 channel sweep, show the answer
4. Battery, TP4056, case

## Case

Button-cap inlay icons in `case/icons/` (`up.svg`, `down.svg`, `select.svg` = circular arrow): 10 x 10 mm, filled shapes only, features at least 1.1 mm wide for a 0.4 mm nozzle. Scale to the cap in CAD; recess 0.4-0.6 mm and fill in a contrast color; print caps face down.
