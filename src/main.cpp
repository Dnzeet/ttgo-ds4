// Tes kontroler Bluetooth (DualShock 4 dll.) untuk LilyGo T-Display (TTGO, ESP32 biasa)
// UI: Tactile OP-1 + Console HUD Button Matrix (240x135 ST7789)
// Bluepad32: ESP32 scan sendiri, DS4 dipairing dengan PS+Share.
//
// Tombol atas (GPIO35):  tahan = scroll mundur (mulai 0,45 dtk, ulang tiap 0,42 dtk) | dobel klik (< 450 ms) = power off
// Tombol bawah (GPIO0):  klik = pilih/aksi | tahan = scroll maju (mulai 0,45 dtk, ulang tiap 0,42 dtk)
//   Aksi klik bawah per halaman:
//   STATUS: ganti kontroler | TOMBOL: reset tes | TRIGGER: reset puncak | STIK: ganti mode (jejak/sirkular/deadzone)
//   GETAR: ganti pola | OUTPUT: ganti warna/mode | STATS: reset jeda maks
//   SETELAN: klik = ubah nilai baris aktif, dobel klik = pindah baris
//   menyalakan: tekan tombol atas sekali

#include <Arduino.h>
#include <math.h>
#include <stdarg.h>
#include <Preferences.h>
#include <esp_sleep.h>
#include <TFT_eSPI.h>
#include <Bluepad32.h>

#define HOLD_MS 450    // tahan selama ini: mulai pindah halaman (ms)
#define REPEAT_MS 420  // selama masih ditahan: pindah halaman lagi tiap ini (scroll)
#define BTN_TOP 35
#define BTN_BOTTOM 0
#define BAT_ADC 34
#define BAT_EN 14

TFT_eSPI tft;
Preferences prefs;
ControllerPtr myControllers[BP32_MAX_GAMEPADS];

// ---------- warna & tema ----------
#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
struct Theme { uint16_t bg, bar, panel, trk, off, dim, txt, sub, acc, ok, warn, bad, pink, fx, fo, ft; };
static const Theme THEMES[3] = {
  // 0 Tactile OP-1 (Default)
  {RGB(18, 18, 18), RGB(28, 28, 28), RGB(24, 24, 27), RGB(39, 39, 42), RGB(63, 63, 70), RGB(113, 113, 122),
   RGB(244, 244, 245), RGB(161, 161, 170), RGB(255, 85, 0), RGB(34, 197, 94), RGB(250, 204, 21),
   RGB(239, 68, 68), RGB(236, 72, 153), RGB(96, 165, 250), RGB(248, 113, 113), RGB(74, 222, 128)},
  // 1 AMOLED Mono: hitam murni, panel abu arang, aksen putih
  {RGB(0, 0, 0), RGB(12, 12, 12), RGB(21, 21, 21), RGB(38, 38, 38), RGB(52, 52, 52), RGB(84, 84, 84),
   RGB(242, 242, 242), RGB(154, 154, 154), RGB(255, 255, 255), RGB(124, 224, 138), RGB(255, 190, 60),
   RGB(255, 90, 90), RGB(200, 200, 200), RGB(235, 235, 235), RGB(190, 190, 190), RGB(150, 150, 150)},
  // 2 Sky Light: tema terang
  {RGB(242, 247, 251), RGB(220, 232, 245), RGB(255, 255, 255), RGB(210, 221, 235), RGB(203, 213, 225), RGB(148, 163, 184),
   RGB(15, 23, 42), RGB(100, 116, 139), RGB(37, 99, 235), RGB(22, 163, 74), RGB(217, 119, 6),
   RGB(220, 38, 38), RGB(219, 39, 119), RGB(37, 99, 235), RGB(220, 38, 38), RGB(22, 163, 74)}};
static uint8_t themeIdx = 0;
static uint16_t C_BG, C_BAR, C_PANEL, C_TRK, C_OFF, C_DIM, C_TXT, C_SUB, C_ACC, C_OK, C_WARN, C_BAD, C_PINK,
    C_FX, C_FO, C_FT;

static void applyTheme(uint8_t i) {
  const Theme &t = THEMES[i];
  C_BG = t.bg; C_BAR = t.bar; C_PANEL = t.panel; C_TRK = t.trk; C_OFF = t.off; C_DIM = t.dim;
  C_TXT = t.txt; C_SUB = t.sub; C_ACC = t.acc; C_OK = t.ok; C_WARN = t.warn; C_BAD = t.bad;
  C_PINK = t.pink; C_FX = t.fx; C_FO = t.fo; C_FT = t.ft;
}

// ---------- halaman ----------
enum { P_STATUS, P_BUTTONS, P_TRIGGER, P_STICK, P_SENSOR, P_VIBRATE, P_OUTPUT, P_SETTINGS, P_STATS, NPAGES };
static const char *TITLES_ID[NPAGES] = {"STATUS", "TOMBOL", "TRIGGER", "STIK", "SENSOR", "GETAR", "OUTPUT", "SETELAN", "STATS"};
static const char *TITLES_EN[NPAGES] = {"STATUS", "BUTTONS", "TRIGGER", "STICKS", "SENSORS", "RUMBLE", "OUTPUT", "SETTINGS", "STATS"};
#define TITLE(i) (lang ? TITLES_EN[i] : TITLES_ID[i])
static uint8_t page = 0;
static uint8_t lang = 0;  // 0 = Indonesia, 1 = English
#define T(id, en) (lang ? (en) : (id))

// ---------- pilihan output: 10 warna default (disimpan) + 3 mode ----------
struct Preset { const char *name, *en; uint8_t r, g, b; };
static const Preset PRESETS[] = {
  {"Biru", "Blue", 0, 0, 255},       {"Merah", "Red", 255, 0, 0},      {"Hijau", "Green", 0, 255, 0},
  {"Ungu", "Purple", 140, 0, 255},   {"Kuning", "Yellow", 255, 190, 0}, {"Cyan", "Cyan", 0, 255, 255},
  {"Putih", "White", 255, 255, 255}, {"Oranye", "Orange", 255, 70, 0}, {"Pink", "Pink", 255, 0, 120},
  {"Mati", "Off", 0, 0, 0}};
#define PNAME(i) (lang ? PRESETS[i].en : PRESETS[i].name)
static const uint8_t NPRESET = sizeof(PRESETS) / sizeof(PRESETS[0]);
static const uint8_t NSEL = NPRESET + 3;
static const char *MODE_ID[3] = {"Stik", "Pelangi", "Default"};
static const char *MODE_EN[3] = {"Stick", "Rainbow", "Default"};
#define MODE_NAME(i) (lang ? MODE_EN[i] : MODE_ID[i])
static uint8_t sel = 0;

// ---------- statistik ----------
static uint32_t evCount = 0, lastEvMs = 0, maxGap = 0;
static uint32_t connCount = 0, discCount = 0;
static uint32_t evPerSec = 0, prevEv = 0, prevEvT = 0;
static uint32_t forgetMsgUntil = 0;

// ---------- lampu latar PWM ----------
static uint8_t brightPct = 100;
#define BL_CH 0

static void backlightInit() {
  ledcSetup(BL_CH, 5000, 8);
  ledcAttachPin(TFT_BL, BL_CH);
}

static void setBacklight(uint8_t pct) {
  ledcWrite(BL_CH, (uint32_t)pct * 255 / 100);
}

// ---------- pola getar ----------
static uint8_t vibeMode = 0;
static uint8_t curStrong = 0, curWeak = 0;
static const char *VIBE_ID[7] = {"Mati", "Ringan", "Sedang", "Kuat", "Denyut", "Gantian", "Trigger"};
static const char *VIBE_EN[7] = {"Off", "Light", "Medium", "Strong", "Pulse", "Alternate", "Trigger"};
#define VIBE_NAME(i) (lang ? VIBE_EN[i] : VIBE_ID[i])

// ---------- cache gambar anti-kedip ----------
static char tc_s[12][32];

static void clearTextCache() {
  for (int i = 0; i < 12; i++) tc_s[i][0] = 0;
}

static void put(uint8_t id, int x, int y, uint8_t font, uint8_t datum, uint16_t fg, uint16_t bg, int pad,
                const char *fmt, ...) {
  char buf[32];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (strcmp(tc_s[id], buf) == 0) return;
  strcpy(tc_s[id], buf);
  tft.setTextDatum(datum);
  tft.setTextColor(fg, bg);
  tft.setTextPadding(pad);
  tft.drawString(buf, x, y, font);
}

static void hbar(int x, int y, int w, int h, int &prev, int val, int vmax, uint16_t col, uint16_t bg) {
  int f = val <= 0 ? 0 : (val >= vmax ? w : (int)((long)val * w / vmax));
  if (f == prev) return;
  if (prev < 0) {
    tft.fillRect(x, y, w, h, bg);
    if (f > 0) tft.fillRect(x, y, f, h, col);
  } else if (f > prev) {
    tft.fillRect(x + prev, y, f - prev, h, col);
  } else {
    tft.fillRect(x + f, y, prev - f, h, bg);
  }
  prev = f;
}

// Tactile OP-1 segmented horizontal LED bar
static void segHbar(int x, int y, int nSeg, int segW, int gap, int h, int &prevSeg, int val, int vmax, uint16_t col, uint16_t bg) {
  int lit = val <= 0 ? 0 : (val >= vmax ? nSeg : (int)(((long)val * nSeg + vmax - 1) / vmax));
  if (lit == prevSeg) return;
  for (int i = 0; i < nSeg; i++) {
    bool on = i < lit;
    if (prevSeg < 0 || (on != (i < prevSeg))) {
      tft.fillRect(x + i * (segW + gap), y, segW, h, on ? col : bg);
    }
  }
  prevSeg = lit;
}

// Tactile OP-1 segmented vertical LED bar (bottom-up)
static void segVbar(int x, int y, int w, int nSeg, int segH, int gap, int &prevSeg, int val, int vmax, uint16_t col, uint16_t bg) {
  int lit = val <= 0 ? 0 : (val >= vmax ? nSeg : (int)(((long)val * nSeg + vmax - 1) / vmax));
  if (lit == prevSeg) return;
  for (int i = 0; i < nSeg; i++) {
    bool on = i < lit;
    if (prevSeg < 0 || (on != (i < prevSeg))) {
      int sy = y + (nSeg - 1 - i) * (segH + gap);
      tft.fillRect(x, sy, w, segH, on ? col : bg);
    }
  }
  prevSeg = lit;
}

// ---------- manajemen kontroler (mendukung hingga 4 slot Bluepad32) ----------
static uint8_t selSlot = 0;

void onConnectedController(ControllerPtr ctl) {
  connCount++;
  for (int i = 0; i < BP32_MAX_GAMEPADS; i++) {
    if (!myControllers[i]) {
      myControllers[i] = ctl;
      selSlot = i;
      break;
    }
  }
  Serial.printf("Terhubung idx=%d model=%s\n", ctl->index(), ctl->getModelName().c_str());
}

void onDisconnectedController(ControllerPtr ctl) {
  discCount++;
  for (int i = 0; i < BP32_MAX_GAMEPADS; i++) {
    if (myControllers[i] == ctl) {
      myControllers[i] = nullptr;
      break;
    }
  }
  Serial.printf("Terputus idx=%d\n", ctl->index());
}

static int connectedMask() {
  int m = 0;
  for (int i = 0; i < BP32_MAX_GAMEPADS; i++) {
    if (myControllers[i] && myControllers[i]->isConnected()) m |= 1 << i;
  }
  return m;
}

static int connectedCount() {
  return __builtin_popcount(connectedMask());
}

static ControllerPtr getCtl() {
  if (myControllers[selSlot] && myControllers[selSlot]->isConnected()) return myControllers[selSlot];
  for (int i = 0; i < BP32_MAX_GAMEPADS; i++) {
    if (myControllers[i] && myControllers[i]->isConnected()) {
      selSlot = i;
      return myControllers[i];
    }
  }
  return nullptr;
}

static void cycleController() {
  for (int k = 1; k <= BP32_MAX_GAMEPADS; k++) {
    int idx = (selSlot + k) % BP32_MAX_GAMEPADS;
    if (myControllers[idx] && myControllers[idx]->isConnected()) {
      selSlot = idx;
      break;
    }
  }
}

// ---------- LED lightbar & getar DS4 ----------
static void hue(uint8_t h, uint8_t &r, uint8_t &g, uint8_t &b) {
  uint8_t s = h / 43, f = (h % 43) * 6;
  switch (s) {
    case 0: r = 255; g = f; b = 0; break;
    case 1: r = 255 - f; g = 255; b = 0; break;
    case 2: r = 0; g = 255; b = f; break;
    case 3: r = 0; g = 255 - f; b = 255; break;
    case 4: r = f; g = 0; b = 255; break;
    default: r = 255; g = 0; b = 255 - f; break;
  }
}

static void applyOutput(ControllerPtr c) {
  if (!c) { curStrong = curWeak = 0; return; }
  static uint32_t lastSend = 0;
  uint32_t now = millis();
  if (now - lastSend < 40) return;
  lastSend = now;

  uint8_t r = 0, g = 0, b = 255;
  uint8_t w = 0, s = 0;
  if (sel < NPRESET) {
    r = PRESETS[sel].r; g = PRESETS[sel].g; b = PRESETS[sel].b;
  } else if (sel == NPRESET) {
    float x = c->axisX() / 512.0f, y = c->axisY() / 512.0f;
    float mag = fminf(1.0f, sqrtf(x * x + y * y));
    if (mag > 0.15f) {
      float a = (atan2f(y, x) + PI) * 255.0f / (2.0f * PI);
      hue((uint8_t)a, r, g, b);
      r = (uint8_t)(r * mag); g = (uint8_t)(g * mag); b = (uint8_t)(b * mag);
    } else { r = 0; g = 0; b = 0; }
    w = (uint8_t)(c->throttle() * 255L / 1023);
    s = (uint8_t)(c->brake() * 255L / 1023);
  } else if (sel == NPRESET + 1) {
    hue((now / 12) & 0xFF, r, g, b);
  } else {
    if (c->index() == 0) { r = 0; g = 0; b = 255; }
    else if (c->index() == 1) { r = 255; g = 0; b = 0; }
    else if (c->index() == 2) { r = 0; g = 255; b = 0; }
    else { r = 200; g = 0; b = 255; }
  }

  if (page == P_VIBRATE) {
    switch (vibeMode) {
      case 0: s = 0; w = 0; break;
      case 1: s = 0; w = 130; break;
      case 2: s = 130; w = 130; break;
      case 3: s = 255; w = 255; break;
      case 4: { bool on = (now / 350) % 2 == 0; s = on ? 220 : 0; w = on ? 220 : 0; break; }
      case 5: { bool a = (now / 400) % 2 == 0; s = a ? 220 : 0; w = a ? 0 : 220; break; }
      case 6: s = (uint8_t)(c->brake() * 255L / 1023); w = (uint8_t)(c->throttle() * 255L / 1023); break;
    }
  }
  curStrong = s;
  curWeak = w;

  static ControllerPtr lastC = nullptr;
  static uint8_t lr = 255, lg = 255, lb = 255, lw = 255, ls = 255;
  if (c != lastC || r != lr || g != lg || b != lb) {
    c->setColorLED(r, g, b);
    lr = r; lg = g; lb = b;
  }
  if (c != lastC || w != lw || s != ls) {
    c->playDualRumble(0, 200, w, s);
    lw = w; ls = s;
  }
  lastC = c;
}

// ---------- tombol 17 buah (Console HUD Pill-Matrix Layout) ----------
enum { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_CROSS, B_CIRCLE, B_SQUARE, B_TRI, B_L1, B_R1, B_L2, B_R2,
       B_L3, B_R3, B_SHARE, B_OPT, B_PS, NB };
static bool btested[NB];
static int8_t bdrawn[NB];
static int pv_l2 = -1, pv_r2 = -1;
static int sdx[2] = {-999, -999}, sdy[2];

static bool pressedNow(ControllerPtr c, int i) {
  uint8_t d = c->dpad();
  uint8_t m = c->miscButtons();
  switch (i) {
    case B_UP: return d & 0x01;
    case B_DOWN: return d & 0x02;
    case B_RIGHT: return d & 0x04;
    case B_LEFT: return d & 0x08;
    case B_CROSS: return c->a();
    case B_CIRCLE: return c->b();
    case B_SQUARE: return c->x();
    case B_TRI: return c->y();
    case B_L1: return c->l1();
    case B_R1: return c->r1();
    case B_L2: return c->l2() || c->brake() > 700;
    case B_R2: return c->r2() || c->throttle() > 700;
    case B_L3: return c->thumbL();
    case B_R3: return c->thumbR();
    case B_PS: return m & 0x01;
    case B_SHARE: return m & 0x02;
    case B_OPT: return m & 0x04;
  }
  return false;
}

static uint16_t btnBase(int i) {
  switch (i) {
    case B_CROSS: return C_FX;
    case B_CIRCLE: return C_FO;
    case B_SQUARE: return C_PINK;
    case B_TRI: return C_FT;
    default: return C_ACC;
  }
}

static void faceShape(int i, int cx, int cy, uint16_t col) {
  switch (i) {
    case B_TRI: tft.fillTriangle(cx, cy - 4, cx - 4, cy + 3, cx + 4, cy + 3, col); break;
    case B_CROSS:
      tft.drawLine(cx - 3, cy - 3, cx + 3, cy + 3, col);
      tft.drawLine(cx - 3, cy + 3, cx + 3, cy - 3, col);
      tft.drawLine(cx - 2, cy - 3, cx + 4, cy + 3, col);
      tft.drawLine(cx - 2, cy + 3, cx + 4, cy - 3, col);
      break;
    case B_SQUARE:
      tft.drawRect(cx - 3, cy - 3, 7, 7, col);
      break;
    case B_CIRCLE:
      tft.drawCircle(cx, cy, 4, col);
      break;
  }
}

// st: 0 = belum diuji, 1 = sedang ditekan, 2 = sudah teruji
static void drawButton(int i, int st) {
  uint16_t base = btnBase(i);
  uint16_t ln = st == 0 ? C_OFF : base;
  uint16_t fill = st == 1 ? base : (st == 2 ? C_PANEL : C_BG);
  uint16_t shape = st == 0 ? C_OFF : (st == 1 ? C_BG : base);
  tft.setTextPadding(0);
  switch (i) {
    case B_UP: case B_DOWN: case B_LEFT: case B_RIGHT: {
      int x, y;
      if (i == B_UP) { x = 32; y = 47; }
      else if (i == B_DOWN) { x = 32; y = 77; }
      else if (i == B_LEFT) { x = 13; y = 62; }
      else { x = 51; y = 62; }
      tft.fillRoundRect(x, y, 20, 14, 4, fill);
      tft.drawRoundRect(x, y, 20, 14, 4, ln);
      int cx = x + 10, cy = y + 7;
      if (i == B_UP) tft.fillTriangle(cx, cy - 3, cx - 3, cy + 2, cx + 3, cy + 2, shape);
      else if (i == B_DOWN) tft.fillTriangle(cx, cy + 3, cx - 3, cy - 2, cx + 3, cy - 2, shape);
      else if (i == B_LEFT) tft.fillTriangle(cx - 3, cy, cx + 2, cy - 3, cx + 2, cy + 3, shape);
      else tft.fillTriangle(cx + 3, cy, cx - 2, cy - 3, cx - 2, cy + 3, shape);
      break;
    }
    case B_TRI: case B_CROSS: case B_SQUARE: case B_CIRCLE: {
      int x, y;
      if (i == B_TRI) { x = 186; y = 47; }
      else if (i == B_CROSS) { x = 186; y = 77; }
      else if (i == B_SQUARE) { x = 167; y = 62; }
      else { x = 205; y = 62; }
      tft.fillRoundRect(x, y, 20, 14, 4, fill);
      tft.drawRoundRect(x, y, 20, 14, 4, ln);
      faceShape(i, x + 10, y + 7, shape);
      break;
    }
    case B_L1: case B_R1: {
      int x = i == B_L1 ? 13 : 200;
      tft.fillRoundRect(x, 26, 26, 13, 4, fill);
      tft.drawRoundRect(x, 26, 26, 13, 4, ln);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(shape, fill);
      tft.drawString(i == B_L1 ? "L1" : "R1", x + 13, 33, 1);
      break;
    }
    case B_L2: case B_R2: {
      int x = i == B_L2 ? 43 : 170;
      tft.fillRoundRect(x, 26, 26, 13, 4, fill);
      tft.drawRoundRect(x, 26, 26, 13, 4, ln);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(shape, fill);
      tft.drawString(i == B_L2 ? "L2" : "R2", x + 13, 33, 1);
      break;
    }
    case B_L3: case B_R3: {
      int cx = i == B_L3 ? 96 : 144;
      tft.fillCircle(cx, 84, 14, st == 1 ? base : C_BG);
      tft.drawCircle(cx, 84, 14, ln);
      tft.drawCircle(cx, 84, 13, ln);
      break;
    }
    case B_SHARE: case B_OPT: {
      int x = i == B_SHARE ? 82 : 134;
      tft.fillRoundRect(x, 26, 24, 13, 4, fill);
      tft.drawRoundRect(x, 26, 24, 13, 4, ln);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(shape, fill);
      tft.drawString(i == B_SHARE ? "SH" : "OP", x + 12, 33, 1);
      break;
    }
    case B_PS:
      tft.fillRoundRect(108, 49, 24, 15, 5, fill);
      tft.drawRoundRect(108, 49, 24, 15, 5, ln);
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(shape, fill);
      tft.drawString("PS", 120, 57, 1);
      break;
  }
}

static void drawButtonsFrame() {
  tft.fillRoundRect(6, 22, 228, 86, 6, C_PANEL);
  tft.drawRoundRect(6, 22, 228, 86, 6, C_OFF);
  tft.drawRect(43, 41, 26, 4, C_DIM);
  tft.drawRect(170, 41, 26, 4, C_DIM);
}

static void pageButtons(ControllerPtr c) {
  int cnt = 0;
  for (int i = 0; i < NB; i++) {
    bool p = c ? pressedNow(c, i) : false;
    if (p) btested[i] = true;
    int st = p ? 1 : (btested[i] ? 2 : 0);
    if (st != bdrawn[i]) {
      drawButton(i, st);
      bdrawn[i] = st;
      if (i == B_L3) sdx[0] = -999;
      if (i == B_R3) sdx[1] = -999;
    }
    if (btested[i]) cnt++;
  }
  hbar(44, 42, 24, 2, pv_l2, c ? c->brake() : 0, 1023, C_WARN, C_TRK);
  hbar(171, 42, 24, 2, pv_r2, c ? c->throttle() : 0, 1023, C_WARN, C_TRK);

  for (int s = 0; s < 2; s++) {
    int ax = c ? (s ? c->axisRX() : c->axisX()) : 0;
    int ay = c ? (s ? c->axisRY() : c->axisY()) : 0;
    float nx = ax / 512.0f, ny = ay / 512.0f;
    float r = sqrtf(nx * nx + ny * ny);
    if (r > 1.0f) { nx /= r; ny /= r; }
    int cx = s ? 144 : 96;
    int px = cx + (int)(nx * 8), py = 84 + (int)(ny * 8);
    uint16_t stickBg = bdrawn[s ? B_R3 : B_L3] == 1 ? C_ACC : C_BG;
    uint16_t dotCol = bdrawn[s ? B_R3 : B_L3] == 1 ? C_BG : C_TXT;
    if (px != sdx[s] || py != sdy[s]) {
      if (sdx[s] != -999) tft.fillCircle(sdx[s], sdy[s], 3, stickBg);
      tft.fillCircle(px, py, 2, dotCol);
      sdx[s] = px;
      sdy[s] = py;
    }
  }

  if (c) put(0, 8, 111, 2, TL_DATUM, cnt == NB ? C_OK : C_TXT, C_BG, 110, T("TERUJI %d/%d", "TESTED %d/%d"), cnt, NB);
  else put(0, 8, 111, 2, TL_DATUM, C_WARN, C_BG, 110, T("Tunggu..", "Wait.."));
  put(2, 232, 114, 1, TR_DATUM, C_SUB, C_BG, 0, T("Bawah: reset", "Bottom: reset"));
}

// ---------- halaman TRIGGER (Tactile OP-1 Segmented LED) ----------
static int pv_tl = -1, pv_tr = -1;
static int peakL = 0, peakR = 0;
static int pv_pkL = -1, pv_pkR = -1;

static void pageTrigger(ControllerPtr c) {
  int l = c ? c->brake() : 0, r = c ? c->throttle() : 0;
  if (l > peakL) peakL = l;
  if (r > peakR) peakR = r;

  // 10 LED segments: each 4px tall + 2px gap = 60px total (y=54..112)
  segVbar(26, 54, 52, 10, 4, 2, pv_tl, l, 1023, C_ACC, C_TRK);
  segVbar(162, 54, 52, 10, 4, 2, pv_tr, r, 1023, C_PINK, C_TRK);

  // Peak indicator tick beside each LED bar
  int pkSegL = peakL <= 0 ? -1 : (int)(((long)peakL * 10 + 1022) / 1023) - 1;
  if (pkSegL != pv_pkL) {
    if (pv_pkL >= 0) tft.fillRect(21, 54 + (9 - pv_pkL) * 6, 3, 4, C_BG);
    if (pkSegL >= 0) tft.fillRect(21, 54 + (9 - pkSegL) * 6, 3, 4, C_TXT);
    pv_pkL = pkSegL;
  }
  int pkSegR = peakR <= 0 ? -1 : (int)(((long)peakR * 10 + 1022) / 1023) - 1;
  if (pkSegR != pv_pkR) {
    if (pv_pkR >= 0) tft.fillRect(216, 54 + (9 - pv_pkR) * 6, 3, 4, C_BG);
    if (pkSegR >= 0) tft.fillRect(216, 54 + (9 - pkSegR) * 6, 3, 4, C_TXT);
    pv_pkR = pkSegR;
  }

  put(2, 52, 21, 1, TC_DATUM, C_SUB, C_BG, 0, "L2 // BRAKE");
  put(3, 188, 21, 1, TC_DATUM, C_SUB, C_BG, 0, "R2 // THROT");
  put(0, 52, 31, 4, TC_DATUM, C_TXT, C_BG, 72, "%d%%", (int)(l * 100L / 1023));
  put(1, 188, 31, 4, TC_DATUM, C_TXT, C_BG, 72, "%d%%", (int)(r * 100L / 1023));
  put(4, 120, 56, 1, TC_DATUM, C_SUB, C_BG, 0, T("PUNCAK", "PEAK"));
  put(5, 120, 68, 2, TC_DATUM, C_WARN, C_BG, 74, "%d%% %d%%", (int)(peakL * 100L / 1023), (int)(peakR * 100L / 1023));
  put(6, 120, 88, 1, TC_DATUM, C_SUB, C_BG, 74, "%d | %d", l, r);
  put(7, 120, 114, 1, TC_DATUM, C_SUB, C_BG, 0, T("Bawah: reset", "Bottom: reset"));
}

// ---------- halaman STIK: 3 mode (jejak, sirkularitas, dead zone) ----------
static uint8_t stickMode = 0;  // 0 = jejak, 1 = sirkularitas, 2 = dead zone
static uint8_t trace_[2][48];
static float cosT[48], sinT[48];
static int spx[2] = {-999, -999}, spy[2];

// data dead zone
static long dzSumX[2], dzSumY[2];
static uint32_t dzN[2], dzWStart[2];
static int dzWMinX[2], dzWMaxX[2], dzWMinY[2], dzWMaxY[2], dzJitX[2], dzJitY[2];
static int dzLastX[2] = {-999, -999}, dzLastY[2];

static const char *stickModeName() {
  if (stickMode == 0) return T("JEJAK", "TRACE");
  if (stickMode == 1) return T("SIRKULAR", "CIRCULAR");
  return "DEADZONE";
}

static void resetDz() {
  for (int s = 0; s < 2; s++) {
    dzSumX[s] = dzSumY[s] = 0;
    dzN[s] = 0;
    dzJitX[s] = dzJitY[s] = 0;
    dzWMinX[s] = dzWMinY[s] = 9999;
    dzWMaxX[s] = dzWMaxY[s] = -9999;
    dzWStart[s] = millis();
    dzLastX[s] = -999;
  }
}

static void resetStickData() {
  memset(trace_, 0, sizeof trace_);
  resetDz();
}

static void stickGeom(int s, int &cx, int &cy, int &R) {
  if (stickMode == 0) { cx = s ? 178 : 62; cy = 67; R = 35; }
  else { cx = s ? 180 : 60; cy = 58; R = 25; }
}

static void stickBase(int s) {
  int cx, cy, R;
  stickGeom(s, cx, cy, R);
  tft.drawCircle(cx, cy, R, C_DIM);
  tft.drawCircle(cx, cy, R / 2, C_OFF);
  tft.drawFastHLine(cx - R, cy, 2 * R + 1, C_OFF);
  tft.drawFastVLine(cx, cy - R, 2 * R + 1, C_OFF);
}

static void stickTrace(int s) {
  int cx, cy, R;
  stickGeom(s, cx, cy, R);
  for (int b = 0; b < 48; b++) {
    if (!trace_[s][b]) continue;
    float r = trace_[s][b] / 100.0f * R;
    tft.fillRect(cx + (int)(cosT[b] * r) - 1, cy + (int)(sinT[b] * r) - 1, 3, 3, C_OK);
  }
}

// statistik sirkularitas dari jarak terjauh di 48 arah
static void circStats(int s, int &cov, int &mn, int &mx, float &err, int &maxAll) {
  maxAll = 0;
  for (int b = 0; b < 48; b++) if (trace_[s][b] > maxAll) maxAll = trace_[s][b];
  cov = 0; mn = 999; mx = 0; err = 0;
  if (!maxAll) return;
  int thr = maxAll * 8 / 10;  // hanya arah yang sudah sampai dekat tepi
  float sum = 0;
  for (int b = 0; b < 48; b++) {
    int v = trace_[s][b];
    if (v && v >= thr) {
      cov++;
      sum += v;
      if (v < mn) mn = v;
      if (v > mx) mx = v;
    }
  }
  if (!cov) return;
  float mean = sum / cov;
  float dev = fmaxf(mx - mean, mean - mn);
  err = dev / mean * 100.0f;
}

static void pageStickRing(ControllerPtr c) {
  for (int s = 0; s < 2; s++) {
    int cx, cy, R;
    stickGeom(s, cx, cy, R);
    int ax = c ? (s ? c->axisRX() : c->axisX()) : 0;
    int ay = c ? (s ? c->axisRY() : c->axisY()) : 0;
    float nx = ax / 512.0f, ny = ay / 512.0f;
    float r = sqrtf(nx * nx + ny * ny);
    float k = r > 1.1f ? 1.1f / r : 1.0f;
    int px = cx + (int)(nx * k * R), py = cy + (int)(ny * k * R);
    bool newTrace = false;
    if (r > 0.3f) {
      int b = (int)((atan2f(ny, nx) + PI) * 48.0f / (2.0f * PI));
      if (b > 47) b = 47;
      if (b < 0) b = 0;
      uint8_t v = (uint8_t)(fminf(r, 1.1f) * 100.0f);
      if (v > trace_[s][b]) { trace_[s][b] = v; newTrace = true; }
    }
    if (px != spx[s] || py != spy[s] || newTrace) {
      if (spx[s] != -999) tft.fillCircle(spx[s], spy[s], 4, C_BG);
      stickBase(s);
      stickTrace(s);
      tft.fillCircle(px, py, 3, C_ACC);
      spx[s] = px;
      spy[s] = py;
    }
    if (stickMode == 0) {
      put(s, cx, 108, 2, TC_DATUM, C_TXT, C_BG, 112, "%4d %4d", ax, ay);
    } else {
      int cov, mn, mx, maxAll;
      float err;
      circStats(s, cov, mn, mx, err, maxAll);
      bool ready = (cov >= 44 && maxAll >= 90);
      int e10 = (int)(err * 10.0f + 0.5f);
      uint16_t col = !ready ? C_SUB : (err < 5.0f ? C_OK : (err < 10.0f ? C_WARN : C_BAD));
      if (ready) put(6 + s, cx, 87, 2, TC_DATUM, col, C_BG, 112, "Err %d.%d%%", e10 / 10, e10 % 10);
      else put(6 + s, cx, 87, 2, TC_DATUM, col, C_BG, 112, "Err --");
      if (cov) put(8 + s, cx, 104, 1, TC_DATUM, C_TXT, C_BG, 112, "Min %d Max %d", mn, mx);
      else put(8 + s, cx, 104, 1, TC_DATUM, C_SUB, C_BG, 112, "Min - Max -");
      if (ready) put(10 + s, cx, 114, 1, TC_DATUM, C_SUB, C_BG, 112, T("Cakupan %d/48", "Coverage %d/48"), cov);
      else put(10 + s, cx, 114, 1, TC_DATUM, C_SUB, C_BG, 112, T("Putar tepi: %d/48", "Rotate rim: %d/48"), cov);
    }
  }
}

static void dzBoxBase(int s) {
  int cx = s ? 180 : 60, cy = 58;
  tft.drawRect(cx - 28, cy - 28, 57, 57, C_DIM);
  tft.drawCircle(cx, cy, 4, C_OFF);   // 2%
  tft.drawCircle(cx, cy, 11, C_OFF);  // 5%
  tft.drawCircle(cx, cy, 22, C_OFF);  // 10%
  tft.drawFastHLine(cx - 27, cy, 55, C_OFF);
  tft.drawFastVLine(cx, cy - 27, 55, C_OFF);
}

static void pageDeadzone(ControllerPtr c) {
  uint32_t now = millis();
  for (int s = 0; s < 2; s++) {
    int cx = s ? 180 : 60, cy = 58;
    int ax = c ? (s ? c->axisRX() : c->axisX()) : 0;
    int ay = c ? (s ? c->axisRY() : c->axisY()) : 0;
    if (c && (long)ax * ax + (long)ay * ay < 102L * 102L) {  // stik dilepas (< 20%)
      dzSumX[s] += ax;
      dzSumY[s] += ay;
      dzN[s]++;
      if (ax < dzWMinX[s]) dzWMinX[s] = ax;
      if (ax > dzWMaxX[s]) dzWMaxX[s] = ax;
      if (ay < dzWMinY[s]) dzWMinY[s] = ay;
      if (ay > dzWMaxY[s]) dzWMaxY[s] = ay;
      if (abs(ax) < 64 && abs(ay) < 64) {  // plot zoom: kotak = +-12,5%
        int px = cx + ax * 27 / 64, py = cy + ay * 27 / 64;
        if (px != dzLastX[s] || py != dzLastY[s]) {
          if (dzLastX[s] != -999) {
            tft.fillRect(dzLastX[s] - 1, dzLastY[s] - 1, 3, 3, C_BG);
            tft.fillRect(dzLastX[s] - 1, dzLastY[s] - 1, 2, 2, C_ACC);
          }
          tft.fillRect(px - 1, py - 1, 3, 3, C_TXT);
          dzLastX[s] = px;
          dzLastY[s] = py;
        }
      }
    }
    if (now - dzWStart[s] >= 1500) {  // jitter: selisih puncak ke puncak per jendela 1,5 dtk
      if (dzWMaxX[s] >= dzWMinX[s]) {
        int jx = dzWMaxX[s] - dzWMinX[s], jy = dzWMaxY[s] - dzWMinY[s];
        if (jx > dzJitX[s]) dzJitX[s] = jx;
        if (jy > dzJitY[s]) dzJitY[s] = jy;
      }
      dzWMinX[s] = dzWMinY[s] = 9999;
      dzWMaxX[s] = dzWMaxY[s] = -9999;
      dzWStart[s] = now;
    }
    uint32_t n = dzN[s];
    int mx = n ? (int)(dzSumX[s] / (long)n) : 0;
    int my = n ? (int)(dzSumY[s] / (long)n) : 0;
    if (n >= 30) {
      float off = sqrtf((float)mx * mx + (float)my * my) / 512.0f * 100.0f;
      float jit = sqrtf((float)dzJitX[s] * dzJitX[s] + (float)dzJitY[s] * dzJitY[s]) / 2.0f / 512.0f * 100.0f;
      float dz = off + jit;  // dead zone minimum yang menutup offset + jitter
      int d10 = (int)(dz * 10.0f + 0.5f);
      uint16_t col = dz < 2.0f ? C_OK : (dz < 5.0f ? C_WARN : C_BAD);
      put(6 + s, cx, 108, 2, TC_DATUM, col, C_BG, 112, "DZ %d.%d%%", d10 / 10, d10 % 10);
      put(8 + s, cx, 89, 1, TC_DATUM, C_TXT, C_BG, 112, T("Tengah %d,%d", "Center %d,%d"), mx, my);
    } else {
      put(6 + s, cx, 108, 2, TC_DATUM, C_SUB, C_BG, 112, "DZ --");
      put(8 + s, cx, 89, 1, TC_DATUM, C_SUB, C_BG, 112, T("Lepas stik...", "Release stick..."));
    }
    put(10 + s, cx, 98, 1, TC_DATUM, C_SUB, C_BG, 112, "Jitter %d,%d", dzJitX[s], dzJitY[s]);
  }
}

static void pageStick(ControllerPtr c) {
  int lx = stickMode == 0 ? 62 : 60, rx = stickMode == 0 ? 178 : 180;
  put(2, lx, 21, 1, TC_DATUM, C_SUB, C_BG, 0, T("L-STICK", "LEFT STICK"));
  put(3, rx, 21, 1, TC_DATUM, C_SUB, C_BG, 0, T("R-STICK", "RIGHT STICK"));
  put(4, 120, 50, 1, TC_DATUM, C_SUB, C_BG, 0, T("Bawah:", "Bottom:"));
  put(5, 120, 60, 1, TC_DATUM, C_ACC, C_BG, 0, "mode");
  if (stickMode == 2) pageDeadzone(c);
  else pageStickRing(c);
}

// ---------- halaman SENSOR ----------
static int pvs[6];

static void centerBar(int row, int val, int range, uint16_t col) {
  int y = 23 + row * 17;
  int off = (int)((long)val * 80 / range);
  if (off > 80) off = 80;
  if (off < -80) off = -80;
  if (off == pvs[row]) return;
  pvs[row] = off;
  tft.fillRect(30, y, 160, 11, C_TRK);
  if (off > 0) tft.fillRect(110, y, off, 11, col);
  else if (off < 0) tft.fillRect(110 + off, y, -off, 11, col);
  tft.drawFastVLine(110, y, 11, C_TXT);
}

static void pageSensor(ControllerPtr c) {
  static uint32_t last = 0;
  if (millis() - last < 30) return;
  last = millis();
  static const char *L[6] = {"GX", "GY", "GZ", "AX", "AY", "AZ"};
  long v[6] = {0, 0, 0, 0, 0, 0};
  if (c) {
    v[0] = c->gyroX(); v[1] = c->gyroY(); v[2] = c->gyroZ();
    v[3] = c->accelX(); v[4] = c->accelY(); v[5] = c->accelZ();
  }
  for (int i = 0; i < 6; i++) {
    int y = 22 + i * 17;
    put(i, 4, y, 2, TL_DATUM, C_SUB, C_BG, 0, "%s", L[i]);
    centerBar(i, v[i], i < 3 ? 12000 : 8192, i < 3 ? C_ACC : C_PINK);
    put(6 + i, 236, y, 2, TR_DATUM, C_TXT, C_BG, 44, "%ld", v[i]);
  }
}

// ---------- halaman OUTPUT ----------
static uint8_t drawnSel = 255;

static void drawOutputUI() {
  for (int i = 0; i < NPRESET; i++) {
    int x = 8 + (i % 5) * 46, y = 24 + (i / 5) * 28;
    tft.fillRect(x, y, 40, 22, tft.color565(PRESETS[i].r, PRESETS[i].g, PRESETS[i].b));
    tft.drawRect(x, y, 40, 22, C_DIM);
    tft.drawRect(x - 2, y - 2, 44, 26, i == sel ? C_TXT : C_BG);
    tft.drawRect(x - 3, y - 3, 46, 28, i == sel ? C_ACC : C_BG);
  }
  for (int k = 0; k < 3; k++) {
    int x = 8 + k * 76;
    bool on = (sel == NPRESET + k);
    tft.fillRect(x, 96, 70, 18, on ? C_ACC : C_PANEL);
    tft.drawRect(x, 96, 70, 18, on ? C_ACC : C_OFF);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(on ? C_BG : C_SUB, on ? C_ACC : C_PANEL);
    tft.setTextPadding(0);
    tft.drawString(MODE_NAME(k), x + 35, 105, 2);
  }
}

static void pageOutput(ControllerPtr c) {
  if (drawnSel != sel) {
    drawnSel = sel;
    drawOutputUI();
  }
  if (sel < NPRESET) put(0, 8, 78, 2, TL_DATUM, C_OK, C_BG, 224, T("%s (sementara)", "%s (temporary)"), PNAME(sel));
  else put(0, 8, 78, 2, TL_DATUM, C_ACC, C_BG, 224, "Mode %s", MODE_NAME(sel - NPRESET));
  if (sel == NPRESET) put(1, 6, 117, 1, TL_DATUM, C_SUB, C_BG, 230, T("RGB: stik kiri+R2 | rumble: R2/L2", "RGB: left stick+R2 | rumble: R2/L2"));
  else if (sel == NPRESET + 2) put(1, 6, 117, 1, TL_DATUM, C_SUB, C_BG, 230, T("Default: kontroler 1 biru, 2 merah", "Default: ctrl 1 blue, 2 red"));
  else put(1, 6, 117, 1, TL_DATUM, C_SUB, C_BG, 230, T("Bawah: ganti | tidak disimpan", "Bottom: change | not saved"));
}

// ---------- halaman STATS ----------
static void pageStats(ControllerPtr c) {
  static const char *LI[6] = {"Update/detik", "Jeda update maks", "Total update", "Heap bebas", "Heap minimum", "Uptime"};
  static const char *LE[6] = {"Updates/sec", "Max update gap", "Total updates", "Free heap", "Min heap", "Uptime"};
  const char **L = lang ? LE : LI;
  uint32_t up = millis() / 1000;
  for (int i = 0; i < 6; i++) put(i, 8, 23 + i * 17, 2, TL_DATUM, C_SUB, C_BG, 0, "%s", L[i]);
  put(6, 232, 23, 2, TR_DATUM, C_OK, C_BG, 70, "%lu", (unsigned long)evPerSec);
  put(7, 232, 40, 2, TR_DATUM, maxGap > 50 ? C_WARN : C_OK, C_BG, 70, "%lu ms", (unsigned long)maxGap);
  put(8, 232, 57, 2, TR_DATUM, C_TXT, C_BG, 90, "%lu", (unsigned long)evCount);
  put(9, 232, 74, 2, TR_DATUM, C_TXT, C_BG, 90, "%u", (unsigned)ESP.getFreeHeap());
  put(10, 232, 91, 2, TR_DATUM, C_TXT, C_BG, 90, "%u", (unsigned)ESP.getMinFreeHeap());
  put(11, 232, 108, 2, TR_DATUM, C_TXT, C_BG, 90, "%lum %02lus", (unsigned long)(up / 60), (unsigned long)(up % 60));
}

// ---------- halaman STATUS (Tactile OP-1 Grid) ----------
static int st_shown = -1, pv_bat = -1, dotsKey = -1;
static int dotX = -999, dotY;

static int readBatteryMv() {
  digitalWrite(BAT_EN, HIGH);
  delay(5);
  int mv = analogReadMilliVolts(BAT_ADC) * 2;
  digitalWrite(BAT_EN, LOW);
  return mv > 2800 ? mv : 0;
}

static void drawStatusGrid() {
  // Tactile OP-1 industrial grid cells
  tft.fillRect(6, 23, 144, 86, C_PANEL);
  tft.drawRect(6, 23, 144, 86, C_OFF);
  tft.fillRect(154, 23, 80, 41, C_PANEL);
  tft.drawRect(154, 23, 80, 41, C_OFF);
  tft.fillRect(154, 68, 80, 41, C_PANEL);
  tft.drawRect(154, 68, 80, 41, C_OFF);
}

static void pageStatus(ControllerPtr c) {
  static uint32_t lastAnim = 0;
  int state = c ? 1 : 0;

  if (state != st_shown) {
    st_shown = state;
    tft.fillRect(7, 24, 142, 84, C_PANEL);
    for (int i = 0; i < 4; i++) tc_s[i][0] = 0;
    pv_bat = -1;
    dotsKey = -1;
    dotX = -999;
    if (state) {
      tft.fillRect(13, 30, 8, 8, C_OK);
    } else {
      tft.drawCircle(17, 34, 4, C_WARN);
    }
  }

  if (state) {
    put(0, 26, 27, 2, TL_DATUM, C_TXT, C_PANEL, 118, "%.11s", c->getModelName().c_str());
    put(1, 13, 45, 2, TL_DATUM, C_ACC, C_PANEL, 128, T("TERHUBUNG", "CONNECTED"));

    int pct = c->battery() * 100 / 255;
    segHbar(13, 68, 10, 9, 2, 8, pv_bat, pct, 100, pct > 50 ? C_OK : (pct > 20 ? C_WARN : C_BAD), C_TRK);
    put(2, 13, 82, 2, TL_DATUM, C_TXT, C_PANEL, 52, "BAT %d%%", pct);

    int mask = connectedMask();
    int total = __builtin_popcount(mask);
    int key = total > 1 ? (mask << 4 | selSlot) : 0;
    if (key != dotsKey) {
      dotsKey = key;
      tft.fillRect(104, 84, 42, 14, C_PANEL);
      if (total > 1) {
        for (int i = 0; i < BP32_MAX_GAMEPADS; i++) {
          if (!(mask & (1 << i))) continue;
          tft.fillRect(108 + i * 9, 86, 6, 8, i == selSlot ? C_ACC : C_DIM);
        }
      }
    }
  } else {
    put(0, 26, 27, 2, TL_DATUM, C_TXT, C_PANEL, 118, T("Mencari...", "Searching..."));
    put(1, 13, 48, 1, TL_DATUM, C_WARN, C_PANEL, 128, T("Tahan PS+Share di DS4", "Hold PS+Share on DS4"));
    put(2, 13, 82, 1, TL_DATUM, C_SUB, C_PANEL, 128, T("Menunggu sinyal BT...", "Waiting BT signal..."));
    if (millis() - lastAnim > 40) {
      lastAnim = millis();
      float a = (millis() / 6 % 360) * 0.0174533f;
      int nx = 17 + (int)(cosf(a) * 5), ny = 34 + (int)(sinf(a) * 5);
      if (nx != dotX || ny != dotY) {
        if (dotX != -999) tft.fillRect(dotX - 1, dotY - 1, 3, 3, C_PANEL);
        tft.fillRect(nx - 1, ny - 1, 3, 3, C_WARN);
        dotX = nx;
        dotY = ny;
      }
    }
  }

  // Right Top Cell: DS4 Voltage
  put(4, 160, 28, 1, TL_DATUM, C_DIM, C_PANEL, 68, T("TEG. DS4", "DS4 VOLT"));
  if (c) {
    int dsMv = 3300 + (c->battery() * 100 / 255) * 9;
    put(5, 160, 40, 2, TL_DATUM, C_TXT, C_PANEL, 68, "~%d.%02dV", dsMv / 1000, (dsMv % 1000) / 10);
  } else {
    put(5, 160, 40, 2, TL_DATUM, C_SUB, C_PANEL, 68, "--");
  }

  // Right Bottom Cell: Conn / Disc
  put(6, 160, 73, 1, TL_DATUM, C_DIM, C_PANEL, 68, T("KONEK/PTS", "CONN/DISC"));
  put(7, 160, 85, 2, TL_DATUM, C_TXT, C_PANEL, 68, "%lu/%lu", (unsigned long)connCount, (unsigned long)discCount);

  // Footer hint row (y=114..124)
  int nCtl = connectedCount();
  if (millis() < forgetMsgUntil) put(8, 8, 114, 1, TL_DATUM, C_WARN, C_BG, 224, T("Pairing dihapus!", "Pairing cleared!"));
  else if (nCtl > 1 && (millis() / 2500) % 2 == 0) put(8, 8, 114, 1, TL_DATUM, C_ACC, C_BG, 224, T("Kontroler %d/%d | Bawah klik: ganti", "Ctrl %d/%d | Bottom click: switch"), __builtin_popcount(connectedMask() & ((2 << selSlot) - 1)), nCtl);
  else put(8, 8, 114, 1, TL_DATUM, C_SUB, C_BG, 224, T("Tahan atas/bawah: scroll | 2x atas: off", "Hold top/bot: scroll | 2x top: off"));
}

// ---------- halaman GETAR (Tactile OP-1 Segmented LED) ----------
static int pv_vw = -1, pv_vs = -1;

static void pageVibrate(ControllerPtr c) {
  put(0, 8, 23, 2, TL_DATUM, C_SUB, C_BG, 0, T("Pola", "Mode"));
  put(1, 232, 23, 2, TR_DATUM, vibeMode ? C_OK : C_DIM, C_BG, 150, "%s", VIBE_NAME(vibeMode));
  put(2, 8, 46, 2, TL_DATUM, C_SUB, C_BG, 0, T("Besar", "Strong"));
  put(3, 8, 68, 2, TL_DATUM, C_SUB, C_BG, 0, T("Ringan", "Light"));
  segHbar(66, 48, 10, 10, 2, 11, pv_vs, curStrong, 255, C_ACC, C_TRK);
  segHbar(66, 70, 10, 10, 2, 11, pv_vw, curWeak, 255, C_PINK, C_TRK);
  put(4, 232, 46, 2, TR_DATUM, C_TXT, C_BG, 44, "%d%%", curStrong * 100 / 255);
  put(5, 232, 68, 2, TR_DATUM, C_TXT, C_BG, 44, "%d%%", curWeak * 100 / 255);
  if (c) put(6, 8, 90, 1, TL_DATUM, C_OK, C_BG, 226, T("Kontroler terhubung", "Controller connected"));
  else put(6, 8, 90, 1, TL_DATUM, C_WARN, C_BG, 226, T("Belum ada kontroler", "No controller"));
  put(7, 8, 100, 1, TL_DATUM, C_SUB, C_BG, 226, T("Bawah klik: ganti pola", "Bottom click: change pattern"));
  put(8, 8, 110, 1, TL_DATUM, C_SUB, C_BG, 226, T("Trigger: L2=besar, R2=ringan", "Trigger: L2=strong, R2=light"));
  put(9, 8, 119, 1, TL_DATUM, C_DIM, C_BG, 226, T("Berhenti otomatis saat pindah halaman", "Stops automatically on page change"));
}

// ---------- halaman SETELAN ----------
static int pv_br = -1;
static uint8_t setRow = 0, drawnLang = 255, drawnTheme = 255, drawnRow = 255, drawnPair = 255;
static uint32_t pairConfirmUntil = 0;
static const uint8_t NSETROW = 4;
static const int ROW_Y[4] = {22, 43, 64, 85};

static void chip(int x, int y, int w, int h, const char *txt, bool on, uint16_t onBg) {
  tft.fillRect(x, y, w, h, on ? onBg : C_PANEL);
  tft.drawRect(x, y, w, h, on ? onBg : C_OFF);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(on ? C_BG : C_SUB, on ? onBg : C_PANEL);
  tft.setTextPadding(0);
  tft.drawString(txt, x + w / 2, y + h / 2 + 1, 2);
}

static void drawFocus() {
  for (int i = 0; i < NSETROW; i++) tft.fillRect(1, ROW_Y[i], 3, 17, i == setRow ? C_ACC : C_BG);
}

static void drawLangChips() {
  const char *n[2] = {"Indonesia", "English"};
  for (int k = 0; k < 2; k++) chip(70 + k * 84, ROW_Y[1], 80, 17, n[k], lang == k, C_ACC);
}

static void drawThemeChips() {
  const char *n[3] = {"Tactile OP-1", "AMOLED", "Sky Light"};
  chip(70, ROW_Y[2], 164, 17, n[themeIdx], true, C_ACC);
}

static void drawPairChip(int st) {
  if (st == 2) chip(70, ROW_Y[3], 164, 17, T("Pairing dihapus!", "Pairing cleared!"), true, C_OK);
  else if (st == 1) chip(70, ROW_Y[3], 164, 17, T("Yakin? Klik lagi", "Sure? Click again"), true, C_WARN);
  else chip(70, ROW_Y[3], 164, 17, T("Lupakan pairing", "Forget pairing"), false, C_ACC);
}

static void pageSettings(ControllerPtr c) {
  if (drawnRow != setRow) {
    drawnRow = setRow;
    drawFocus();
  }
  put(0, 8, ROW_Y[0], 2, TL_DATUM, setRow == 0 ? C_ACC : C_SUB, C_BG, 76, "%s", T("Kecerahan", "Brightness"));
  hbar(89, ROW_Y[0] + 4, 104, 8, pv_br, brightPct, 100, C_ACC, C_TRK);
  put(1, 232, ROW_Y[0], 2, TR_DATUM, C_TXT, C_BG, 40, "%d%%", brightPct);
  put(2, 8, ROW_Y[1] + 1, 2, TL_DATUM, setRow == 1 ? C_ACC : C_SUB, C_BG, 60, "%s", T("Bahasa", "Language"));
  put(3, 8, ROW_Y[2] + 1, 2, TL_DATUM, setRow == 2 ? C_ACC : C_SUB, C_BG, 42, "%s", T("Tema", "Theme"));
  put(4, 8, ROW_Y[3] + 1, 2, TL_DATUM, setRow == 3 ? C_ACC : C_SUB, C_BG, 60, "Pairing");
  if (drawnLang != lang) { drawnLang = lang; drawLangChips(); }
  if (drawnTheme != themeIdx) { drawnTheme = themeIdx; drawThemeChips(); }
  uint8_t ps = millis() < forgetMsgUntil ? 2 : (millis() < pairConfirmUntil ? 1 : 0);
  if (drawnPair != ps) { drawnPair = ps; drawPairChip(ps); }
  put(5, 8, 108, 1, TL_DATUM, C_SUB, C_BG, 226, "%s", T("Klik: ubah | 2x klik: pindah baris", "Click: change | 2x click: next row"));
  put(6, 8, 118, 1, TL_DATUM, C_DIM, C_BG, 226, "%s", T("Atas dobel klik: power off", "Top double-click: power off"));
}

// ---------- top bar, tape footer & header ----------
static int ttgoMv = -1;

static int ttgoPct() {
  if (ttgoMv <= 0) return -1;
  int p = (ttgoMv - 3300) * 100 / 850;
  return p < 0 ? 0 : (p > 100 ? 100 : p);
}

static uint16_t battColor(int pct) { return pct > 50 ? C_OK : (pct > 20 ? C_WARN : C_BAD); }

static void drawTopRight(ControllerPtr c) {
  tft.fillRect(156, 1, 84, 16, C_BAR);
  tft.setTextDatum(TR_DATUM);
  tft.setTextPadding(0);
  int tp = ttgoPct();
  char buf[24];
  if (c) {
    int dp = c->battery() * 100 / 255;
    if (tp >= 0) snprintf(buf, sizeof(buf), "T:%d%% D:%d%%", tp, dp);
    else snprintf(buf, sizeof(buf), "USB D:%d%%", dp);
    tft.setTextColor(battColor(dp), C_BAR);
  } else {
    if (tp >= 0) snprintf(buf, sizeof(buf), "T:%d%% D:--", tp);
    else snprintf(buf, sizeof(buf), "USB  D:--");
    tft.setTextColor(C_SUB, C_BAR);
  }
  tft.drawString(buf, 236, 5, 1);
}

static void refreshTopBar(ControllerPtr c) {
  static int lastKey = -2;
  static uint32_t lastBat = 0;
  uint32_t now = millis();
  if (ttgoMv < 0 || now - lastBat > 5000) { ttgoMv = readBatteryMv(); lastBat = now; }
  int tp = ttgoPct();
  int key = ((c ? (c->battery() * 100 / 255) / 5 : -1) + 1) * 1000 + (tp < 0 ? 0 : tp / 5 + 1);
  if (key == lastKey) return;
  lastKey = key;
  drawTopRight(c);
}

static void drawTapeBar() {
  tft.fillRect(0, 128, 240, 7, C_BAR);
  for (int i = 0; i < NPAGES; i++) {
    int x = 6 + i * 26;
    tft.fillRect(x, 130, 22, 3, i == page ? C_ACC : C_OFF);
  }
}

void header() {
  tft.fillScreen(C_BG);
  tft.fillRect(0, 0, 240, 18, C_BAR);
  tft.fillRect(0, 18, 240, 1, C_ACC);

  // Tactile OP-1 page index badge
  char num[4];
  snprintf(num, sizeof(num), "%02d", page + 1);
  tft.fillRect(4, 3, 16, 12, C_ACC);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_BG, C_ACC);
  tft.setTextPadding(0);
  tft.drawString(num, 12, 9, 1);

  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(C_TXT, C_BAR);
  tft.drawString(TITLE(page), 24, 2, 2);
  if (page == P_STICK) {
    tft.setTextColor(C_ACC, C_BAR);
    tft.drawString(stickModeName(), 76, 5, 1);
  }
  drawTopRight(getCtl());
  drawTapeBar();

  clearTextCache();
  switch (page) {
    case P_STATUS:
      st_shown = -1;
      drawStatusGrid();
      break;
    case P_BUTTONS:
      for (int i = 0; i < NB; i++) bdrawn[i] = -1;
      pv_l2 = pv_r2 = -1;
      sdx[0] = sdx[1] = -999;
      drawButtonsFrame();
      break;
    case P_TRIGGER:
      pv_tl = pv_tr = -1;
      pv_pkL = pv_pkR = -1;
      break;
    case P_STICK:
      spx[0] = spx[1] = -999;
      if (stickMode == 2) {
        resetDz();
        dzBoxBase(0);
        dzBoxBase(1);
      } else {
        stickBase(0);
        stickBase(1);
      }
      break;
    case P_SENSOR:
      for (int i = 0; i < 6; i++) pvs[i] = 9999;
      break;
    case P_VIBRATE:
      pv_vw = pv_vs = -1;
      break;
    case P_OUTPUT:
      drawnSel = 255;
      break;
    case P_SETTINGS:
      pv_br = -1;
      drawnLang = drawnTheme = drawnRow = drawnPair = 255;
      tft.drawRect(88, ROW_Y[0] + 3, 106, 10, C_DIM);
      break;
  }
}

static void drawPage(ControllerPtr c) {
  switch (page) {
    case P_STATUS: pageStatus(c); break;
    case P_BUTTONS: pageButtons(c); break;
    case P_TRIGGER: pageTrigger(c); break;
    case P_STICK: pageStick(c); break;
    case P_SENSOR: pageSensor(c); break;
    case P_VIBRATE: pageVibrate(c); break;
    case P_OUTPUT: pageOutput(c); break;
    case P_SETTINGS: pageSettings(c); break;
    case P_STATS: pageStats(c); break;
  }
}

// ---------- tombol fisik & power ----------
void powerOff() {
  while (!digitalRead(BTN_TOP)) delay(10);  // tunggu tombol dilepas
  delay(80);
  setBacklight(0);
  tft.writecommand(TFT_DISPOFF);
  tft.writecommand(TFT_SLPIN);
  delay(120);
  esp_sleep_enable_ext0_wakeup(GPIO_NUM_35, 0);
  esp_deep_sleep_start();
}

static bool clickPending = false;
static uint32_t clickT = 0;

static void goPage(int p) {
  page = p;
  clickPending = false;
  vibeMode = 0;  // getar berhenti saat pindah halaman
  header();
}

// aksi pilih (klik tombol bawah) sesuai halaman
static void selectAction() {
  switch (page) {
    case P_BUTTONS: memset(btested, 0, sizeof btested); header(); break;
    case P_TRIGGER: peakL = peakR = 0; header(); break;
    case P_STICK: stickMode = (stickMode + 1) % 3; resetStickData(); header(); break;
    case P_STATS: maxGap = 0; break;
    case P_STATUS: cycleController(); break;
    case P_VIBRATE: vibeMode = (vibeMode + 1) % 7; break;
    case P_SETTINGS:
      if (setRow == 0) {
        brightPct = brightPct >= 100 ? 10 : brightPct + 10;
        setBacklight(brightPct);
        prefs.putUChar("bri", brightPct);
      } else if (setRow == 1) {
        lang = lang ? 0 : 1;
        prefs.putUChar("lang", lang);
        header();
      } else if (setRow == 2) {
        themeIdx = (themeIdx + 1) % 3;
        applyTheme(themeIdx);
        prefs.putUChar("theme", themeIdx);
        header();
      } else {
        if (millis() < pairConfirmUntil) {
          BP32.forgetBluetoothKeys();
          forgetMsgUntil = millis() + 3000;
          pairConfirmUntil = 0;
        } else {
          pairConfirmUntil = millis() + 3000;
        }
      }
      break;
    case P_OUTPUT:
      sel = (sel + 1) % NSEL;
      break;
  }
}

static void settingsNextRow() { setRow = (setRow + 1) % NSETROW; }

void handleButtons() {
  static bool lastT = digitalRead(BTN_TOP), lastB = digitalRead(BTN_BOTTOM);
  static uint32_t edgeT = 0, edgeB = 0, firstClickT = 0, pressT = 0, pressB = 0, lastRepT = 0, lastRepB = 0;
  static bool pressedT = false, holdDoneT = false, pressedB = false, holdDoneB = false, dblB = false;
  uint32_t now = millis();
  bool t = digitalRead(BTN_TOP), b = digitalRead(BTN_BOTTOM);

  if (!t && lastT && now - edgeT > 30) {
    edgeT = now;
    if (firstClickT && now - firstClickT < 450) {
      powerOff();
    } else {
      firstClickT = now;
      pressedT = true;
      holdDoneT = false;
      pressT = now;
    }
  }
  if (pressedT && !t && now - pressT >= HOLD_MS) {
    if (!holdDoneT) {
      holdDoneT = true;
      firstClickT = 0;
      lastRepT = now;
      goPage((page + NPAGES - 1) % NPAGES);
    } else if (now - lastRepT >= REPEAT_MS) {
      lastRepT = now;
      goPage((page + NPAGES - 1) % NPAGES);
    }
  }
  if (t && !lastT) pressedT = false;

  if (!b && lastB && now - edgeB > 30) {
    edgeB = now;
    pressedB = true;
    holdDoneB = false;
    dblB = false;
    pressB = now;
    if (clickPending && page == P_SETTINGS && now - clickT < 350) {
      clickPending = false;
      dblB = true;
      settingsNextRow();
    }
  }
  if (pressedB && !b && !dblB && now - pressB >= HOLD_MS) {
    if (!holdDoneB) {
      holdDoneB = true;
      lastRepB = now;
      goPage((page + 1) % NPAGES);
    } else if (now - lastRepB >= REPEAT_MS) {
      lastRepB = now;
      goPage((page + 1) % NPAGES);
    }
  }
  if (b && !lastB) {
    if (pressedB && !holdDoneB && !dblB) {
      if (page == P_SETTINGS) {
        clickPending = true;
        clickT = now;
      } else {
        selectAction();
      }
    }
    pressedB = false;
  }
  if (clickPending && now - clickT >= 350) {
    clickPending = false;
    selectAction();
  }

  lastT = t;
  lastB = b;
}

// ---------- splash screen ----------
static uint16_t mix565(uint16_t a, uint16_t b, int n, int d) {
  int ra = (a >> 11) & 31, ga = (a >> 5) & 63, ba = a & 31;
  int rb = (b >> 11) & 31, gb = (b >> 5) & 63, bb = b & 31;
  int r = (ra * (d - n) + rb * n) / d, g = (ga * (d - n) + gb * n) / d, bl = (ba * (d - n) + bb * n) / d;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

static void splashPad(int cx, int cy) {
  uint16_t body = C_OFF;
  tft.fillCircle(cx - 36, cy + 12, 14, body);
  tft.fillCircle(cx + 36, cy + 12, 14, body);
  tft.fillRoundRect(cx - 44, cy - 16, 88, 36, 14, body);
  tft.fillRoundRect(cx - 14, cy - 12, 28, 13, 3, C_DIM);
  tft.fillRect(cx - 34, cy, 12, 4, C_SUB);
  tft.fillRect(cx - 30, cy - 4, 4, 12, C_SUB);
  tft.fillCircle(cx - 12, cy + 12, 7, C_PANEL);
  tft.fillCircle(cx + 12, cy + 12, 7, C_PANEL);
  tft.drawCircle(cx - 12, cy + 12, 7, C_DIM);
  tft.drawCircle(cx + 12, cy + 12, 7, C_DIM);
}

static void showSplash() {
  tft.fillScreen(C_BG);
  const int cx = 120, cy = 40;
  splashPad(cx, cy);
  const char *title = "DUALSHOCK";
  const int total = 2600;
  tft.setTextDatum(TL_DATUM);
  int w1 = tft.textWidth(title, 4);
  int x1 = (240 - w1) / 2;
  tft.fillRect(60, 118, 120, 3, C_TRK);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_DIM, C_BG);
  tft.setTextPadding(0);
  tft.drawString("FW BY DNZEEY", 120, 126, 1);
  tft.setTextDatum(TL_DATUM);
  const int bx[4] = {cx + 28, cx + 34, cx + 28, cx + 22};
  const int by[4] = {cy - 4, cy + 2, cy + 8, cy + 2};
  const uint16_t bc[4] = {C_FT, C_FO, C_FX, C_PINK};
  int shown = 0, sub = -1, btn = -1;
  uint32_t t0 = millis();
  while (millis() - t0 < (uint32_t)total) {
    uint32_t e = millis() - t0;
    BP32.update();

    uint8_t r, g, b;
    hue((e / 4) & 0xFF, r, g, b);
    tft.fillRect(cx - 16, cy - 20, 32, 3, tft.color565(r, g, b));

    int k = (e / 160) % 4;
    if (k != btn) {
      btn = k;
      for (int i = 0; i < 4; i++) tft.fillCircle(bx[i], by[i], 3, i == k ? bc[i] : C_DIM);
    }

    int n = e < 300 ? 0 : (int)((e - 300) / 70);
    if (n > 9) n = 9;
    if (n != shown) {
      shown = n;
      char buf[12];
      memcpy(buf, title, n);
      buf[n] = 0;
      tft.setTextDatum(TL_DATUM);
      tft.setTextColor(C_TXT, C_BG);
      tft.setTextPadding(0);
      tft.drawString(buf, x1, 72, 4);
    }

    int f = e < 1100 ? -1 : (int)((e - 1100) / 60);
    if (f > 7) f = 7;
    if (f >= 0 && f != sub) {
      sub = f;
      tft.setTextDatum(TC_DATUM);
      tft.setTextColor(mix565(C_BG, C_ACC, f, 7), C_BG);
      tft.setTextPadding(0);
      tft.drawString("POCKET TESTER", 120, 100, 2);
    }

    tft.fillRect(60, 118, (int)(120L * e / total), 3, C_ACC);
    delay(16);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(BTN_TOP, INPUT);
  pinMode(BTN_BOTTOM, INPUT_PULLUP);
  pinMode(BAT_EN, OUTPUT);
  digitalWrite(BAT_EN, LOW);

  for (int b = 0; b < 48; b++) {
    float a = (b + 0.5f) * 2.0f * PI / 48.0f - PI;
    cosT[b] = cosf(a);
    sinT[b] = sinf(a);
  }

  prefs.begin("ds4t", false);
  sel = NPRESET + 2;

  lang = prefs.getUChar("lang", 0);
  if (lang > 1) lang = 0;
  themeIdx = prefs.getUChar("theme", 0);
  if (themeIdx > 2) themeIdx = 0;
  applyTheme(themeIdx);
  brightPct = prefs.getUChar("bri", 100);
  if (brightPct < 10 || brightPct > 100) brightPct = 100;

  tft.init();
  backlightInit();
  setBacklight(brightPct);
  tft.setRotation(1);
  tft.fillScreen(C_BG);

  Serial.printf("Bluepad32 firmware: %s\n", BP32.firmwareVersion());
  BP32.setup(&onConnectedController, &onDisconnectedController);
  BP32.enableVirtualDevice(false);
  BP32.enableNewBluetoothConnections(true);

  ttgoMv = readBatteryMv();
  showSplash();
  header();
}

void loop() {
  static uint32_t lastDraw = 0, lastTop = 0;
  uint32_t now = millis();

  if (BP32.update()) {
    if (lastEvMs && now - lastEvMs > maxGap && connectedCount()) maxGap = now - lastEvMs;
    lastEvMs = now;
    evCount++;
  }

  static uint32_t lastScan = 0;
  if (now - lastScan > 2000) {
    lastScan = now;
    if (connectedCount() < BP32_MAX_GAMEPADS) BP32.enableNewBluetoothConnections(true);
  }

  handleButtons();
  ControllerPtr c = getCtl();
  applyOutput(c);

  if (now - prevEvT >= 1000) {
    evPerSec = (evCount - prevEv) * 1000UL / (now - prevEvT);
    prevEv = evCount;
    prevEvT = now;
  }
  if (now - lastDraw >= 8) {
    lastDraw = now;
    drawPage(c);
  }
  if (now - lastTop >= 400) {
    lastTop = now;
    refreshTopBar(c);
  }
  vTaskDelay(1);
}
