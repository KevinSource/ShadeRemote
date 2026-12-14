# ShadeRemote

Handheld ESP-NOW remote for the roller shades (firmware in the separate repo `ShadeMCU_CONFIGURE`).

## Hardware

- ESP32-C3 SuperMini (HW-466AB)
- Waveshare 1.54" e-paper, 200x200, SPI (8-pin)
- Three momentary buttons: Select, Up, Down
- EEMB LP603449 LiPo through a protected TP4056 module (no power switch), battery divider on GPIO 4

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

Power: battery -> TP4056 -> OUT+ to the **5V** pin (never 3.3), no switch. **Never plug USB into the C3 while the battery is connected**: unplug the 2-pin power plug first. After the first USB flash, update over WiFi (maintenance mode).

## Building

- Board: **ESP32C3 Dev Module** (esp32 by Espressif Systems), **USB CDC On Boot: Enabled**
- Libraries: `ShadeRemoteProtocol` (lives in the ShadeMCU_CONFIGURE repo; linked into the Arduino libraries folder), `HomeNetwork.h` (`ssid`/`password` for maintenance WiFi, `SHADE_PORTAL_PASSWORD`, `SHADE_REMOTE_KEY` - same key as the shades), GxEPD2
- While the board sleeps its USB port disappears. To upload: press a button and upload within 15 s, or hold BOOT, tap RESET, release BOOT.

## Sketches

- `ShadeRemote.ino` - the remote (below)
- `ButtonTest/ButtonTest.ino` - button + deep-sleep test (step 1)
- `EpaperTest/EpaperTest.ino` - display test (step 2). Module is V2 (Rev2.1) = GxEPD2_154_D67

## Using the remote

| Press | Does |
|---|---|
| Select | Next target: All, then each shade heard (names come from the shades' acks) |
| Up / Down | Send to the target shown. Press again while it moves to stop it |
| Hold Select 3 s | Find shades again (forget the list, ping every channel) |
| Hold Select, then Down, both 2 s | Maintenance: WiFi + OTA (network port `shaderemote`, password = SHADE_PORTAL_PASSWORD), battery calibration (Up/Down +/- 0.01 V, Select saves) |

It sleeps 20 s after the last press; any button wakes it and that press counts. On power-on it pings all shades and shows how many answered.

Battery: divider ratio 2.00 (measured 2026-12-04: 4.13 V battery, both halves equal). Calibrate once in maintenance mode: measure the battery with a meter and adjust until the screen matches. Above 4.45 V it shows USB; below 3.45 V, "Charge battery". Charging status is on the TP4056's LEDs, not the screen: **red = charging, blue = charged**.

## Steps

1. Button + deep-sleep test - done 2026-11-18
2. E-paper test - done; perfboard built and tested 2026-12-04
3. Remote firmware (`ShadeRemote.ino`) - working 2026-12-12: ESP-NOW control, deep sleep, battery display, OTA maintenance mode. The display's previous-image memory is restored after each wake (partial refreshes were speckled without it). Removed the SuperMini's red power LED (about 1 mA, always on)
4. Case - printed; final assembly in progress

## Case

Button-cap inlay icons in `case/icons/` (`up.svg`, `down.svg`, `select.svg` = circular arrow): 10 x 10 mm, filled shapes only, features at least 1.1 mm wide for a 0.4 mm nozzle. Scale to the cap in CAD; recess 0.4-0.6 mm and fill in a contrast color; print caps face down.
