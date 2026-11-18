//********************************************************************************************************************
// ShadeRemote - handheld ESP-NOW remote for the roller shades (ESP32-C3 SuperMini)
//
// STEP 1: button + deep-sleep test. No display or radio yet.
//   - Select / Up / Down buttons to GND on GPIO 0 / 1 / 3 (internal pull-ups, no resistors)
//   - Each press is printed to the Serial Monitor and blinks the onboard LED (GPIO 8)
//   - After 15 s with no presses the board goes into deep sleep; any button wakes it
//   - On wake it reports which button woke it (Serial, and LED blinks: 1 = Select, 2 = Up, 3 = Down)
//
// Board: ESP32C3 Dev Module, Tools > USB CDC On Boot: Enabled. Serial Monitor 115200.
// While the board sleeps its USB port disappears. To upload: press any button and upload within
// 15 s, or hold BOOT, tap RESET, release BOOT (download mode).
//
// Design: see DECISIONS.md in the ShadeMCU_CONFIGURE repo (2026-11-18, remote: e-paper + Select/Up/Down).
//********************************************************************************************************************
#include <Arduino.h>
#include "driver/gpio.h"
#include "esp_sleep.h"

// Pins (only GPIO 0-5 can wake the C3 from deep sleep)
const int PIN_SELECT = 0;
const int PIN_UP     = 1;
const int PIN_DOWN   = 3;
const int PIN_LED    = 8;     // onboard LED, on when LOW

const unsigned long AWAKE_MS    = 15000;   // go to sleep after this long without a press
const unsigned long DEBOUNCE_MS = 30;

struct Button {
  int           pin;
  const char*   name;
  bool          pressed;      // debounced state
  bool          lastRaw;
  unsigned long changedAt;
};

Button buttons[] = {
  {PIN_SELECT, "Select", false, false, 0},
  {PIN_UP,     "Up",     false, false, 0},
  {PIN_DOWN,   "Down",   false, false, 0},
};
const int BUTTON_COUNT = sizeof(buttons) / sizeof(buttons[0]);

RTC_DATA_ATTR uint32_t bootCount = 0;   // survives deep sleep (not power loss)
unsigned long lastActivity = 0;

void ledOn(bool on) {
  digitalWrite(PIN_LED, on ? LOW : HIGH);
}

void blink(int times) {
  for (int i = 0; i < times; i++) {
    ledOn(true);
    delay(120);
    ledOn(false);
    delay(180);
  }
}

uint64_t buttonMask() {
  uint64_t mask = 0;
  for (int i = 0; i < BUTTON_COUNT; i++) mask |= (1ULL << buttons[i].pin);
  return mask;
}

void setup() {
  for (int i = 0; i < BUTTON_COUNT; i++) {
    pinMode(buttons[i].pin, INPUT_PULLUP);
  }
  pinMode(PIN_LED, OUTPUT);
  ledOn(false);

  // Read the buttons right away: the one that woke us is usually still held
  int heldAtBoot = -1;
  for (int i = 0; i < BUTTON_COUNT; i++) {
    if (digitalRead(buttons[i].pin) == LOW) { heldAtBoot = i; break; }
  }

  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);   // give the USB serial a moment to reconnect

  bootCount++;
  Serial.printf("\nShadeRemote button test - boot #%lu\n", (unsigned long)bootCount);

  int wokeBy = -1;
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO) {
    uint64_t status = esp_sleep_get_gpio_wakeup_status();
    for (int i = 0; i < BUTTON_COUNT; i++) {
      if (status & (1ULL << buttons[i].pin)) { wokeBy = i; break; }
    }
    if (wokeBy < 0) wokeBy = heldAtBoot;
    Serial.printf("Woke from deep sleep by: %s\n", wokeBy >= 0 ? buttons[wokeBy].name : "unknown button");
  } else {
    Serial.println("Started from power-on / reset / upload");
  }
  if (wokeBy >= 0) blink(wokeBy + 1);   // 1 = Select, 2 = Up, 3 = Down

  Serial.printf("Press Select / Up / Down. Sleeping after %lu s without a press.\n", AWAKE_MS / 1000);
  ledOn(true);   // LED stays on while awake
  lastActivity = millis();
}

void goToSleep() {
  Serial.println("No presses - going to deep sleep. Press any button to wake.");
  Serial.flush();
  ledOn(false);

  // Don't sleep with a button held down, or it would wake straight back up
  bool anyHeld = true;
  while (anyHeld) {
    anyHeld = false;
    for (int i = 0; i < BUTTON_COUNT; i++) {
      if (digitalRead(buttons[i].pin) == LOW) anyHeld = true;
    }
    delay(10);
  }

  // Keep the pull-ups on in deep sleep so the pins sit HIGH until pressed
  for (int i = 0; i < BUTTON_COUNT; i++) {
    gpio_pullup_en((gpio_num_t)buttons[i].pin);
    gpio_pulldown_dis((gpio_num_t)buttons[i].pin);
  }
  esp_deep_sleep_enable_gpio_wakeup(buttonMask(), ESP_GPIO_WAKEUP_GPIO_LOW);
  esp_deep_sleep_start();
}

void loop() {
  unsigned long now = millis();
  for (int i = 0; i < BUTTON_COUNT; i++) {
    Button& b = buttons[i];
    bool raw = (digitalRead(b.pin) == LOW);
    if (raw != b.lastRaw) {
      b.lastRaw = raw;
      b.changedAt = now;
    }
    if (raw != b.pressed && now - b.changedAt >= DEBOUNCE_MS) {
      b.pressed = raw;
      if (b.pressed) {
        Serial.printf("%s pressed\n", b.name);
        ledOn(false);
        delay(80);
        ledOn(true);
      }
      lastActivity = now;
    }
  }

  if (now - lastActivity > AWAKE_MS) {
    goToSleep();
  }
}
