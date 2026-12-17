#include "display.h"

#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <Preferences.h>
#include <math.h>

#include "fonts.h"
#include "st77916_153_init.h"

namespace display {

// ---------------------------------------------------------------- panel

#define TFT_CS  9
#define TFT_SCK 12
#define TFT_D0  11
#define TFT_D1  4
#define TFT_D2  5
#define TFT_D3  6
#define TFT_RST 10
#define TFT_BL  40
#define BTN_PIN 0  // BOOT button

// The stock driver with the 1.53" init sequence instead of the 1.8" one.
class Panel153 : public Arduino_ST77916 {
 public:
  using Arduino_ST77916::Arduino_ST77916;

 protected:
  void tftInit() override {
    pinMode(_rst, OUTPUT);
    digitalWrite(_rst, HIGH);
    delay(100);
    digitalWrite(_rst, LOW);
    delay(ST77916_RST_DELAY);
    digitalWrite(_rst, HIGH);
    delay(ST77916_RST_DELAY);
    _bus->batchOperation(ST77916_153_INIT, sizeof(ST77916_153_INIT));
    invertDisplay(false);
  }
};

static Arduino_DataBus *bus = new Arduino_ESP32QSPI(TFT_CS, TFT_SCK, TFT_D0, TFT_D1, TFT_D2, TFT_D3);
static Arduino_GFX *gfx = new Panel153(bus, TFT_RST, 0, true /* IPS: colours need invert */);

// ---------------------------------------------------------------- colours

static constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

#define COL_BLACK    0x0000
#define COL_WHITE    0xFFFF
#define COL_GRAY     0x8410
#define COL_LTGRAY   0xBDF7
#define COL_LINE     0x2104
#define COL_RED      0xF800
#define COL_YELLOW   0xFFE0

// Same limits as the MSLink web page and app.
static uint16_t tempColour(float v, float warn, float red, uint16_t normal) {
  return v >= red ? COL_RED : v >= warn ? COL_YELLOW : normal;
}
static uint16_t vbatColour(float v, uint16_t normal) {
  return (v <= 11.4f || v > 15.0f) ? COL_RED : v <= 12.0f ? COL_YELLOW : normal;
}

// ---------------------------------------------------------------- state

static uint8_t curScreen = CLASSIC;
static bool demoOn = false;
static uint32_t demoStart = 0;
static Preferences prefs;
static uint16_t screenBg = COL_BLACK;

// Prints text centred on cx, clearing the old text's box first.
static void textCentred(int cx, int y, uint8_t size, uint16_t col, const char *s, int clearW) {
  gfx->fillRect(cx - clearW / 2, y, clearW, 8 * size, screenBg);
  gfx->setTextSize(size);
  gfx->setTextColor(col);
  gfx->setCursor(cx - (int)strlen(s) * 6 * size / 2, y);
  gfx->print(s);
}

// ================================================================ classic screen
//
// E46-style coolant gauge: the pivot sits low, a long tapered needle sweeps
// +-47 deg from vertical between a blue (cold) and a red (hot) flag. Battery
// and oil temperature sit left and right of the pivot, coolant below it.

#define PIV_X 179
#define PIV_Y 249
#define NEEDLE_TIP  150   // radius from the pivot
#define NEEDLE_TAIL 37    // length behind the pivot
#define SWEEP_DEG   47.0f // each side of vertical
#define TEMP_REST -100.0f // no data: needle rests on the left stop
#define TICK_R0 139
#define TICK_R1 170

// Moving parts are drawn into RAM buffers and sent in one go: no flicker, and
// no PSRAM needed. Two buffers are allocated once and shared by the screens:
#define POOL_A_PX (268 * 135)  // 72 KB
#define POOL_B_PX (92 * 78)    // 14 KB
static uint16_t *poolA = nullptr, *poolB = nullptr;

// A rectangle of the screen backed by a buffer.
struct Layer {
  int x, y, w, h;
  uint16_t *fb;
};
static void flush(const Layer &L) { gfx->draw16bitRGBBitmap(L.x, L.y, L.fb, L.w, L.h); }

// Classic screen:
//   0: the arc with ticks, flags and symbol, down to just above the pivot
//   1: the pivot and the needle's tail
// Battery and oil sit beside layer 1 and never touch the needle.
static Layer layers[2] = {{46, 80, 268, 135, nullptr}, {134, 215, 92, 78, nullptr}};
static bool layersOk = false;

static inline uint16_t blend(uint16_t bg, uint16_t fg, float a) {
  if (a >= 1.0f) return fg;
  if (a <= 0.0f) return bg;
  uint32_t k = (uint32_t)(a * 256.0f), j = 256 - k;
  uint32_t r = (((fg >> 11) & 31) * k + ((bg >> 11) & 31) * j) >> 8;
  uint32_t g = (((fg >> 5) & 63) * k + ((bg >> 5) & 63) * j) >> 8;
  uint32_t b = ((fg & 31) * k + (bg & 31) * j) >> 8;
  return (r << 11) | (g << 5) | b;
}

static inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// Runs fn(x, y) for every screen pixel of [x0,x1] x [y0,y1] inside the layer.
template <typename F>
static void forPixels(Layer &L, float x0, float y0, float x1, float y1, F fn) {
  int ax = max(L.x, (int)floorf(x0)), bx = min(L.x + L.w - 1, (int)ceilf(x1));
  int ay = max(L.y, (int)floorf(y0)), by = min(L.y + L.h - 1, (int)ceilf(y1));
  for (int y = ay; y <= by; y++) {
    uint16_t *row = L.fb + (y - L.y) * L.w - L.x;
    for (int x = ax; x <= bx; x++) fn(x, y, row[x]);
  }
}

// Anti-aliased thick segment from A to B, half-width hwA at A tapering to hwB at B.
static void segmentAA(Layer &L, float ax, float ay, float bx, float by, float hwA, float hwB, uint16_t col) {
  float dx = bx - ax, dy = by - ay, len = sqrtf(dx * dx + dy * dy);
  if (len < 0.01f) return;
  float ux = dx / len, uy = dy / len, m = max(hwA, hwB) + 1;
  forPixels(L, min(ax, bx) - m, min(ay, by) - m, max(ax, bx) + m, max(ay, by) + m, [&](int x, int y, uint16_t &p) {
    float px = x + 0.5f - ax, py = y + 0.5f - ay;
    float along = px * ux + py * uy, across = fabsf(px * uy - py * ux);
    float t = clamp01(along / len), hw = hwA + (hwB - hwA) * t;
    float cov = clamp01(hw - across + 0.5f) * clamp01(along + 0.5f) * clamp01(len - along + 0.5f);
    if (cov > 0) p = blend(p, col, cov);
  });
}

static void discAA(Layer &L, float cx, float cy, float r, uint16_t col) {
  forPixels(L, cx - r - 1, cy - r - 1, cx + r + 1, cy + r + 1, [&](int x, int y, uint16_t &p) {
    float d = hypotf(x + 0.5f - cx, y + 0.5f - cy);
    float cov = clamp01(r - d + 0.5f);
    if (cov > 0) p = blend(p, col, cov);
  });
}

static void rectFill(Layer &L, int x, int y, int w, int h, uint16_t col) {
  forPixels(L, x, y, x + w - 1, y + h - 1, [&](int, int, uint16_t &p) { p = col; });
}

// Needle calibration: {coolant C, degrees from vertical}, straight lines in
// between. Like the E46 cluster, the needle holds dead centre from 95 to 102 C.
// The flags span -43.5..-31 (blue) and 31..43.5 (red); ticks at +-15 and +-47.
static const float NEEDLE_CAL[][2] = {
  {0, -SWEEP_DEG},   // left stop
  {30, -31},         // end of the blue flag
  {60, -15},         // first line
  {95, 0},           // middle ...
  {102, 0},          // ... held from 95 to 102
  {107, 15},         // second line
  {110, 31},         // start of the red flag
  {120, SWEEP_DEG},  // right stop, all red
};

static float tempToDeg(float t) {
  const int n = sizeof(NEEDLE_CAL) / sizeof(NEEDLE_CAL[0]);
  if (t <= NEEDLE_CAL[0][0]) return NEEDLE_CAL[0][1];
  for (int i = 1; i < n; i++)
    if (t <= NEEDLE_CAL[i][0]) {
      const float *a = NEEDLE_CAL[i - 1], *b = NEEDLE_CAL[i];
      return a[1] + (t - a[0]) / (b[0] - a[0]) * (b[1] - a[1]);
    }
  return NEEDLE_CAL[n - 1][1];
}

// Coolant number colour: blue while cold, yellow from 107, red from 115.
static uint16_t coolantColour(float t, uint16_t normal) {
  return t >= 115 ? COL_RED : t >= 107 ? COL_YELLOW : t < 60 ? rgb(110, 155, 255) : normal;
}
// Polar around the pivot: deg 0 = straight up, positive = right.
static float polX(float r, float deg) { return PIV_X + r * sinf(deg * (float)M_PI / 180); }
static float polY(float r, float deg) { return PIV_Y - r * cosf(deg * (float)M_PI / 180); }

static void tick(Layer &L, float deg) {
  segmentAA(L, polX(TICK_R0, deg), polY(TICK_R0, deg), polX(TICK_R1, deg), polY(TICK_R1, deg), 2.4f, 2.4f, COL_WHITE);
}

// Coloured flag between two angles, with a fine dotted texture like the
// printed zones on the E46 cluster.
static void flag(Layer &L, float deg0, float deg1, uint16_t base, uint16_t mid, uint16_t light) {
  const float r0 = 141, r1 = 172, k = (float)M_PI / 180;
  float xs[4] = {polX(r0, deg0), polX(r1, deg0), polX(r0, deg1), polX(r1, deg1)};
  float ys[4] = {polY(r0, deg0), polY(r1, deg0), polY(r0, deg1), polY(r1, deg1)};
  float x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
  for (int i = 0; i < 4; i++) { x0 = min(x0, xs[i]); x1 = max(x1, xs[i]); y0 = min(y0, ys[i]); y1 = max(y1, ys[i]); }
  forPixels(L, x0 - 2, y0 - 2, x1 + 2, y1 + 2, [&](int x, int y, uint16_t &p) {
    float dx = x + 0.5f - PIV_X, dy = PIV_Y - (y + 0.5f), r = hypotf(dx, dy);
    float deg = atan2f(dx, dy) / k;
    float inside = min(min(r - r0, r1 - r), min((deg - deg0) * k * r, (deg1 - deg) * k * r));
    float cov = clamp01(inside + 0.5f);
    if (cov <= 0) return;
    int cx = x % 3, cy = y % 3;  // 3x3 cell: bright centre, softer cross, base corners
    uint16_t c = (cx == 1 && cy == 1) ? light : (cx == 1 || cy == 1) ? mid : base;
    p = blend(p, c, cov);
  });
}

static void wave(Layer &L, float x0, float x1, float y, float amp, float period) {
  float px = x0, py = y;
  for (float x = x0 + 1; x <= x1; x += 1) {
    float ny = y - amp * sinf((x - x0) * 2 * (float)M_PI / period);
    segmentAA(L, px, py, x, ny, 1.2f, 1.2f, COL_WHITE);
    px = x;
    py = ny;
  }
}

// Thermometer in water: stem with a comb on its right, two wavy lines across.
static void coolantSymbol(Layer &L) {
  const float cx = 180;
  discAA(L, cx, 134.5f, 3.2f, COL_WHITE);
  segmentAA(L, cx, 134.5f, cx, 169, 3.2f, 3.2f, COL_WHITE);
  for (int i = 0; i < 3; i++) rectFill(L, cx + 5, 136 + i * 9, 9, 3, COL_WHITE);
  for (float y : {165.0f, 173.0f}) {
    wave(L, cx - 29, cx - 7, y, 2.0f, 11);
    wave(L, cx + 7, cx + 27, y, 2.0f, 11);
  }
}

static void drawNeedle(Layer &L, float deg) {
  segmentAA(L, polX(-NEEDLE_TAIL, deg), polY(-NEEDLE_TAIL, deg), polX(NEEDLE_TIP, deg), polY(NEEDLE_TIP, deg),
            5.4f, 2.0f, COL_WHITE);
}

static float shownDeg = -999;

static void renderDial(float deg) {
  if (!layersOk) return;
  static const uint16_t FLAG_B = rgb(25, 70, 200), FLAG_B_MID = rgb(45, 100, 235), FLAG_B_LT = rgb(110, 155, 255);
  static const uint16_t FLAG_R = rgb(165, 10, 20), FLAG_R_MID = rgb(215, 30, 40), FLAG_R_LT = rgb(255, 95, 100);
  for (Layer &L : layers) {
    memset(L.fb, 0, L.w * L.h * 2);
    for (float d : {-SWEEP_DEG, -15.0f, 15.0f, SWEEP_DEG}) tick(L, d);
    flag(L, -SWEEP_DEG + 3.5f, -31.0f, FLAG_B, FLAG_B_MID, FLAG_B_LT);
    flag(L, 31.0f, SWEEP_DEG - 3.5f, FLAG_R, FLAG_R_MID, FLAG_R_LT);
    coolantSymbol(L);
    discAA(L, PIV_X, PIV_Y, 21.5f, rgb(52, 56, 72));
    drawNeedle(L, deg);
    flush(L);
  }
  shownDeg = deg;
}

static float needleDeg = -SWEEP_DEG;

static void updateNeedle(float temp) {
  float target = tempToDeg(temp);
  float diff = target - needleDeg;
  needleDeg = fabsf(diff) < 0.1f ? target : needleDeg + diff * 0.18f;
  if (fabsf(needleDeg - shownDeg) >= 0.15f) renderDial(needleDeg);
}

// Static icons (drawn once, straight to the panel)
static void batteryIcon(int cx, int top) {
  int x = cx - 21, y = top + 6;
  gfx->drawRect(x, y, 42, 20, COL_WHITE);
  gfx->drawRect(x + 1, y + 1, 40, 18, COL_WHITE);
  gfx->fillRect(x + 5, top + 1, 8, 5, COL_WHITE);
  gfx->fillRect(x + 29, top + 1, 8, 5, COL_WHITE);
  gfx->fillRect(x + 6, y + 9, 9, 2, COL_WHITE);   // -
  gfx->fillRect(x + 27, y + 9, 9, 2, COL_WHITE);  // +
  gfx->fillRect(x + 30, y + 6, 2, 9, COL_WHITE);
}

static void oilIcon(int cx, int cy) {
  int ox = cx - 8;
  gfx->drawCircle(ox, cy, 13, COL_WHITE);
  gfx->drawCircle(ox, cy, 12, COL_WHITE);
  gfx->fillRect(ox + 7, cy - 8, 8, 17, COL_BLACK);  // open on the right, where the waves run out
  for (int row = -1; row <= 1; row++)
    for (int x = 0; x <= 28; x++) {
      int y = cy + row * 5 + (int)lroundf(1.5f * sinf(x * 2 * (float)M_PI / 10));
      gfx->drawPixel(ox - 1 + x, y, COL_WHITE);
      gfx->drawPixel(ox - 1 + x, y + 1, COL_WHITE);
    }
}

#define SIDE_Y   224  // battery / oil value text
#define LEFT_CX  96
#define RIGHT_CX 268
#define MAIN_Y   296
static int vbatShown = INT32_MIN, oilShown = INT32_MIN, mainShown = INT32_MIN;

static void drawSideReadouts(const Values &v) {
  int k = v.vbatOk ? (int)lroundf(v.vbat * 10) * 4 + (vbatColour(v.vbat, 0) == COL_RED) * 2 + (vbatColour(v.vbat, 0) == COL_YELLOW) : INT32_MIN + 1;
  if (k != vbatShown) {
    vbatShown = k;
    char b[12];
    if (v.vbatOk) snprintf(b, sizeof(b), "%.1fV", v.vbat);
    else strcpy(b, "--.-V");
    textCentred(LEFT_CX, SIDE_Y, 2, v.vbatOk ? vbatColour(v.vbat, COL_WHITE) : COL_GRAY, b, 64);
  }
  k = v.oilOk ? (int)lroundf(v.oil) * 4 + (v.oil >= 125) * 2 + (v.oil >= 120) : INT32_MIN + 1;
  if (k != oilShown) {
    oilShown = k;
    char b[12];
    if (v.oilOk) snprintf(b, sizeof(b), "%d\xF7" "C", (int)lroundf(v.oil));
    else strcpy(b, "--\xF7" "C");
    textCentred(RIGHT_CX, SIDE_Y, 2, v.oilOk ? tempColour(v.oil, 120, 125, COL_WHITE) : COL_GRAY, b, 64);
  }
}

static void drawMainReadout(bool ok, float t) {
  uint16_t col = ok ? coolantColour(t, COL_WHITE) : COL_GRAY;
  int k = ok ? (int)lroundf(t) * 65536 + col : INT32_MIN + 1;
  if (k == mainShown) return;
  mainShown = k;
  char b[12];
  if (ok) snprintf(b, sizeof(b), "%d\xF7" "C", (int)lroundf(t));
  else strcpy(b, "--\xF7" "C");
  textCentred(180, MAIN_Y, 3, col, b, 110);
}

static void drawClassicStatic() {
  gfx->fillScreen(COL_BLACK);
  batteryIcon(LEFT_CX, 244);
  oilIcon(RIGHT_CX, 259);
  shownDeg = -999;
  vbatShown = oilShown = mainShown = INT32_MIN;
  renderDial(needleDeg);
}

// ================================================================ digital screen

#define DW  32  // digit width
#define DH  56  // digit height
#define DT  6   // segment thickness
#define DG  1   // gap between segments
#define DSP 8   // space between digits
#define BLOCK_W (3 * DW + 2 * DSP + 26)  // 3 digits + unit

static const uint8_t SEG7[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
#define SEG_MINUS 0x40

static void seg(int x, int y, int w, int h, bool on, uint16_t col) {
  gfx->fillRect(x, y, w, h, on ? col : COL_BLACK);  // unlit segments stay black
}

// Bits: a=top b=top-right c=bottom-right d=bottom e=bottom-left f=top-left g=middle
static void drawDigit(int x, int y, uint8_t s, uint16_t col) {
  const int midY = y + DH / 2 - DT / 2, hx = x + DT + DG, hw = DW - 2 * DT - 2 * DG;
  const int tY = y + DT + DG, tH = midY - DG - tY;
  const int bY = midY + DT + DG, bH = y + DH - DT - DG - bY;
  seg(hx, y, hw, DT, s & 0x01, col);
  seg(x + DW - DT, tY, DT, tH, s & 0x02, col);
  seg(x + DW - DT, bY, DT, bH, s & 0x04, col);
  seg(hx, y + DH - DT, hw, DT, s & 0x08, col);
  seg(x, bY, DT, bH, s & 0x10, col);
  seg(x, tY, DT, tH, s & 0x20, col);
  seg(hx, midY, hw, DT, s & 0x40, col);
}

struct Cell {
  const char *label;
  bool volts;  // one decimal and "V", else whole degrees C
  int cx, y;   // centre x, top of the digits
  uint8_t shownSegs[3];
  uint16_t shownCol;
  int8_t shownDp;
};

static Cell cells[4] = {
  {"COOLANT", false, 102, 98},
  {"OIL",     false, 258, 98},
  {"INTAKE",  false, 102, 220},
  {"BATTERY", true,  258, 220},
};

static void drawCellStatic(Cell &c) {
  gfx->setTextSize(2);
  gfx->setTextColor(COL_LTGRAY);
  gfx->setCursor(c.cx - (int)strlen(c.label) * 6, c.y - 24);
  gfx->print(c.label);
  int x0 = c.cx - BLOCK_W / 2;
  gfx->setTextColor(COL_GRAY);
  gfx->setCursor(x0 + 3 * DW + 2 * DSP + 4, c.y + DH - 16);
  if (c.volts) gfx->print("V");
  else { gfx->print((char)247); gfx->print("C"); }
  memset(c.shownSegs, 0xFF, 3);  // force a full draw
  c.shownDp = -1;
}

static void drawCellValue(Cell &c, bool ok, float v, uint16_t col) {
  uint8_t d[3] = {0, 0, 0};
  if (!ok) {
    d[1] = d[2] = SEG_MINUS;
  } else if (c.volts) {
    int n = constrain((int)lroundf(v * 10), 0, 999);
    if (n >= 100) d[0] = SEG7[n / 100];
    d[1] = SEG7[n / 10 % 10];
    d[2] = SEG7[n % 10];
  } else {
    int n = constrain((int)lroundf(v), -99, 199), a = abs(n);
    d[2] = SEG7[a % 10];
    if (a >= 10) d[1] = SEG7[a / 10 % 10];
    if (a >= 100) d[0] = SEG7[a / 100];
    if (n < 0) d[a >= 10 ? 0 : 1] = SEG_MINUS;
  }
  int x0 = c.cx - BLOCK_W / 2;
  bool colChanged = col != c.shownCol;
  for (int i = 0; i < 3; i++)  // only the digits that changed
    if (colChanged || d[i] != c.shownSegs[i]) drawDigit(x0 + i * (DW + DSP), c.y, d[i], col);
  if (c.volts && (colChanged || c.shownDp != (int8_t)ok))  // decimal point after the 2nd digit
    seg(x0 + 2 * DW + DSP + (DSP - DT) / 2, c.y + DH - DT, DT, DT, ok, col);
  memcpy(c.shownSegs, d, 3);
  c.shownCol = col;
  c.shownDp = ok;
}

static void drawDigitalStatic() {
  gfx->fillScreen(COL_BLACK);
  gfx->drawFastVLine(180, 70, 220, COL_LINE);
  gfx->drawFastHLine(40, 180, 280, COL_LINE);
  for (Cell &c : cells) drawCellStatic(c);
}

// ================================================================ rpm screen
//
// A ring around the edge (270 deg, open at the bottom) fills with engine speed;
// rpm and road speed sit in the middle in Montserrat. The ring is drawn
// analytically in strips through poolB, so only the part that changed is sent.

#define RING_R    143.0f
#define RING_HW   7.5f     // half the ring's thickness
#define RING_DEG  135.0f   // each side of vertical
#define RPM_MAX   7000.0f
#define RPM_BG    rgb(26, 29, 36)
#define RPM_TRACK rgb(62, 110, 225)

// Middle text box, inside the ring. Rendered in poolA.
static Layer rpmText = {76, 104, 208, 146, nullptr};
static float ringDeg = -999;  // progress end now on screen; -999 = no progress
static uint16_t ringCol = 0;

// Same limits as the web page and app (warn 6200, red 6500).
static uint16_t rpmColour(float rpm) {
  return rpm >= 6500 ? COL_RED : rpm >= 6200 ? COL_YELLOW : rgb(185, 245, 205);
}

// Coverage of an arc band at radius RING_R from deg a0 to a1, round caps.
static float arcCov(float dx, float dy, float r, float deg, float a0, float a1) {
  float d;
  if (deg >= a0 && deg <= a1) {
    d = fabsf(r - RING_R);
  } else {
    // outside the arc: distance to the nearer end cap (by distance, since the
    // angle wraps at the bottom gap)
    float k = (float)M_PI / 180;
    float d0 = hypotf(dx - RING_R * sinf(a0 * k), dy - RING_R * cosf(a0 * k));
    float d1 = hypotf(dx - RING_R * sinf(a1 * k), dy - RING_R * cosf(a1 * k));
    d = min(d0, d1);
  }
  return clamp01(RING_HW - d + 0.5f);
}

static uint16_t ringPixel(int x, int y, float progDeg, uint16_t progCol) {
  float dx = x + 0.5f - 180, dy = 180 - (y + 0.5f), r = sqrtf(dx * dx + dy * dy);
  if (fabsf(r - RING_R) > RING_HW + 1) return RPM_BG;
  float deg = atan2f(dx, dy) * 180 / (float)M_PI;
  uint16_t c = blend(RPM_BG, RPM_TRACK, arcCov(dx, dy, r, deg, -RING_DEG, RING_DEG));
  if (progDeg > -900) c = blend(c, progCol, arcCov(dx, dy, r, deg, -RING_DEG, progDeg));
  return c;
}

// Renders the ring into the screen rectangle, in strips through poolB.
static void renderRingRect(int x0, int y0, int x1, int y1, float progDeg, uint16_t progCol) {
  x0 = max(0, x0); y0 = max(0, y0); x1 = min(359, x1); y1 = min(359, y1);
  int w = x1 - x0 + 1, rows = POOL_B_PX / w;
  for (int sy = y0; sy <= y1; sy += rows) {
    int h = min(rows, y1 - sy + 1);
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        int px = x0 + x, py = sy + y;
        // leave the text box alone; it is drawn from poolA
        bool inText = px >= rpmText.x && px < rpmText.x + rpmText.w && py >= rpmText.y && py < rpmText.y + rpmText.h;
        poolB[y * w + x] = inText ? RPM_BG : ringPixel(px, py, progDeg, progCol);
      }
    gfx->draw16bitRGBBitmap(x0, sy, poolB, w, h);
  }
}

static void ringBounds(float a0, float a1, int &x0, int &y0, int &x1, int &y1) {
  float m = RING_HW + 2, k = (float)M_PI / 180, fx0 = 1e9, fy0 = 1e9, fx1 = -1e9, fy1 = -1e9;
  for (float a = a0;; a += 2) {
    if (a > a1) a = a1;
    float px = 180 + RING_R * sinf(a * k), py = 180 - RING_R * cosf(a * k);
    fx0 = min(fx0, px); fx1 = max(fx1, px); fy0 = min(fy0, py); fy1 = max(fy1, py);
    if (a >= a1) break;
  }
  x0 = (int)(fx0 - m); y0 = (int)(fy0 - m); x1 = (int)(fx1 + m); y1 = (int)(fy1 + m);
}

static void updateRing(bool ok, float rpm) {
  float target = ok ? -RING_DEG + constrain(rpm / RPM_MAX, 0.0f, 1.0f) * 2 * RING_DEG : -999;
  uint16_t col = rpmColour(rpm);
  float next = target;
  if (ok && ringDeg > -900) {  // ease, so the ring sweeps instead of jumping
    float diff = target - ringDeg;
    next = fabsf(diff) < 0.5f ? target : ringDeg + diff * 0.35f;
  }
  if (fabsf(next - ringDeg) < 0.3f && col == ringCol) return;
  int x0, y0, x1, y1;
  if (col != ringCol || next < -900 || ringDeg < -900) {
    ringBounds(-RING_DEG, RING_DEG, x0, y0, x1, y1);  // whole ring
  } else {
    ringBounds(min(next, ringDeg), max(next, ringDeg), x0, y0, x1, y1);
  }
  renderRingRect(x0, y0, x1, y1, next, col);
  ringDeg = next;
  ringCol = col;
}

// Anti-aliased text from fonts.h into a layer; x is the left of the pen.
static int textWidthAA(const AAFont &f, const char *s) {
  int w = 0;
  for (; *s; s++) {
    const char *p = strchr(f.chars, *s);
    if (p) w += f.glyphs[p - f.chars].adv;
  }
  return w;
}

static void drawTextAA(Layer &L, const AAFont &f, int x, int baseline, const char *s, uint16_t col) {
  for (; *s; s++) {
    const char *p = strchr(f.chars, *s);
    if (!p) continue;
    const AAGlyph &g = f.glyphs[p - f.chars];
    for (int gy = 0; gy < g.h; gy++)
      for (int gx = 0; gx < g.w; gx++) {
        int i = gy * g.w + gx;
        uint8_t a = f.bits[g.offset + i / 2];
        a = (i & 1) ? (a & 15) : (a >> 4);
        if (!a) continue;
        int px = x + g.x + gx - L.x, py = baseline + g.y + gy - L.y;
        if (px < 0 || py < 0 || px >= L.w || py >= L.h) continue;
        uint16_t &d = L.fb[py * L.w + px];
        d = blend(d, col, a / 15.0f);
      }
    x += g.adv;
  }
}

static int rpmTextShown = INT32_MIN, speedTextShown = INT32_MIN;

static void updateRpmText(const Values &v) {
  int rk = v.rpmOk ? (int)lroundf(v.rpm / 10) : -1, sk = v.speedOk ? (int)lroundf(v.speed) : -1;
  if (rk == rpmTextShown && sk == speedTextShown) return;
  rpmTextShown = rk;
  speedTextShown = sk;
  Layer &L = rpmText;
  for (int i = 0; i < L.w * L.h; i++) L.fb[i] = RPM_BG;
  const char *label = "ENGINE RPM";
  drawTextAA(L, FONT_LABEL, 180 - textWidthAA(FONT_LABEL, label) / 2, 128, label, rgb(220, 225, 235));
  char b[16];
  if (v.rpmOk) snprintf(b, sizeof(b), "%d", rk * 10);
  else strcpy(b, "---");
  drawTextAA(L, FONT_BIG, 180 - textWidthAA(FONT_BIG, b) / 2, 202, b, v.rpmOk ? COL_WHITE : COL_GRAY);
  if (v.speedOk) snprintf(b, sizeof(b), "%d km/h", sk);
  else strcpy(b, "--- km/h");
  drawTextAA(L, FONT_UNIT, 180 - textWidthAA(FONT_UNIT, b) / 2, 240, b, rgb(220, 225, 235));
  flush(L);
}

static void drawRpmStatic() {
  rpmText.fb = poolA;
  screenBg = RPM_BG;
  ringDeg = -999;
  ringCol = 0;
  rpmTextShown = speedTextShown = INT32_MIN;
  if (!layersOk) { gfx->fillScreen(RPM_BG); return; }
  renderRingRect(0, 0, 359, 359, -999, 0);  // background and empty track, all of it
}

// ================================================================ demo

// Made up but plausible: a 2-minute loop of start, warm-up, a hot spell and back.
static Values demoValues() {
  float t = fmodf((millis() - demoStart) / 1000.0f, 120.0f);
  Values v;
  v.coolant = 20.0f + 78.0f * (1.0f - expf(-t / 16.0f));
  if (t > 70.0f && t < 100.0f) v.coolant += 20.0f * sinf((t - 70.0f) / 30.0f * (float)M_PI);
  v.oil = 28.0f + 72.0f * (1.0f - expf(-t / 26.0f));
  if (t > 75.0f && t < 110.0f) v.oil += 24.0f * sinf((t - 75.0f) / 35.0f * (float)M_PI);
  v.iat = 31.0f + 5.0f * sinf(t / 9.0f) + (t > 70.0f && t < 100.0f ? 12.0f : 0.0f);
  v.vbat = t < 2.0f ? 10.9f : 14.1f + 0.08f * sinf(t * 1.7f);
  // idle, a few pulls through the gears, one to the limiter at 40-48 s
  v.rpm = t < 1.5f ? 250 : 850 + 120 * sinf(t * 2.1f);
  float pull = fmodf(t, 20.0f);
  if (t > 10 && pull < 6) v.rpm = 1500 + pull / 6 * (t > 40 && t < 60 ? 5200 : 3200);
  v.speed = t > 10 ? 35 + 25 * sinf(t / 13) + (pull < 6 ? pull * 6 : 0) : 0;
  v.coolantOk = v.oilOk = v.iatOk = v.vbatOk = v.rpmOk = v.speedOk = true;
  return v;
}

static int demoShown = -1;

static void drawDemoLabel() {
  if ((int)demoOn == demoShown) return;
  demoShown = demoOn;
  // Classic: top centre, above the needle's reach. Others: bottom centre.
  textCentred(180, curScreen == CLASSIC ? 52 : curScreen == RPM ? 300 : 306, 2, COL_RED, demoOn ? "DEMO" : "", 52);
}

// ================================================================ public

static void drawScreen() {
  screenBg = COL_BLACK;
  if (curScreen == CLASSIC) drawClassicStatic();
  else if (curScreen == RPM) drawRpmStatic();
  else drawDigitalStatic();
  demoShown = -1;
}

void begin() {
  pinMode(BTN_PIN, INPUT_PULLUP);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);
  gfx->begin();
  gfx->fillScreen(COL_BLACK);

  poolA = (uint16_t *)malloc(POOL_A_PX * 2);
  poolB = (uint16_t *)malloc(POOL_B_PX * 2);
  layersOk = poolA && poolB;
  layers[0].fb = poolA;
  layers[1].fb = poolB;
  if (layersOk) {
    Serial.printf("display: dial layers ok, %u bytes heap left\n", (unsigned)ESP.getFreeHeap());
  } else {
    Serial.println("display: not enough RAM for the dial layers");
    textCentred(180, 120, 2, COL_RED, "NO RAM FOR DIAL", 200);
  }

  prefs.begin("gauge", false);
  curScreen = prefs.getUChar("screen", CLASSIC);
  if (curScreen >= SCREEN_COUNT) curScreen = CLASSIC;
  drawScreen();
  if (curScreen == CLASSIC) {  // needle sweep, like the cluster at ignition on
    for (int i = 0; i <= 30; i++) { renderDial(-SWEEP_DEG + 2 * SWEEP_DEG * i / 30); delay(6); }
    delay(150);
    for (int i = 30; i >= 0; i--) { renderDial(-SWEEP_DEG + 2 * SWEEP_DEG * i / 30); delay(6); }
    needleDeg = -SWEEP_DEG;
  }
}

void setScreen(uint8_t s) {
  if (s >= SCREEN_COUNT || s == curScreen) return;
  curScreen = s;
  prefs.putUChar("screen", s);
  drawScreen();
}

uint8_t screen() { return curScreen; }

void setDemo(bool on) {
  if (on && !demoOn) demoStart = millis();
  demoOn = on;
}

bool demo() { return demoOn; }

static void pollButton() {
  static bool down = false, held = false;
  static uint32_t downAt = 0;
  bool pressed = digitalRead(BTN_PIN) == LOW;
  if (pressed && !down) {
    down = true;
    held = false;
    downAt = millis();
  } else if (pressed && !held && millis() - downAt > 1000) {
    held = true;
    setDemo(!demoOn);
  } else if (!pressed && down) {
    down = false;
    if (!held && millis() - downAt > 30) setScreen((curScreen + 1) % SCREEN_COUNT);
  }
}

void update(const Values &live) {
  pollButton();
  const Values v = demoOn ? demoValues() : live;
  if (curScreen == CLASSIC) {
    updateNeedle(v.coolantOk ? v.coolant : TEMP_REST);
    drawSideReadouts(v);
    drawMainReadout(v.coolantOk, v.coolant);
  } else if (curScreen == RPM) {
    if (layersOk) {
      updateRing(v.rpmOk, v.rpm);
      updateRpmText(v);
    }
  } else {
    drawCellValue(cells[0], v.coolantOk, v.coolant, coolantColour(v.coolant, COL_WHITE));
    drawCellValue(cells[1], v.oilOk, v.oil, tempColour(v.oil, 120, 125, COL_WHITE));
    drawCellValue(cells[2], v.iatOk, v.iat, tempColour(v.iat, 55, 65, COL_WHITE));
    drawCellValue(cells[3], v.vbatOk, v.vbat, vbatColour(v.vbat, COL_WHITE));
  }
  drawDemoLabel();
}

}  // namespace display
