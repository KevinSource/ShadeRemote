//********************************************************************************************************************
// EpaperTest - checks the Waveshare 1.54" e-paper (V2, Rev2.1, 200x200, SSD1681) on the ESP32-C3 SuperMini
//
// What it does:
//   1. Full refresh: border, title and a test pattern            (takes ~2 s, the screen flashes black/white)
//   2. Partial refresh: a counter 1..10, once a second            (~0.3 s each, no flashing)
//   3. Remote preview: Select (GPIO 0) cycles All / lss / rt1 / rt2 / lft1 / lft2,
//      Up (GPIO 1) and Down (GPIO 3) show an arrow under the name. Partial refreshes only.
//   Serial Monitor (115200) shows each step and how long each refresh took.
//
// Wiring (display -> SuperMini):  VCC -> 3.3   GND -> G   DIN -> 7   CLK -> 6   CS -> 10   DC -> 20   RST -> 21   BUSY -> 5
// The display's BS switch must be on 0 (4-line SPI).
//
// Board: ESP32C3 Dev Module, USB CDC On Boot: Enabled.
// Library: GxEPD2 by Jean-Marc Zingg (Library Manager; it also installs Adafruit GFX).
//********************************************************************************************************************
#include <SPI.h>
#include <GxEPD2_BW.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSans9pt7b.h>

// E-paper pins
const int EPD_BUSY = 5;
const int EPD_CLK  = 6;
const int EPD_DIN  = 7;
const int EPD_CS   = 10;
const int EPD_DC   = 20;
const int EPD_RST  = 21;

// Buttons (to GND, internal pull-ups)
const int PIN_SELECT = 0;
const int PIN_UP     = 1;
const int PIN_DOWN   = 3;

// 1.54" 200x200 V2 panel (SSD1681) = GxEPD2_154_D67
GxEPD2_BW<GxEPD2_154_D67, GxEPD2_154_D67::HEIGHT> display(GxEPD2_154_D67(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));

const char* targets[] = {"All", "lss", "rt1", "rt2", "lft1", "lft2"};
//const char* targets[] = {"Hi Tulany", "I Love You", "You Make Me Hard", "You're Sexy", "Marry Me!", "Smile Baby!"};
const int TARGET_COUNT = sizeof(targets) / sizeof(targets[0]);
int targetIndex = 0;
int partialCount = 0;                     // full refresh every so often clears faint ghosting
const int PARTIALS_BEFORE_FULL = 20;

// Prints text centered horizontally with its baseline at y
void printCentered(const char* text, int16_t y) {
  int16_t bx, by;
  uint16_t bw, bh;
  display.getTextBounds(text, 0, 0, &bx, &by, &bw, &bh);
  display.setCursor((display.width() - bw) / 2 - bx, y);
  display.print(text);
}

// Solid border around the screen, 'thickness' pixels wide
void drawBorder(int16_t thickness) {
  for (int16_t i = 0; i < thickness; i++) {
    display.drawRect(i, i, display.width() - 2 * i, display.height() - 2 * i, GxEPD_BLACK);
  }
}

void fullRefreshTest() {
  Serial.println("1. Full refresh...");
  unsigned long t0 = millis();
  display.setFullWindow();
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    const int16_t border = 6;   // border thickness in pixels
    for (int16_t i = 0; i < border; i += 2) {
      display.drawRect(i, i, display.width() - 2 * i, display.height() - 2 * i, GxEPD_BLACK);
    }    
    //const int16_t border = 4;   // border thickness in pixels
    //display.fillRect(0, 0, display.width(), display.height(), GxEPD_BLACK);
    //display.fillRect(border, border,
    //                 display.width()  - 2 * border,
    //                 display.height() - 2 * border, GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);
    display.setFont(&FreeSansBold12pt7b);
    printCentered("ShadeRemote", 34);
    display.setFont(&FreeSans9pt7b);
    printCentered("e-paper test", 56);
    // Test pattern: a row of filled and empty squares, and a checkerboard
    for (int i = 0; i < 6; i++) {
      int x = 22 + i * 27;
      if (i % 2 == 0) display.fillRect(x, 72, 20, 20, GxEPD_BLACK);
      else            display.drawRect(x, 72, 20, 20, GxEPD_BLACK);
    }
    for (int y = 0; y < 8; y++) {
      for (int x = 0; x < 16; x++) {
        if ((x + y) % 2 == 0) display.fillRect(36 + x * 8, 104 + y * 8, 8, 8, GxEPD_BLACK);
      }
    }
    printCentered("It works!", 184);
  } while (display.nextPage());
  Serial.printf("   done in %lu ms\n", millis() - t0);
}

// Redraws only a box in the lower part of the screen
void partialBox(const char* text) {
  const int16_t bx = 10, by = 104, bw = 180, bh = 70;   // GxEPD2 rounds x and w to multiples of 8
  display.setPartialWindow(bx, by, bw, bh);
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);
    display.setFont(&FreeSansBold24pt7b);
    printCentered(text, by + 52);
  } while (display.nextPage());
}

void partialRefreshTest() {
  Serial.println("2. Partial refresh: counting 1..10");
  for (int n = 5; n >= 1; n--) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", n);
    unsigned long t0 = millis();
    partialBox(buf);
    Serial.printf("   %d in %lu ms\n", n, millis() - t0);
    delay(700);
  }
}

// Remote-style screen: target name big, arrow (or nothing) under it, hint at the bottom
void drawRemoteScreen(int arrow) {   // arrow: 0 none, 1 up, -1 down
  if (partialCount >= PARTIALS_BEFORE_FULL) {
    display.setFullWindow();
    partialCount = 0;
  } else {
    display.setPartialWindow(0, 0, display.width(), display.height());
    partialCount++;
  }
  unsigned long t0 = millis();
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    drawBorder(4);                 
    display.setTextColor(GxEPD_BLACK);
    display.setFont(&FreeSans9pt7b);
    printCentered("Shade", 26);
    display.setFont(&FreeSansBold24pt7b);
    printCentered(targets[targetIndex], 90);
    int cx = display.width() / 2;
    if (arrow > 0) display.fillTriangle(cx - 22, 150, cx + 22, 150, cx, 115, GxEPD_BLACK);
    if (arrow < 0) display.fillTriangle(cx - 22, 115, cx + 22, 115, cx, 150, GxEPD_BLACK);
    display.setFont(&FreeSans9pt7b);
    printCentered("Select / Up / Down", 184);
  } while (display.nextPage());
  Serial.printf("   [%s]%s  %lu ms\n", targets[targetIndex],
                arrow > 0 ? " UP" : (arrow < 0 ? " DOWN" : ""), millis() - t0);
}

bool pressed(int pin) {
  static unsigned long lastPress[22] = {0};
  if (digitalRead(pin) == LOW && millis() - lastPress[pin] > 250) {
    lastPress[pin] = millis();
    return true;
  }
  return false;
}

void setup() {
  pinMode(PIN_SELECT, INPUT_PULLUP);
  pinMode(PIN_UP, INPUT_PULLUP);
  pinMode(PIN_DOWN, INPUT_PULLUP);

  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);
  Serial.println("\nEpaperTest starting");

  // SPI on our pins (no MISO: the display never sends data back)
  SPI.begin(EPD_CLK, -1, EPD_DIN, EPD_CS);
  display.epd2.selectSPI(SPI, SPISettings(4000000, MSBFIRST, SPI_MODE0));
  // 115200 = GxEPD2 diagnostics on Serial; true = first init; 2 ms reset pulse for Waveshare boards
  display.init(115200, true, 2, false);
  display.setRotation(0);   // 1, 2 or 3 to rotate if the text is sideways for how the display is mounted

  fullRefreshTest();
  delay(2000);
  partialRefreshTest();

  Serial.println("3. Remote preview: Select cycles shades, Up/Down show an arrow");
  display.setFullWindow();   // start the preview from a clean full refresh
  partialCount = PARTIALS_BEFORE_FULL;
  drawRemoteScreen(0);
}

void loop() {
  if (pressed(PIN_SELECT)) {
    targetIndex = (targetIndex + 1) % TARGET_COUNT;
    drawRemoteScreen(0);
  } else if (pressed(PIN_UP)) {
    drawRemoteScreen(1);
  } else if (pressed(PIN_DOWN)) {
    drawRemoteScreen(-1);
  }
  delay(10);
}
