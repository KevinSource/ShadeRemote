//********************************************************************************************************************
// ShadeRemote - handheld ESP-NOW remote for the roller shades (ESP32-C3 SuperMini + Waveshare 1.54" e-paper)
// Static IP set in router: 192.168.86.199
//
// Using it:
//   Select (short press) ...... next target: All, then each shade the remote has heard (lss, rt1, ...)
//   Up / Down ................. send to the target shown. Pressing again while it moves stops it
//                               (the shade treats Up/Down while moving as Stop)
//   Hold Select 3 s ........... find shades again (forgets the list and pings every channel)
//   Hold Select, then Down,
//     both for 2 s ............ maintenance: WiFi + OTA upload, battery calibration (Up/Down = +/- 0.01 V,
//                               Select = save + exit; exits by itself after 5 minutes)
//   It sleeps 20 s after the last press; any button wakes it and that press counts.
//
// Board: ESP32C3 Dev Module, USB CDC On Boot: Enabled. Libraries: GxEPD2, ShadeRemoteProtocol, HomeNetwork.h
// (ssid/password for maintenance WiFi, SHADE_PORTAL_PASSWORD = OTA password, SHADE_REMOTE_KEY).
// Never connect USB while the battery is plugged in: unplug the 2-pin power plug first (no power switch).
// After the first USB flash, upload over WiFi: enter maintenance, then pick the "shaderemote" network port.
//
// Pins and wiring: README.md. Protocol: ShadeRemoteProtocol.h (ShadeMCU_CONFIGURE repo).
//********************************************************************************************************************
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_sleep.h>
#include <esp_arduino_version.h>
#include <driver/gpio.h>
#include <Preferences.h>
#include <ArduinoOTA.h>
#include <SPI.h>
#include <GxEPD2_BW.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSans9pt7b.h>
#include <HomeNetwork.h>          // ssid, password, SHADE_PORTAL_PASSWORD, SHADE_REMOTE_KEY
#include <ShadeRemoteProtocol.h>

// ---------------- Pins ----------------
const int PIN_SELECT = 0;
const int PIN_UP     = 1;
const int PIN_DOWN   = 3;
const int PIN_BATT   = 4;     // 1 MOhm / 1 MOhm divider from the battery (5V pin)
const int EPD_BUSY   = 5;
const int EPD_CLK    = 6;
const int EPD_DIN    = 7;
const int EPD_CS     = 21;
const int EPD_DC     = 20;
const int EPD_RST    = 10;

// ---------------- Timing ----------------
const unsigned long AWAKE_MS          = 20000;    // sleep after this long without a press
const unsigned long DEBOUNCE_MS       = 30;
const unsigned long RESCAN_HOLD_MS    = 3000;     // hold Select alone
const unsigned long MAINT_HOLD_MS     = 2000;     // hold Select + Down together
const unsigned long MAINT_TIMEOUT_MS  = 300000;   // maintenance gives up after 5 min without a press
const unsigned long ACK_WAIT_MS       = 80;       // single shade, channel we're guessing
const unsigned long ACK_WAIT_KNOWN_MS = 400;      // single shade, its last-known channel
const unsigned long ACK_WAIT_ALL_MS   = 250;      // All / ping: collect several acks per channel
const int PARTIALS_BEFORE_FULL        = 30;       // a full refresh now and then clears ghosting
const uint32_t EPD_BUSY_TIMEOUT_US    = 5000000;  // library default is 10 s; a refresh takes < 2.5 s

// ---------------- Battery ----------------
const float DIVIDER_RATIO = 2.00f;   // measured 2026-12-04: both halves equal
const float BATT_USB_V    = 4.45f;   // above this the 5V pin is fed by USB, not the battery
const float BATT_FULL_V   = 4.15f;
const float BATT_LOW_V    = 3.45f;   // show "Charge battery"
const float BATT_EMPTY_V  = 3.30f;

// ---------------- Display ----------------
// GxEPD2 waits up to 10 s for BUSY; a shorter limit turns a wiring fault into a short delay instead of a hang
class RemotePanel : public GxEPD2_154_D67 {
 public:
  RemotePanel(int16_t cs, int16_t dc, int16_t rst, int16_t busy) : GxEPD2_154_D67(cs, dc, rst, busy) {
    _busy_timeout = EPD_BUSY_TIMEOUT_US;
  }
};
GxEPD2_BW<RemotePanel, RemotePanel::HEIGHT> display(RemotePanel(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));

// ---------------- State kept through deep sleep (RTC memory) ----------------
const uint32_t TABLE_MAGIC = 0x53524D32;   // "SRM2"
struct ShadeTable {
  uint32_t magic;
  char     name[SRP_MAX_SHADE_ID + 1][SRP_NAME_LEN];   // learned from acks; "" = not heard
  uint8_t  channel[SRP_MAX_SHADE_ID + 1];              // last channel it answered on
};
RTC_DATA_ATTR ShadeTable shades;
RTC_DATA_ATTR uint8_t  targetId = SRP_TARGET_ALL;    // what the screen shows: 0 = All, else a SHADE_ID
RTC_DATA_ATTR uint16_t seq = 0;
RTC_DATA_ATTR uint8_t  partials = PARTIALS_BEFORE_FULL;
RTC_DATA_ATTR bool     statusOnScreen = false;      // a command result is showing (cleared before sleep)
RTC_DATA_ATTR float    sleptV = 0;                  // battery value on the screen left showing at sleep
RTC_DATA_ATTR uint8_t  sleptTarget = SRP_TARGET_ALL; // target on the screen left showing at sleep

// Result of one command (defined up here: the Arduino IDE declares functions above the first one)
struct SendResult {
  int      shadesAnswered;   // distinct shades
  int      movingCount;
  bool     anyStopping;
  SrpAck   last;             // the target's ack (single target)
};

Preferences prefs;
float calFactor = 1.0f;   // battery calibration, saved in NVS
bool  radioUp = false;
unsigned long lastActivity = 0;

#define LOG(...) do { if (Serial) Serial.printf(__VA_ARGS__); } while (0)

// ---------------- Buttons ----------------
struct Button {
  int           pin;
  bool          down;        // debounced
  bool          lastRaw;
  unsigned long changedAt;
  unsigned long downAt;
  bool          pressEvt;
  bool          releaseEvt;
};
Button btn[3] = {{PIN_SELECT}, {PIN_UP}, {PIN_DOWN}};
Button& bSel  = btn[0];
Button& bUp   = btn[1];
Button& bDown = btn[2];

void pollButtons() {
  unsigned long now = millis();
  for (Button& b : btn) {
    bool raw = (digitalRead(b.pin) == LOW);
    if (raw != b.lastRaw) {
      b.lastRaw = raw;
      b.changedAt = now;
    }
    if (raw != b.down && now - b.changedAt >= DEBOUNCE_MS) {
      b.down = raw;
      if (raw) {
        b.downAt = now;
        b.pressEvt = true;
      } else {
        b.releaseEvt = true;
      }
      lastActivity = now;
    }
  }
}

void clearButtonEvents() {
  for (Button& b : btn) b.pressEvt = b.releaseEvt = false;
}

bool anyButtonDown() {
  return digitalRead(PIN_SELECT) == LOW || digitalRead(PIN_UP) == LOW || digitalRead(PIN_DOWN) == LOW;
}

// Called by GxEPD2 while it waits on BUSY, so presses during a refresh aren't lost
void busyPoll(const void*) {
  pollButtons();
}

// ---------------- Battery ----------------
float batteryRaw() {   // volts at the battery before calibration
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) sum += analogReadMilliVolts(PIN_BATT);
  return sum / 16.0f / 1000.0f * DIVIDER_RATIO;
}

float batteryVolts() {
  return batteryRaw() * calFactor;
}

// ---------------- Shade table ----------------
int knownShadeCount() {
  int n = 0;
  for (int i = 1; i <= SRP_MAX_SHADE_ID; i++) if (shades.name[i][0]) n++;
  return n;
}

const char* targetName(uint8_t id) {
  return id == SRP_TARGET_ALL ? "All" : shades.name[id];
}

void saveShades() {
  prefs.putBytes("shades", &shades, sizeof(shades));
}

void loadShades() {
  if (prefs.getBytes("shades", &shades, sizeof(shades)) != sizeof(shades) || shades.magic != TABLE_MAGIC) {
    memset(&shades, 0, sizeof(shades));
    shades.magic = TABLE_MAGIC;
  }
}

void nextTarget() {
  for (int i = targetId + 1; i <= SRP_MAX_SHADE_ID; i++) {
    if (shades.name[i][0]) { targetId = i; return; }
  }
  targetId = SRP_TARGET_ALL;
}

// ---------------- ESP-NOW ----------------
const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
#define MAX_ACKS 16
volatile int ackCount = 0;
SrpAck ackBuf[MAX_ACKS];
volatile uint16_t waitingSeq = 0;

void recordAck(const uint8_t* data, int len) {
  if (len != sizeof(SrpAck) || ackCount >= MAX_ACKS) return;
  const SrpAck* a = (const SrpAck*)data;
  if (a->magic != SRP_MAGIC || a->version != SRP_VERSION || a->type != SRP_TYPE_ACK) return;
  if (a->check != srpCheck(a, offsetof(SrpAck, check))) return;
  if (a->seq != waitingSeq) return;
  memcpy(&ackBuf[ackCount], a, sizeof(SrpAck));
  ackCount = ackCount + 1;
}

#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onReceive(const esp_now_recv_info_t*, const uint8_t* data, int len) { recordAck(data, len); }
#else
void onReceive(const uint8_t*, const uint8_t* data, int len) { recordAck(data, len); }
#endif

void setChannel(uint8_t ch) {
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
}

bool radioStart() {
  if (radioUp) return true;
  WiFi.persistent(false);   // don't save WiFi settings: a saved router would pull the radio to its channel
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  if (esp_now_init() != ESP_OK) {
    LOG("ESP-NOW init failed\n");
    return false;
  }
  esp_now_register_recv_cb(onReceive);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = 0;
  peer.encrypt = false;
  peer.ifidx = WIFI_IF_STA;
  esp_now_add_peer(&peer);
  radioUp = true;
  return true;
}

// Radio off before the display refreshes: its current draw during a partial refresh leaves speckles
void radioStop() {
  if (!radioUp) return;
  esp_now_deinit();
  WiFi.mode(WIFI_OFF);
  radioUp = false;
}

// Broadcasts cmd to target on channels 1/6/11 (a single shade's last-known channel first), the same way
// BenchRemote does, and learns names and channels from the acks.
SendResult sendCommand(uint8_t target, uint8_t cmd) {
  SendResult r = {};
  if (!radioStart()) return r;

  SrpCommand m;
  memset(&m, 0, sizeof(m));
  m.magic = SRP_MAGIC;
  m.version = SRP_VERSION;
  m.type = SRP_TYPE_COMMAND;
  m.target = target;
  m.cmd = cmd;
  m.seq = ++seq;
  m.check = srpCheck(&m, offsetof(SrpCommand, check));

  uint8_t order[SRP_CHANNEL_COUNT];
  int n = 0;
  bool firstKnown = (target != SRP_TARGET_ALL && shades.channel[target]);
  if (firstKnown) order[n++] = shades.channel[target];
  for (int i = 0; i < SRP_CHANNEL_COUNT; i++) {
    if (!firstKnown || SRP_CHANNELS[i] != order[0]) order[n++] = SRP_CHANNELS[i];
  }

  uint16_t heard = 0;   // bit per SHADE_ID
  bool tableChanged = false;
  unsigned long start = millis();
  for (int i = 0; i < n; i++) {
    setChannel(order[i]);
    ackCount = 0;
    waitingSeq = m.seq;
    esp_now_send(BROADCAST, (uint8_t*)&m, sizeof(m));
    delay(10);
    esp_now_send(BROADCAST, (uint8_t*)&m, sizeof(m));   // second copy; shades ignore duplicates
    unsigned long waitMs = target == SRP_TARGET_ALL ? ACK_WAIT_ALL_MS
                         : (i == 0 && firstKnown)   ? ACK_WAIT_KNOWN_MS : ACK_WAIT_MS;
    unsigned long t0 = millis();
    while (millis() - t0 < waitMs) {
      if (target != SRP_TARGET_ALL && ackCount > 0) break;
      delay(5);
    }
    for (int k = 0; k < ackCount; k++) {
      SrpAck& a = ackBuf[k];
      a.name[SRP_NAME_LEN - 1] = '\0';
      if (a.shade < 1 || a.shade > SRP_MAX_SHADE_ID) continue;
      if (strcmp(shades.name[a.shade], a.name) != 0 || shades.channel[a.shade] != a.channel) {
        memcpy(shades.name[a.shade], a.name, SRP_NAME_LEN);
        shades.channel[a.shade] = a.channel;
        tableChanged = true;
      }
      if (a.status == SRP_STATUS_DUPLICATE || (heard & (1 << a.shade))) continue;
      heard |= (1 << a.shade);
      r.shadesAnswered++;
      if (a.moving) {
        if (abs(a.target - a.position) <= 1) r.anyStopping = true;
        else r.movingCount++;
      }
      r.last = a;
      LOG("  ack %u %-4s %s pos %d -> %d %s ch %u\n", a.shade, a.name, srpCmdName(a.cmd), a.position,
          a.target, a.moving ? "moving" : "stopped", a.channel);
    }
    if (target != SRP_TARGET_ALL && r.shadesAnswered > 0) break;
  }
  waitingSeq = 0;
  radioStop();
  if (tableChanged) saveShades();
  LOG("%s %s: %d answered in %lu ms\n", targetName(target), srpCmdName(cmd), r.shadesAnswered, millis() - start);
  return r;
}

// ---------------- Drawing ----------------
void printCentered(const char* text, int16_t y) {
  int16_t bx, by;
  uint16_t bw, bh;
  display.getTextBounds(text, 0, 0, &bx, &by, &bw, &bh);
  display.setCursor((display.width() - bw) / 2 - bx, y);
  display.print(text);
}

void printRight(const char* text, int16_t xRight, int16_t y) {
  int16_t bx, by;
  uint16_t bw, bh;
  display.getTextBounds(text, 0, 0, &bx, &by, &bw, &bh);
  display.setCursor(xRight - bw - bx, y);
  display.print(text);
}

void drawBorder(int16_t thickness) {
  for (int16_t i = 0; i < thickness; i++) {
    display.drawRect(i, i, display.width() - 2 * i, display.height() - 2 * i, GxEPD_BLACK);
  }
}

// Battery icon with its right edge at x, top at y; text to its left
void drawBattery(float v) {
  const int16_t w = 24, h = 12, x = display.width() - 12 - w, y = 13;
  display.setFont(&FreeSans9pt7b);
  char txt[8];
  if (v >= BATT_USB_V) {
    printRight("USB", x - 4, y + 11);
    return;
  }
  snprintf(txt, sizeof(txt), "%.2fV", v);
  printRight(txt, x - 4, y + 11);
  display.drawRect(x, y, w, h, GxEPD_BLACK);
  display.fillRect(x + w, y + 3, 2, h - 6, GxEPD_BLACK);
  float frac = (v - BATT_EMPTY_V) / (BATT_FULL_V - BATT_EMPTY_V);
  frac = constrain(frac, 0.0f, 1.0f);
  int16_t fill = (int16_t)((w - 4) * frac + 0.5f);
  if (fill > 0) display.fillRect(x + 2, y + 2, fill, h - 4, GxEPD_BLACK);
}

// Picks partial or full refresh and checks how long the refresh took
bool forceFullNext = false;
bool restorePrevious = false;   // after a wake: tell the panel what's on screen before the first partial refresh
float lastDrawnV = 0;
void startRefresh() {
  if (forceFullNext || partials >= PARTIALS_BEFORE_FULL) {
    display.setFullWindow();
    partials = 0;
    forceFullNext = false;
  } else {
    display.setPartialWindow(0, 0, display.width(), display.height());
    partials++;
  }
}

void endRefreshCheck(unsigned long t0) {
  unsigned long ms = millis() - t0;
  if (ms > EPD_BUSY_TIMEOUT_US / 1000 - 500) {
    LOG("Display refresh took %lu ms: BUSY not answering? Check the BUSY wire and the e-paper plugs.\n", ms);
  }
}

// Main screen content, drawn into the page buffer
void drawMainContent(float v, int arrow, const char* line1, const char* line2) {
  display.fillScreen(GxEPD_WHITE);
  drawBorder(3);
  display.setTextColor(GxEPD_BLACK);
  display.setFont(&FreeSans9pt7b);
  display.setCursor(12, 24);
  display.print("Shade");
  drawBattery(v);
  display.setFont(&FreeSansBold24pt7b);
  printCentered(targetName(targetId), 88);
  int cx = display.width() / 2;
  if (arrow > 0) display.fillTriangle(cx - 20, 136, cx + 20, 136, cx, 104, GxEPD_BLACK);
  if (arrow < 0) display.fillTriangle(cx - 20, 104, cx + 20, 104, cx, 136, GxEPD_BLACK);
  const char* l1 = line1;
  if (!l1 && v < BATT_LOW_V) l1 = "Charge battery";
  if (l1) {
    display.setFont(&FreeSansBold12pt7b);
    printCentered(l1, 164);
  }
  display.setFont(&FreeSans9pt7b);
  printCentered(line2 ? line2 : "Select / Up / Down", 188);
}

// Main screen. arrow: 0 none, 1 up, -1 down. line1 bold, line2 small; nullptr = idle text.
void drawMain(int arrow, const char* line1, const char* line2) {
  float v = batteryVolts();
  if (restorePrevious) {
    // A partial refresh only changes pixels that differ from the panel's "previous" image memory, which
    // doesn't survive the C3's deep sleep. Rewrite it with the screen we left (the idle screen), no refresh.
    restorePrevious = false;
    uint8_t current = targetId;
    targetId = sleptTarget;
    display.setPartialWindow(0, 0, display.width(), display.height());
    display.firstPage();
    do {
      drawMainContent(sleptV, 0, nullptr, nullptr);
    } while (display.nextPageToPrevious());
    targetId = current;
  }
  startRefresh();
  unsigned long t0 = millis();
  display.firstPage();
  do {
    drawMainContent(v, arrow, line1, line2);
  } while (display.nextPage());
  endRefreshCheck(t0);
  lastDrawnV = v;
  statusOnScreen = (line1 != nullptr || arrow != 0);
}

void drawIdle() {
  drawMain(0, nullptr, nullptr);
}

// ---------------- Actions ----------------
void doCommand(uint8_t cmd) {
  SendResult r = sendCommand(targetId, cmd);
  int arrow = cmd == SRP_CMD_UP ? 1 : -1;
  char l1[24];
  const char* l2 = "";
  if (r.shadesAnswered == 0) {
    drawMain(arrow, "No answer", "Out of range?");
    return;
  }
  if (targetId == SRP_TARGET_ALL) {
    snprintf(l1, sizeof(l1), "%d/%d answered", r.shadesAnswered, knownShadeCount());
    if (r.movingCount > 0) l2 = "Press again to stop";
    else if (r.anyStopping) l2 = "Stopping";
  } else {
    const SrpAck& a = r.last;
    if (!a.moving) {
      strcpy(l1, a.position == 0 ? "At top" : "Stopped");
    } else if (abs(a.target - a.position) <= 1) {
      strcpy(l1, "Stopping");
    } else {
      strcpy(l1, a.target < a.position ? "Going up" : "Going down");
      l2 = "Press again to stop";
    }
  }
  drawMain(arrow, l1, l2);
}

// Pings every channel and rebuilds the list from the answers. forget = start from an empty list.
void findShades(bool forget) {
  if (forget) {
    memset(&shades, 0, sizeof(shades));
    shades.magic = TABLE_MAGIC;
    targetId = SRP_TARGET_ALL;
    drawMain(0, "Finding shades", "");
  }
  SendResult r = sendCommand(SRP_TARGET_ALL, SRP_CMD_PING);
  if (forget) saveShades();
  if (shades.name[targetId][0] == '\0') targetId = SRP_TARGET_ALL;
  char l1[24];
  if (r.shadesAnswered == 0) snprintf(l1, sizeof(l1), "None found");
  else snprintf(l1, sizeof(l1), "Found %d shade%s", r.shadesAnswered, r.shadesAnswered == 1 ? "" : "s");
  drawMain(0, l1, nullptr);
}

// ---------------- Maintenance: WiFi OTA + battery calibration ----------------
void drawMaint(const char* wifiLine, float raw, float v, const char* bottom) {
  forceFullNext = true;   // WiFi stays on here, so partial refreshes would speckle: always full
  startRefresh();
  unsigned long t0 = millis();
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    drawBorder(3);
    display.setTextColor(GxEPD_BLACK);
    display.setFont(&FreeSansBold12pt7b);
    printCentered("Maintenance", 30);
    display.setFont(&FreeSans9pt7b);
    printCentered(wifiLine, 58);
    printCentered("OTA port: shaderemote", 80);
    char buf[32];
    display.setFont(&FreeSansBold12pt7b);
    snprintf(buf, sizeof(buf), "Battery %.2f V", v);
    printCentered(buf, 116);
    display.setFont(&FreeSans9pt7b);
    snprintf(buf, sizeof(buf), "raw %.3f  cal %.4f", raw, calFactor);
    printCentered(buf, 138);
    printCentered(bottom ? bottom : "Up/Down: adjust 0.01 V", 164);
    printCentered("Select: save + exit", 186);
  } while (display.nextPage());
  endRefreshCheck(t0);
}

void maintenance() {
  LOG("Maintenance mode\n");
  if (radioUp) {
    esp_now_deinit();
    radioUp = false;
  }
  float raw = batteryRaw();
  float shownV = raw * calFactor;
  char wifiLine[32] = "WiFi: connecting...";
  drawMaint(wifiLine, raw, shownV, nullptr);   // before WiFi starts: its current spikes disturb a refresh

  WiFi.persistent(false);                 // join for this session only; never save the router
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);                   // no modem sleep: OTA uploads time out with it on
  WiFi.begin(ssid, password);

  // Wait until Select and Down are let go, so their releases aren't taken as "save"
  while (anyButtonDown()) { pollButtons(); delay(10); }
  delay(DEBOUNCE_MS * 2);
  pollButtons();
  clearButtonEvents();

  bool otaStarted = false, dirty = false, wifiFailShown = false;
  unsigned long wifiStart = millis();
  unsigned long changedAt = 0, lastBattRead = millis();
  lastActivity = millis();
  while (true) {
    pollButtons();
    unsigned long now = millis();

    if (!otaStarted && WiFi.status() == WL_CONNECTED) {
      ArduinoOTA.setHostname("shaderemote");
      ArduinoOTA.setPassword(SHADE_PORTAL_PASSWORD);
      ArduinoOTA.onStart([]() {
        LOG("OTA start\n");
        drawMaint("Updating firmware...", 0, 0, "Don't unplug");
      });
      ArduinoOTA.onError([](ota_error_t e) { LOG("OTA error %u\n", (unsigned)e); });
      ArduinoOTA.begin();
      otaStarted = true;
      snprintf(wifiLine, sizeof(wifiLine), "IP %s", WiFi.localIP().toString().c_str());
      LOG("WiFi up: %s\n", wifiLine);
      dirty = true;
    }
    if (otaStarted) ArduinoOTA.handle();
    if (!otaStarted && !wifiFailShown && now - wifiStart > 30000) {   // say so instead of "connecting..." forever
      snprintf(wifiLine, sizeof(wifiLine), "WiFi failed (status %d)", (int)WiFi.status());
      LOG("%s\n", wifiLine);
      wifiFailShown = true;
      dirty = true;
    }

    if (bUp.pressEvt || bDown.pressEvt) {
      shownV += bUp.pressEvt ? 0.01f : -0.01f;
      if (raw > 0.5f) calFactor = shownV / raw;
      bUp.pressEvt = bDown.pressEvt = false;
      dirty = true;
      changedAt = now;
    }
    if (bSel.pressEvt) {
      prefs.putFloat("cal", calFactor);
      LOG("Saved calibration %.4f\n", calFactor);
      drawMaint(wifiLine, raw, shownV, "Saved - restarting");
      delay(500);
      ESP.restart();
    }
    clearButtonEvents();

    if (now - lastBattRead > 3000 && !dirty) {   // follow the battery while nothing is being adjusted
      lastBattRead = now;
      float nr = batteryRaw();
      if (fabsf(nr * calFactor - shownV) >= 0.01f) {
        raw = nr;
        shownV = raw * calFactor;
        dirty = true;
        changedAt = now - 1000;
      }
    }
    if (dirty && now - changedAt > 400) {   // let quick presses add up before redrawing
      drawMaint(wifiLine, raw, shownV, nullptr);
      dirty = false;
    }
    if (now - lastActivity > MAINT_TIMEOUT_MS) {
      LOG("Maintenance timed out\n");
      ESP.restart();
    }
    delay(5);
  }
}

// ---------------- Sleep ----------------
void goToSleep() {
  radioStop();
  forceFullNext = true;             // full refresh before sleeping: clears partial-refresh ghosts and any
  drawIdle();                       // stale "Going up", so the next wake starts from a clean screen
  sleptV = lastDrawnV;              // remember exactly what's on the screen, to restore the panel's
  sleptTarget = targetId;           // "previous image" memory after the wake
  display.hibernate();             // panel deep sleep; its image memory is rewritten after the wake
  unsigned long t0 = millis();
  while (anyButtonDown() && millis() - t0 < 3000) delay(10);
  for (Button& b : btn) {
    gpio_pullup_en((gpio_num_t)b.pin);
    gpio_pulldown_dis((gpio_num_t)b.pin);
  }
  uint64_t mask = (1ULL << PIN_SELECT) | (1ULL << PIN_UP) | (1ULL << PIN_DOWN);
  esp_deep_sleep_enable_gpio_wakeup(mask, ESP_GPIO_WAKEUP_GPIO_LOW);
  LOG("Sleeping\n");
  delay(20);
  esp_deep_sleep_start();
}

// ---------------- Setup / loop ----------------
bool selectUsed = false;       // Select took part in a hold or combo: its release isn't "next target"
unsigned long comboAt = 0;     // when Select + Down were both down

void setup() {
  for (Button& b : btn) {
    pinMode(b.pin, INPUT_PULLUP);
    b.lastRaw = b.down = (digitalRead(b.pin) == LOW);   // the press that woke us is usually still held
    b.changedAt = b.downAt = millis();
    b.pressEvt = b.down;
    b.releaseEvt = false;
  }
  bool coldBoot = (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_GPIO) || shades.magic != TABLE_MAGIC;

  // A button tapped and already released by the time we got here: count it as a full press
  if (!coldBoot) {
    uint64_t woke = esp_sleep_get_gpio_wakeup_status();
    for (Button& b : btn) {
      if ((woke & (1ULL << b.pin)) && !b.down) b.pressEvt = b.releaseEvt = true;
    }
  }

  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);   // never stall on printing when no one is reading the USB port
  if (coldBoot) {
    unsigned long t0 = millis();
    while (!Serial && millis() - t0 < 1000) delay(10);
  }
  LOG("\nShadeRemote %s\n", coldBoot ? "power-on" : "wake");

  prefs.begin("remote", false);
  calFactor = prefs.getFloat("cal", 1.0f);
  if (calFactor < 0.8f || calFactor > 1.2f) calFactor = 1.0f;

  SPI.begin(EPD_CLK, -1, EPD_DIN, EPD_CS);
  display.epd2.selectSPI(SPI, SPISettings(4000000, MSBFIRST, SPI_MODE0));
  display.init(0, coldBoot, 2, false);   // initial=false after a wake: partial refresh, no flash
  display.setRotation(2);
  display.epd2.setBusyCallback(busyPoll);

  if (!coldBoot) restorePrevious = true;
  if (coldBoot) {
    loadShades();
    seq = (uint16_t)esp_random();
    targetId = SRP_TARGET_ALL;
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(false, true);   // erase a router saved by older firmware (it locked the channel)
    forceFullNext = true;
    findShades(false);   // keeps the saved list, updates it from whoever answers
  }
  lastActivity = millis();
}

void loop() {
  pollButtons();
  unsigned long now = millis();

  if (bSel.pressEvt) {
    bSel.pressEvt = false;
    selectUsed = false;
  }
  if (bUp.pressEvt) {
    bUp.pressEvt = false;
    if (bSel.down) selectUsed = true;
    else doCommand(SRP_CMD_UP);
  }
  if (bDown.pressEvt) {
    bDown.pressEvt = false;
    if (bSel.down) {
      selectUsed = true;
      comboAt = now;
    } else {
      doCommand(SRP_CMD_DOWN);
    }
  }
  if (!(bSel.down && bDown.down)) comboAt = 0;
  if (comboAt && now - comboAt >= MAINT_HOLD_MS) maintenance();   // never returns

  if (bSel.down && !selectUsed && !bUp.down && !bDown.down && now - bSel.downAt >= RESCAN_HOLD_MS) {
    selectUsed = true;
    findShades(true);
  }
  if (bSel.releaseEvt) {
    bSel.releaseEvt = false;
    if (!selectUsed) {
      nextTarget();
      drawIdle();
    }
    selectUsed = false;
  }
  bUp.releaseEvt = bDown.releaseEvt = false;

  if (millis() - lastActivity > AWAKE_MS && !anyButtonDown()) goToSleep();
  delay(5);
}