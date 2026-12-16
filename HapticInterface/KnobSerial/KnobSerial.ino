// CrowPanel 1.28" rotary knob -> TouchDesigner over USB serial (115200).
// Build: Arduino IDE, ESP32 core 3.0.x, board "ESP32S3 Dev Module", PSRAM "OPI PSRAM",
//        Flash Size "16MB", Partition Scheme "16M Flash (3MB APP/9.9MB FATFS)" (room for bigger fonts),
//        libraries LovyanGFX + Adafruit NeoPixel.
//
// Knob -> PC (one line each):
//   ENC,<+n|-n>   relative turn since last message (detents)
//   BTN,1 / BTN,0 knob pressed / released
//   TCH,<1|0>,<x>,<y>  touch down/move (1) or lift (0, last position); x,y in px 0..239, origin top-left
//   HB            heartbeat, once per second
// PC -> Knob:
//   VAL,<text>    big value in the center, shown exactly as sent ("42", "0.75", "12 dB")
//   TXT,<text>    text line above the value (empty until TD sends one; "TXT," clears it)
//   NAV,<a>-<n>   chapter dots at the bottom: n dots, dot a filled ("NAV,1-3"; "NAV,0-0" hides them)
//   POS,<text>    old name for VAL, still accepted
// The knob shows only what TD sends: TD gets ENC/BTN, updates its state, sends VAL/TXT/NAV back.

#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <Adafruit_NeoPixel.h>  // Library Manager: "Adafruit NeoPixel" (same as Elecrow's examples)
#include "fonts.h"              // TeleNeo Bold as anti-aliased VLW, made by tools/otf2vlw.py

constexpr int ENC_A = 45, ENC_B = 42, ENC_SW = 41;
constexpr int LED_PIN = 48, LED_NUM = 5;  // WS2812 ring under the display
constexpr int POWER_LIGHT_PIN = 40;
// shortcut: polarity not documented; Elecrow's demo writes LOW (light on), so HIGH should be off. Flip if it stays lit.
constexpr int POWER_LIGHT_OFF = HIGH;
// shortcut: assumes 4 quadrature edges per detent; if one click sends ENC,+0 or ENC,+2, change this.
constexpr int EDGES_PER_DETENT = 4;

class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_GC9A01 _panel;
  lgfx::Bus_SPI _bus;
  lgfx::Light_PWM _light;
  lgfx::Touch_CST816S _touch;  // board has a CST816D, same register map
public:
  LGFX() {
    auto b = _bus.config();
    b.spi_host = SPI2_HOST; b.spi_mode = 0; b.freq_write = 80000000; b.freq_read = 20000000;
    b.spi_3wire = true; b.use_lock = true; b.dma_channel = SPI_DMA_CH_AUTO;
    b.pin_sclk = 10; b.pin_mosi = 11; b.pin_miso = -1; b.pin_dc = 3;
    _bus.config(b); _panel.setBus(&_bus);

    auto p = _panel.config();
    p.pin_cs = 9; p.pin_rst = 14; p.pin_busy = -1;
    p.panel_width = 240; p.panel_height = 240; p.invert = true;
    _panel.config(p);

    auto l = _light.config();
    l.pin_bl = 46; l.invert = false; l.freq = 44100; l.pwm_channel = 1;
    _light.config(l); _panel.setLight(&_light);

    auto t = _touch.config();
    t.x_min = 0; t.x_max = 239; t.y_min = 0; t.y_max = 239;
    // shortcut: INT pin (5) unused, touch is polled over I2C; if touches are missed, try t.pin_int = 5.
    t.pin_int = -1; t.pin_rst = 13; t.bus_shared = false;
    t.offset_rotation = 0;  // if x/y come out rotated or mirrored vs. the display, try 1..7
    t.i2c_port = 0; t.i2c_addr = 0x15; t.pin_sda = 6; t.pin_scl = 7; t.freq = 400000;
    _touch.config(t); _panel.setTouch(&_touch);

    setPanel(&_panel);
  }
};

LGFX tft;
volatile int32_t encEdges = 0;
volatile uint8_t encState = 0;

// Gray-code transition table: index = (old AB << 2) | new AB; invalid jumps (bounce) count 0.
void IRAM_ATTR onEncoder() {
  static const int8_t T[16] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
  encState = ((encState << 2) | (digitalRead(ENC_A) << 1) | digitalRead(ENC_B)) & 0x0F;
  encEdges += T[encState];
}

// ---- Look: edit these ----
// Font sizes are baked into fonts.h. To change font or size, regenerate it:
//   python tools/otf2vlw.py TeleNeo-Bold.otf KnobSerial/fonts.h font_value:85 font_subline:43
// Each line is a horizontal band: TOP = band's top edge on screen, H = band height,
// BASE = text baseline inside the band. Bands must not overlap (screen is 240 px high).
// 43 px text: ascent 33 px above baseline, descent 11 below.
const int SUBLINE_TOP = 38, SUBLINE_H = 46, SUBLINE_BASE = 34;
// 85 px number: digits 58 px above baseline, descenders 15 below.
const int VALUE_TOP = 88, VALUE_H = 84, VALUE_BASE = 66;
const uint32_t BG_COLOR = 0x000000;
const uint32_t TEXT_COLOR = 0xE20074;
// --------------------------

const uint32_t bg = BG_COLOR, fg = TEXT_COLOR;  // short names used by the drawing code

// One off-screen band per line, each with its own anti-aliased font loaded once.
LGFX_Sprite valueBand(&tft), sublineBand(&tft), navBand(&tft);
// Chapter dots. The screen is round: at y=190 it is ~200 px wide, so 7 dots at 22 px spacing fit.
const int NAV_Y = 190, NAV_H = 20, NAV_R = 6, NAV_GAP = 22, NAV_MAX = 7;
String value = "--";
String subline = "";
int navActive = 0, navCount = 0;
bool dirty = true;

void renderNav() {
  navBand.fillScreen(bg);
  int x0 = 120 - (navCount - 1) * NAV_GAP / 2;
  for (int i = 1; i <= navCount; i++) {
    int x = x0 + (i - 1) * NAV_GAP, y = NAV_H / 2;
    navBand.fillSmoothCircle(x, y, NAV_R, fg);
    if (i != navActive) navBand.fillSmoothCircle(x, y, NAV_R - 2, bg);  // hollow = 2 px border
  }
}

void renderBand(LGFX_Sprite &band, const String &text, int baseline) {
  band.fillScreen(bg);
  band.setTextColor(fg, bg);  // anti-aliasing blends toward bg, so set both
  band.drawString(text, 120, baseline);
}

// Render all bands off-screen first (the slow part: text), then send the whole screen
// top to bottom in one uninterrupted sweep, so empty areas and text change together.
void redraw() {
  renderBand(sublineBand, subline, SUBLINE_BASE);
  renderBand(valueBand, value, VALUE_BASE);
  renderNav();

  struct { LGFX_Sprite *band; int top; } parts[] = {  // top to bottom, must not overlap
    {&sublineBand, SUBLINE_TOP}, {&valueBand, VALUE_TOP}, {&navBand, NAV_Y - NAV_H / 2}};
  tft.startWrite();
  int y = 0;
  for (auto &p : parts) {
    tft.fillRect(0, y, 240, p.top - y, bg);  // gap above this band
    p.band->pushSprite(0, p.top);
    y = p.top + p.band->height();
  }
  tft.fillRect(0, y, 240, 240 - y, bg);
  tft.endWrite();
}

void initBand(LGFX_Sprite &band, int h, const uint8_t *font) {
  // Internal RAM, not PSRAM: the display DMA reads PSRAM past the CPU cache and sent stale lines (stripes).
  band.setPsram(false);
  band.setColorDepth(16);
  if (!band.createSprite(240, h)) Serial.println("ERR,sprite alloc failed (out of RAM)");
  band.loadFont(font);
  band.setTextDatum(baseline_center);
}

void handleLine(const String &line) {
  String arg = line.substring(4);
  if (line.startsWith("VAL,") || line.startsWith("POS,")) value = arg;
  else if (line.startsWith("TXT,")) subline = arg;
  else if (line.startsWith("NAV,")) {
    int dash = arg.indexOf('-');
    if (dash < 0) return;
    navCount = constrain(arg.substring(dash + 1).toInt(), 0, NAV_MAX);
    navActive = arg.substring(0, dash).toInt();  // outside 1..count -> all hollow
  }
  else return;
  dirty = true;  // redraw once per loop, even if TD sends several lines at once
}

void setup() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE  // native USB serial (HWCDC), this board's COM port
  // Don't wait when the PC isn't reading (port closed or stale after replug): drop the line instead.
  // Waiting here made every message take the full timeout, so the whole loop crawled.
  Serial.setTxTimeoutMs(0);
#endif
  // Elecrow: "These two rails must remain enabled while the display is operating."
  pinMode(1, OUTPUT); digitalWrite(1, HIGH);
  pinMode(2, OUTPUT); digitalWrite(2, HIGH);

  // All lights off: RGB ring black, power light off.
  Adafruit_NeoPixel ring(LED_NUM, LED_PIN, NEO_GRB + NEO_KHZ800);
  ring.begin(); ring.clear(); ring.show();
  pinMode(POWER_LIGHT_PIN, OUTPUT); digitalWrite(POWER_LIGHT_PIN, POWER_LIGHT_OFF);

  pinMode(ENC_A, INPUT_PULLUP);
  pinMode(ENC_B, INPUT_PULLUP);
  pinMode(ENC_SW, INPUT_PULLUP);
  encState = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
  attachInterrupt(ENC_A, onEncoder, CHANGE);
  attachInterrupt(ENC_B, onEncoder, CHANGE);

  tft.init();
  tft.setBrightness(200);
  tft.fillScreen(BG_COLOR);
  initBand(valueBand, VALUE_H, font_value);
  initBand(sublineBand, SUBLINE_H, font_subline);
  navBand.setPsram(false);  // internal RAM, see initBand
  navBand.setColorDepth(16);
  if (!navBand.createSprite(240, NAV_H)) Serial.println("ERR,sprite alloc failed (out of RAM)");
}

void loop() {
  // Turn: send whole detents only, keep the remainder for next time.
  noInterrupts();
  int32_t detents = encEdges / EDGES_PER_DETENT;
  encEdges -= detents * EDGES_PER_DETENT;
  interrupts();
  if (detents) Serial.printf("ENC,%+d\n", (int)detents);

  // Press: 20 ms debounce. Assumes active-low (pull-up); if BTN is inverted, flip the !.
  static bool pressed = false;
  static uint32_t changedAt = 0;
  bool now = !digitalRead(ENC_SW);
  if (now != pressed && millis() - changedAt > 20) {
    pressed = now;
    changedAt = millis();
    Serial.printf("BTN,%d\n", pressed);
  }

  // Touch: poll every 10 ms, send only when the finger lands, moves or lifts.
  static uint32_t touchPolledAt = 0;
  static bool touching = false;
  static int32_t tx = 0, ty = 0;
  if (millis() - touchPolledAt >= 10) {
    touchPolledAt = millis();
    int32_t x, y;
    bool down = tft.getTouch(&x, &y);
    if (down && (!touching || x != tx || y != ty)) {
      tx = x; ty = y;
      Serial.printf("TCH,1,%d,%d\n", (int)x, (int)y);
    } else if (!down && touching) {
      Serial.printf("TCH,0,%d,%d\n", (int)tx, (int)ty);  // lift: last position
    }
    touching = down;
  }

  // Heartbeat: lets TD notice a dead connection (no HB for a few seconds) and reopen the port.
  static uint32_t hbAt = 0;
  if (millis() - hbAt >= 1000) { hbAt = millis(); Serial.print("HB\n"); }

  static String rx;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') { rx.trim(); handleLine(rx); rx = ""; }
    else if (rx.length() < 64) rx += c;  // cap length so junk input can't grow memory
  }

  if (dirty) { dirty = false; redraw(); }
}
