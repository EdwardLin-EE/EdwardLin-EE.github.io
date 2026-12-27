/*
  PC Stats Monitor + Cat  (Cards layout)  -  ESP32
  ------------------------------------------------
  Board:   ESP32 DevKit (ESP-WROOM-32, 30 pins). Arduino IDE: "ESP32 Dev Module".
  Display: 2.8" ILI9341 SPI TFT, red board "2.8 TFT SPI 240x320 V1.1" (J1 pads left OPEN)

  WIRING (go by the labels printed on each board):
    Display VCC        -> ESP32 VIN
    Display GND        -> ESP32 GND
    Display CS         -> ESP32 D5
    Display RESET      -> ESP32 D22
    Display DC         -> ESP32 D21
    Display SDI(MOSI)  -> ESP32 D23
    Display SCK        -> ESP32 D18
    Display LED        -> ESP32 3V3
    Display SDO(MISO) and touch pins -> not connected

  LIBRARIES: Adafruit GFX Library, Adafruit ILI9341 (plus Adafruit BusIO)

  DATA FROM THE PC (one line per second, 115200 baud). Missing fields show as "--":
    CPU:43,GPU:68,RAM:61,CT:62,GT:61,RU:195,RT:311,DN:187,UP:24,HH:13,MM:41,WD:5,MO:12,DY:12
    CPU GPU RAM = percent used        CT GT = CPU and GPU temp in C
    RU RT = RAM used and total, in tenths of a GB (195 = 19.5 GB)
    DN UP = network down and up, in tenths of a MB/s
    HH MM = time (24 hour)   WD = weekday, 0 = Monday   MO DY = month and day
*/

#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>

// Keep this up here. Arduino IDE adds its own function declarations near the top
// of the sketch, and one of them (chooseMode) needs to know this type already.
enum CatMode { WALK, SIT, RUN, HOT, BOXED, SLEEP, STARTLE };

// ---------------- Pins ----------------
#define TFT_CS   5
#define TFT_DC   21
#define TFT_RST  22
Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_RST);

// ---------------- Settings you can change ----------------
const uint32_t SPI_SPEED_HZ = 10000000;  // 10 MHz is safe for jumper wires. Try 20000000 for a smoother cat.
const unsigned long NO_DATA_MS = 3000;   // "Waiting for PC" after 3 s with no data
const unsigned long FRAME_MS = 100;      // cat area redraws 10 times a second
const int HOT_TEMP = 85;                 // cat sits at the fan, numbers go red
const int FAN_TEMP = 75;                 // fan starts spinning
const int RUN_LOAD = 80;                 // cat runs
const int ALARM_LOAD = 85;               // card border flashes red
const int IDLE_LOAD = 10;                // under this, the cat may hop in its box

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// Cat colors (orange tabby). Change these to recolor the cat.
const uint16_t CAT_LINE  = rgb(52, 30, 18);    // k outline
const uint16_t FUR       = rgb(245, 160, 58);  // o fur
const uint16_t FUR_HI    = rgb(255, 190, 105); // h highlight
const uint16_t FUR_DARK  = rgb(196, 104, 26);  // d stripes
const uint16_t FUR_FAR   = rgb(205, 120, 40);  // f far-side legs
const uint16_t FUR_LITE  = rgb(255, 226, 176); // l cream chest, muzzle, paws
const uint16_t NOSE      = rgb(255, 140, 160); // p nose and inner ears
const uint16_t EYE       = rgb(30, 22, 16);    // e eyes
const uint16_t TONGUE    = rgb(255, 105, 130); // t
const uint16_t SWEAT     = rgb(110, 200, 255); // b
const uint16_t BLUSH     = rgb(255, 150, 150); // r
const uint16_t MOUTH     = rgb(70, 40, 30);    // m

// Screen colors
const uint16_t BG       = rgb(11, 12, 16);
const uint16_t WHITE    = 0xFFFF;
const uint16_t DIM      = rgb(107, 115, 133);
const uint16_t SOFT     = rgb(176, 184, 200);  // secondary text, bright enough to read from a chair
const uint16_t DEAD     = rgb(58, 63, 74);
const uint16_t RED      = rgb(255, 61, 61);
const uint16_t DARKRED  = rgb(122, 30, 30);
const uint16_t AMBER    = rgb(255, 179, 0);
const uint16_t LIVEC    = rgb(0, 230, 118);
const uint16_t YELLOW   = rgb(255, 214, 0);
const uint16_t FLOOR    = rgb(26, 29, 38);
const uint16_t FLOOR_LN = rgb(42, 47, 61);

// ---------------- Layout ----------------
const int HDR_H = 24;
const int CARD_W = 100, CARD_H = 110, CARD_Y = 28;
const int LANE_Y = 144, LANE_H = 96;   // cat area: 320 x 96 at the bottom
const int GY = 82;                     // floor line inside the cat area
const int U = 3;                       // one cat "pixel" = 3 x 3 screen pixels

struct Card {
  const char* label;
  uint16_t color, tint, edge, track;
};
Card cards[3] = {
  {"CPU", rgb(46, 230, 214),  rgb(14, 42, 44), rgb(30, 120, 114), rgb(20, 70, 70)},
  {"GPU", rgb(255, 167, 38),  rgb(46, 29, 10), rgb(140, 92, 22),  rgb(80, 52, 16)},
  {"RAM", rgb(199, 146, 255), rgb(35, 22, 54), rgb(110, 80, 150), rgb(58, 39, 88)},
};

GFXcanvas16* hdr  = nullptr;
GFXcanvas16* card = nullptr;
GFXcanvas16* lane = nullptr;

// ---------------- Data from the PC ----------------
struct Stats {
  int cpu = -1, gpu = -1, ram = -1, ct = -1, gt = -1, ru = -1, rt = -1, dn = -1, up = -1;
  int hh = -1, mm = -1, wd = -1, mo = -1, dy = -1;
};
Stats st;
bool live = false;
unsigned long lastDataMs = 0;
const int HIST = 30;
int histCpu[HIST], histGpu[HIST], histLen = 0;
int prevCpu = -1, prevGpu = -1;
int idleSeconds = 0;
bool flashOn = false;

char lineBuf[160];
int lineLen = 0;

void drawPanels();  // defined further down

// ---------------- Cat state ----------------
struct Cat {
  float x = 120;        // left edge in screen pixels
  int dir = 1;          // 1 = facing right, -1 = facing left
  int frame = 0;
  float frameTimer = 0;
  float sitTimer = 0;
  float blinkTimer = 0;
  float startleTimer = 0;
  float boxTimer = 0;
  float t = 0;
};
Cat cat;
float fanAngle = 0;
const int CAT_MIN_X = 40, CAT_MAX_X = 256;
const int BOX_X = 132, BOX_W = 36, BOX_H = 20;
const int WIN_X = 238, WIN_Y = 6;
const int SLEEP_X = 248;      // sleeping spot under the window
const int BOX_PEEK_X = 120;   // where the head pops out of the box

const char* DAYS[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
const char* MONTHS[13] = {"", "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// =====================================================================
//  Reading the line from the PC
// =====================================================================

// Finds "KEY:" at the start of the line or right after a comma and reads the number.
int readValue(const char* line, const char* key) {
  char pattern[8];
  snprintf(pattern, sizeof(pattern), "%s:", key);
  const char* p = line;
  while ((p = strstr(p, pattern)) != NULL) {
    if (p == line || *(p - 1) == ',') {
      p += strlen(pattern);
      if (*p < '0' || *p > '9') return -1;
      return atoi(p);
    }
    p++;
  }
  return -1;
}

int clampPct(int v) { return v < 0 ? -1 : (v > 100 ? 100 : v); }

void handleLine(const char* line) {
  if (strcmp(line, "ID?") == 0) {  // the PC script asks which board this is
    Serial.println("PCSTATS");
    return;
  }
  Stats s;
  s.cpu = clampPct(readValue(line, "CPU"));
  s.gpu = clampPct(readValue(line, "GPU"));
  s.ram = clampPct(readValue(line, "RAM"));
  if (s.cpu < 0 && s.gpu < 0 && s.ram < 0) return;  // not a stats line
  s.ct = readValue(line, "CT");   s.gt = readValue(line, "GT");
  s.ru = readValue(line, "RU");   s.rt = readValue(line, "RT");
  s.dn = readValue(line, "DN");   s.up = readValue(line, "UP");
  s.hh = readValue(line, "HH");   s.mm = readValue(line, "MM");
  s.wd = readValue(line, "WD");   s.mo = readValue(line, "MO");
  s.dy = readValue(line, "DY");
  if (s.wd > 6) s.wd = -1;
  if (s.mo > 12) s.mo = -1;
  st = s;

  // history for the small graphs
  if (histLen < HIST) histLen++;
  for (int i = HIST - 1; i > 0; i--) { histCpu[i] = histCpu[i - 1]; histGpu[i] = histGpu[i - 1]; }
  histCpu[0] = st.cpu < 0 ? 0 : st.cpu;
  histGpu[0] = st.gpu < 0 ? 0 : st.gpu;

  // startled jump: a big jump in load since last second (like launching a game)
  if (prevGpu >= 0 && st.gpu - prevGpu >= 40) cat.startleTimer = 1.4;
  if (prevCpu >= 0 && st.cpu - prevCpu >= 50) cat.startleTimer = 1.4;
  prevCpu = st.cpu;
  prevGpu = st.gpu;

  // idle time, for the cardboard box
  int load = max(st.cpu, st.gpu);
  idleSeconds = (load >= 0 && load < IDLE_LOAD) ? idleSeconds + 1 : 0;

  lastDataMs = millis();
  live = true;
  flashOn = !flashOn;
  drawPanels();
}

void readSerial() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      lineBuf[lineLen] = '\0';
      handleLine(lineBuf);
      lineLen = 0;
    } else if (lineLen < (int)sizeof(lineBuf) - 1) {
      lineBuf[lineLen++] = c;
    } else {
      lineLen = 0;
    }
  }
}

// =====================================================================
//  Header and cards (redrawn once a second)
// =====================================================================

int textWidth(GFXcanvas16* c, const char* s) {
  int16_t x1, y1; uint16_t w, h;
  c->getTextBounds(s, 0, 40, &x1, &y1, &w, &h);
  return w;
}

// Prints text and returns the x position right after it.
int put(GFXcanvas16* c, const GFXfont* font, uint16_t color, int x, int y, const char* s) {
  c->setFont(font);
  c->setTextSize(1);
  c->setTextColor(color);
  c->setCursor(x, y);
  c->print(s);
  return c->getCursorX();
}

// Network speed in MB/s. The value arrives in tenths. 100 and up drops the decimal.
void speedText(char* buf, size_t n, int tenths) {
  if (tenths >= 1000) snprintf(buf, n, "%d", tenths / 10);
  else snprintf(buf, n, "%d.%d", tenths / 10, tenths % 10);
}

void drawHeader() {
  hdr->fillScreen(BG);
  char buf[40];
  if (!live) {
    put(hdr, &FreeSansBold9pt7b, AMBER, 8, 18, "Waiting for PC");
  } else {
    int x = 8;
    if (st.hh >= 0 && st.mm >= 0) {
      int h12 = st.hh % 12; if (h12 == 0) h12 = 12;
      snprintf(buf, sizeof(buf), "%d:%02d", h12, st.mm);
      x = put(hdr, &FreeSansBold9pt7b, WHITE, x, 18, buf);
      x = put(hdr, &FreeSans9pt7b, SOFT, x + 4, 18, st.hh < 12 ? "AM" : "PM") + 10;
      if (st.wd >= 0 && st.mo > 0 && st.dy > 0) {
        snprintf(buf, sizeof(buf), "%s %s %d", DAYS[st.wd], MONTHS[st.mo], st.dy);
        x = put(hdr, &FreeSans9pt7b, SOFT, x, 18, buf);
      }
    }
    if (st.dn >= 0 && st.up >= 0) {  // download and upload, lined up on the right
      char dn[12], up[12];
      speedText(dn, sizeof(dn), st.dn);
      speedText(up, sizeof(up), st.up);
      hdr->setFont(&FreeSans9pt7b);
      int wd = textWidth(hdr, dn), wu = textWidth(hdr, up);
      int xu = 310 - wu, xd = xu - 20 - wd;
      if (xd - 13 > x + 6) {  // only if it does not touch the date
        hdr->fillTriangle(xd - 12, 8, xd - 4, 8, xd - 8, 15, LIVEC);
        put(hdr, &FreeSans9pt7b, SOFT, xd, 18, dn);
        hdr->fillTriangle(xu - 12, 15, xu - 4, 15, xu - 8, 8, AMBER);
        put(hdr, &FreeSans9pt7b, SOFT, xu, 18, up);
      }
    }
  }
  tft.drawRGBBitmap(0, 0, hdr->getBuffer(), 320, HDR_H);
}

uint16_t tempColor(int t) {
  if (t >= HOT_TEMP) return RED;
  if (t >= FAN_TEMP) return AMBER;
  return WHITE;
}

void drawSpark(const int* h, uint16_t color, uint16_t fill) {
  const int x0 = 10, y0 = 72, w = 80, hgt = 28;
  card->drawFastHLine(x0, y0 + hgt, w, rgb(40, 44, 56));
  if (histLen < 2) return;
  for (int i = 0; i < histLen - 1; i++) {
    // oldest on the left, newest on the right
    int a = histLen - 1 - i, b = a - 1;
    int xa = x0 + (i * w) / (HIST - 1), xb = x0 + ((i + 1) * w) / (HIST - 1);
    int ya = y0 + hgt - (h[a] * hgt) / 100, yb = y0 + hgt - (h[b] * hgt) / 100;
    for (int x = xa; x <= xb; x++) {  // soft fill under the line
      int y = (xb == xa) ? ya : ya + (yb - ya) * (x - xa) / (xb - xa);
      card->drawFastVLine(x, y, y0 + hgt - y, fill);
    }
    card->drawLine(xa, ya, xb, yb, color);
    card->drawLine(xa, ya - 1, xb, yb - 1, color);
  }
}

void drawCard(int i) {
  Card& c = cards[i];
  int val = (i == 0) ? st.cpu : (i == 1) ? st.gpu : st.ram;
  int temp = (i == 0) ? st.ct : (i == 1) ? st.gt : -1;
  bool has = live && val >= 0;
  bool alarm = has && val >= ALARM_LOAD;

  card->fillScreen(BG);
  card->fillRoundRect(0, 0, CARD_W, CARD_H, 12, c.tint);
  uint16_t border = alarm ? (flashOn ? RED : DARKRED) : c.edge;
  card->drawRoundRect(0, 0, CARD_W, CARD_H, 12, border);
  if (alarm) card->drawRoundRect(1, 1, CARD_W - 2, CARD_H - 2, 11, border);

  card->setFont(&FreeSansBold9pt7b);
  card->setTextColor(c.color);
  card->setCursor(10, 20);
  card->print(c.label);

  char buf[32];
  if (i < 2) {  // temperature, top right
    // The degree sign is a small circle, because this font does not have one.
    if (has && temp >= 0) snprintf(buf, sizeof(buf), "%d", temp);
    else snprintf(buf, sizeof(buf), "--");
    uint16_t tc = (has && temp >= 0) ? tempColor(temp) : DEAD;
    card->setFont(&FreeSans9pt7b);
    int x = put(card, &FreeSans9pt7b, tc, CARD_W - 18 - textWidth(card, buf), 20, buf);
    card->drawCircle(x + 3, 9, 2, tc);
  }

  card->setFont(&FreeSansBold18pt7b);
  if (has) {
    snprintf(buf, sizeof(buf), "%d", val);
    card->setTextColor(alarm ? RED : WHITE);
  } else {
    snprintf(buf, sizeof(buf), "--");
    card->setTextColor(DEAD);
  }
  card->setCursor(10, 60);
  card->print(buf);
  if (has) {
    int w = textWidth(card, buf);
    card->setFont(&FreeSansBold9pt7b);
    card->setTextColor(c.color);
    card->setCursor(14 + w, 60);
    card->print("%");
  }

  card->setFont(NULL);
  if (i < 2) {
    if (has) drawSpark(i == 0 ? histCpu : histGpu, c.color, c.track);
  } else {
    card->fillRoundRect(10, 70, 80, 8, 4, c.track);
    if (has) {
      int fw = (80 * val) / 100;
      if (fw >= 8) card->fillRoundRect(10, 70, fw, 8, 4, c.color);
      if (st.ru >= 0) {
        snprintf(buf, sizeof(buf), "%d.%d GB", st.ru / 10, st.ru % 10);
        put(card, &FreeSans9pt7b, SOFT, 10, 99, buf);
      }
    }
  }
  tft.drawRGBBitmap(6 + i * 104, CARD_Y, card->getBuffer(), CARD_W, CARD_H);
}

void drawPanels() {
  drawHeader();
  for (int i = 0; i < 3; i++) drawCard(i);
}

// =====================================================================
//  Cat area props: window, fan, box
// =====================================================================

void drawWindow(unsigned long ms) {
  int h = (live && st.hh >= 0) ? st.hh : 2;  // no data: show night
  const int x = WIN_X + 3, y = WIN_Y + 3, w = 48, hh = 36;
  uint16_t frame = rgb(92, 74, 56);
  lane->fillRect(WIN_X, WIN_Y, 54, 42, frame);
  bool night = (h >= 20 || h < 6);
  bool dusk = (h == 6 || h == 17 || h == 18 || h == 19);
  if (night) {
    lane->fillRect(x, y, w, hh, rgb(11, 26, 58));
    const int sx[6] = {4, 14, 30, 40, 9, 36}, sy[6] = {5, 20, 4, 26, 30, 14};
    for (int i = 0; i < 6; i++) {
      bool on = ((ms / 600) + i) % 4 != 0;  // twinkle
      if (on) lane->drawPixel(x + sx[i], y + sy[i], rgb(220, 230, 255));
    }
    lane->fillCircle(x + 34, y + 10, 6, rgb(240, 236, 210));
    lane->fillCircle(x + 37, y + 8, 5, rgb(11, 26, 58));
  } else if (dusk) {
    lane->fillRect(x, y, w, hh / 2, rgb(90, 64, 150));
    lane->fillRect(x, y + hh / 2, w, hh - hh / 2, rgb(255, 140, 66));
    lane->fillCircle(x + 16, y + hh - 2, 7, rgb(255, 214, 90));
    lane->fillRect(x, y + hh, w, 3, frame);  // hide the bottom of the sun
  } else {
    lane->fillRect(x, y, w, hh, rgb(79, 163, 224));
    lane->fillCircle(x + 10, y + 9, 5, rgb(255, 220, 70));
    lane->fillRoundRect(x + 24, y + 20, 16, 6, 3, rgb(235, 245, 255));
    lane->fillRoundRect(x + 30, y + 16, 9, 6, 3, rgb(235, 245, 255));
  }
  lane->fillRect(x + w / 2 - 1, y, 2, hh, frame);  // window cross
  lane->fillRect(x, y + hh / 2 - 1, w, 2, frame);
  lane->fillRect(WIN_X - 4, WIN_Y + 42, 62, 4, rgb(122, 98, 72));  // sill
}

int maxTemp() { return max(st.ct, st.gt); }

void drawFan(float dt) {
  const int cx = 24, cy = GY - 36;
  int t = live ? maxTemp() : -1;
  float speed = (t >= HOT_TEMP) ? 5.0 : (t >= FAN_TEMP) ? 2.5 : 0.0;  // radians per second
  fanAngle += speed * dt;
  uint16_t metal = rgb(70, 78, 92);
  lane->fillRoundRect(12, GY - 4, 24, 4, 2, metal);
  lane->fillRect(23, GY - 26, 3, 22, metal);
  uint16_t blade = speed > 0 ? rgb(140, 205, 240) : rgb(100, 130, 150);
  for (int k = 0; k < 3; k++) {
    float a = fanAngle + k * 2.0944;
    int x1 = cx + (int)(11 * cos(a - 0.38)), y1 = cy + (int)(11 * sin(a - 0.38));
    int x2 = cx + (int)(11 * cos(a + 0.38)), y2 = cy + (int)(11 * sin(a + 0.38));
    lane->fillTriangle(cx, cy, x1, y1, x2, y2, blade);
  }
  lane->drawCircle(cx, cy, 13, rgb(150, 160, 176));
  lane->drawCircle(cx, cy, 12, rgb(90, 98, 112));
  lane->fillCircle(cx, cy, 3, metal);
  if (speed > 0) {  // wind lines
    int shift = (int)(cat.t * 40) % 16;
    for (int i = 0; i < 3; i++) lane->drawFastHLine(40 + shift + (i % 2) * 6, cy - 8 + i * 8, 7, rgb(60, 90, 110));
  }
}

void drawBoxBack() {
  uint16_t card1 = rgb(196, 148, 90), card2 = rgb(150, 105, 55);
  lane->fillRect(BOX_X, GY - BOX_H, BOX_W, BOX_H, card1);
  lane->drawFastHLine(BOX_X, GY - BOX_H, BOX_W, card2);
  lane->fillTriangle(BOX_X, GY - BOX_H, BOX_X - 8, GY - BOX_H - 6, BOX_X + 6, GY - BOX_H, card2);           // left flap
  lane->fillTriangle(BOX_X + BOX_W, GY - BOX_H, BOX_X + BOX_W + 8, GY - BOX_H - 6, BOX_X + BOX_W - 6, GY - BOX_H, card2);  // right flap
  lane->drawFastVLine(BOX_X + BOX_W / 2, GY - BOX_H + 4, BOX_H - 8, card2);
}

// =====================================================================
//  Cat sprite (pixel art, hand designed, stored as text)
// =====================================================================

// ---- Cat sprite frames: 30 x 22 cat pixels, each drawn as 2 x 2 screen pixels ----
// Letters: k outline, o fur, h fur highlight, d stripe, f far leg, l cream, p pink,
//          e eye, w eye shine, t tongue, b sweat drop, . empty
const int SPR_W = 30, SPR_H = 22, SPR_S = 2;
const char* const SPR_WALK0[SPR_H] = {
  "..............................",
  "..............................",
  "...............k.....k........",
  "..............kok...kok.......",
  "..............kook.kook.......",
  "..............kopokopok.......",
  "..............kohhhhhook......",
  ".....kkk.....kooododooook.....",
  "....kllhk....koooodoweook.....",
  "....kook.....kooooooeeook.....",
  "...kook......kooooooeellpk....",
  "...kook.......kllkooollllk....",
  "...kookkkkkkkkllllorrklmk.....",
  "....kokhhdhdhdkllkoooook......",
  ".....kooodododooookkkkk.......",
  ".....kooooooooooook...........",
  ".....koollllllllook...........",
  ".....koollllllllook...........",
  "......koloolllllook...........",
  "......kffookkkffook...........",
  "......kffllk.khhook...........",
  "......khhkk...kkllk...........",
};
const char* const SPR_WALK1[SPR_H] = {
  "..............................",
  "...............k.....k........",
  "..............kok...kok.......",
  "..............kook.kook.......",
  "..............kopokopok.......",
  "..............kohhhhhook......",
  "...kkk.......kooododooook.....",
  "..kllhk......koooodoweook.....",
  "..kook.......kooooooeeook.....",
  "..kook.......kooooooeellpk....",
  "...kook.......kllkooollllk....",
  "....kookkkkkkkllllorrklmk.....",
  "....kokhhdhdhdkllkoooook......",
  ".....kooodododooookkkkk.......",
  ".....kooooooooooook...........",
  ".....koollllllllook...........",
  ".....koollllllllook...........",
  "......kolloollllook...........",
  ".......kffookkkfook...........",
  ".......kffook.kfook...........",
  ".......kffllk.kfllk...........",
  ".......khhkk..khhk............",
};
const char* const SPR_WALK2[SPR_H] = {
  "..............................",
  "..............................",
  "...............k.....k........",
  "..............kok...kok.......",
  "..............kook.kook.......",
  "..............kopokopok.......",
  "..............kohhhhhook......",
  ".....kkk.....kooododooook.....",
  "....kllhk....koooodoweook.....",
  "....kook.....kooooooeeook.....",
  "...kook......kooooooeellpk....",
  "...kook.......kllkooollllk....",
  "...kookkkkkkkkllllorrklmk.....",
  "....kokhhdhdhdkllkoooook......",
  ".....kooodododooookkkkk.......",
  ".....kooooooooooook...........",
  ".....koollllllllook...........",
  ".....koollllllllook...........",
  "......koollllloook............",
  "......kooffkkkooffk...........",
  "......koohhk.kllffk...........",
  "......kllkk...kkhhk...........",
};
const char* const SPR_WALK3[SPR_H] = {
  "..............................",
  "...............k.....k........",
  "..............kok...kok.......",
  "..............kook.kook.......",
  "..............kopokopok.......",
  "..............kohhhhhook......",
  "...kkk.......kooododooook.....",
  "..kllhk......koooodoweook.....",
  "..kook.......kooooooeeook.....",
  "..kook.......kooooooeellpk....",
  "...kook.......kllkooollllk....",
  "....kookkkkkkkllllorrklmk.....",
  "....kokhhdhdhdkllkoooook......",
  ".....kooodododooookkkkk.......",
  ".....kooooooooooook...........",
  ".....koollllllllook...........",
  ".....koollllllllook...........",
  "......kooolllllook............",
  ".......kooffkkkoofk...........",
  ".......kooffk.koofk...........",
  ".......koohhk.koohk...........",
  ".......kllkk..kllk............",
};
const char* const SPR_WALKBLINK[SPR_H] = {
  "..............................",
  "..............................",
  "...............k.....k........",
  "..............kok...kok.......",
  "..............kook.kook.......",
  "..............kopokopok.......",
  "..............kohhhhhook......",
  ".....kkk.....kooododooook.....",
  "....kllhk....koooodoooook.....",
  "....kook.....koooooooeook.....",
  "...kook......kooooooekelpk....",
  "...kook.......kllkooollllk....",
  "...kookkkkkkkkllllorrklmk.....",
  "....kokhhdhdhdkllkoooook......",
  ".....kooodododooookkkkk.......",
  ".....kooooooooooook...........",
  ".....koollllllllook...........",
  ".....koollllllllook...........",
  "......koloolllllook...........",
  "......kffookkkffook...........",
  "......kffllk.khhook...........",
  "......khhkk...kkllk...........",
};
const char* const SPR_RUN0[SPR_H] = {
  "..............................",
  "..............................",
  ".................k.....k......",
  "................kok...kok.....",
  "................kook.kook.....",
  "................kopokopok.....",
  "................kohhhhhook....",
  "...............kooododooook...",
  "...............koooodoweook...",
  "...............kooooooeeook...",
  "...............kooooooeellpk..",
  "......kkkkkkkkkkkllkooollllk..",
  "kkk..khhdhdhdhhhllllorrklmk...",
  "llokkooodododoookllkoooook....",
  "kooooooooooooooooookkkkkk.....",
  ".kkkkoollllllllllook..........",
  "....koollllllllllook..........",
  ".....kolloolllloook...........",
  "......kffookkkkooffk..........",
  ".....kffook....kooffk.........",
  ".....kffllk....kllffk.........",
  "....khhkkk......kkkhhk........",
};
const char* const SPR_RUN1[SPR_H] = {
  "..............................",
  "...............k.....k........",
  "..............kok...kok.......",
  "..............kook.kook.......",
  "..............kopokopok.......",
  "..............kohhhhhook......",
  ".............kooododooook.....",
  ".............koooodoweook.....",
  ".............kooooooeeook.....",
  "k............kooooooeellpk....",
  "lkk...........kllkooollllk....",
  "kookk.kkkkkkkkllllorrklmk.....",
  ".kkookhhdhdhdhkllkoooook......",
  "...kkooodododooookkkkkk.......",
  "....kooooooooooook............",
  "....koollllllllook............",
  "....koollllllllook............",
  ".....kolllooloook.............",
  "......kkffookooffk............",
  "........kffoooffk.............",
  "........kffoooffk.............",
  ".........khlllhk..............",
};
const char* const SPR_SIT[SPR_H] = {
  "..........k.....k.............",
  ".........kok...kok............",
  ".........kook.kook............",
  ".........kopokopok............",
  ".........kohhhhhook...........",
  "........kooododooook..........",
  "........koooodoweook..........",
  "........kooooooeeook..........",
  "........kooooooeellpk.........",
  ".........kllkooollllk.........",
  "........kllllorrklmk..........",
  "......kkkkllkoooook...........",
  ".....khhhhhklllllk............",
  "....koooooolllllllk...........",
  "....koddooolllllllk...........",
  "....koooooolllllllk...........",
  "....koddooolllllllk...........",
  ".k..koooooolllllllk...........",
  "klk.koooooolllllllk...........",
  "kok.koooooolllllllk...........",
  ".kokkoooooolllolllk...........",
  "..kookooooolllolllk...........",
};
const char* const SPR_SITBLINK[SPR_H] = {
  "..........k.....k.............",
  ".........kok...kok............",
  ".........kook.kook............",
  ".........kopokopok............",
  ".........kohhhhhook...........",
  "........kooododooook..........",
  "........koooodoooook..........",
  "........koooooooeook..........",
  "........kooooooekelpk.........",
  ".........kllkooollllk.........",
  "........kllllorrklmk..........",
  "......kkkkllkoooook...........",
  ".....khhhhhklllllk............",
  "....koooooolllllllk...........",
  "....koddooolllllllk...........",
  "....koooooolllllllk...........",
  "....koddooolllllllk...........",
  ".k..koooooolllllllk...........",
  "klk.koooooolllllllk...........",
  "kok.koooooolllllllk...........",
  ".kokkoooooolllolllk...........",
  "..kookooooolllolllk...........",
};
const char* const SPR_HOT0[SPR_H] = {
  "........b.k.....k.............",
  ".........kok...kok............",
  ".........kook.kook............",
  ".........kopokopok...b........",
  ".........kohhhhhook...........",
  "........kooododooook..........",
  "........koooodoweook..........",
  "........kooooooeeook..........",
  "........kooooooeellpk.........",
  ".........kllkooollllk.........",
  "........kllllorrklmk..........",
  "......kkkkllkooooottk.........",
  ".....khhhhhklllllktk..........",
  "....koooooolllllllk...........",
  "....koddooolllllllk...........",
  "....koooooolllllllk...........",
  "....koddooolllllllk...........",
  ".k..koooooolllllllk...........",
  "klk.koooooolllllllk...........",
  "kok.koooooolllllllk...........",
  ".kokkoooooolllolllk...........",
  "..kookooooolllolllk...........",
};
const char* const SPR_HOT1[SPR_H] = {
  "..........k.....k.............",
  ".........kok...kok...b........",
  "........bkook.kook............",
  ".........kopokopok............",
  ".........kohhhhhook...........",
  "........kooododooook..........",
  "........koooodoweook..........",
  "........kooooooeeook..........",
  "........kooooooeellpk.........",
  ".........kllkooollllk.........",
  "........kllllorrklmk..........",
  "......kkkkllkooooottk.........",
  ".....khhhhhklllllktk..........",
  "....koooooolllllllk...........",
  "....koddooolllllllk...........",
  "....koooooolllllllk...........",
  "....koddooolllllllk...........",
  ".k..koooooolllllllk...........",
  "klk.koooooolllllllk...........",
  "kok.koooooolllllllk...........",
  ".kokkoooooolllolllk...........",
  "..kookooooolllolllk...........",
};
const char* const SPR_SLEEP0[SPR_H] = {
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "................k.....k.......",
  "...............kok...kok......",
  "...............kook.kook......",
  "...............kopokopok......",
  "...............kohhhhhook.....",
  ".....kkkkkkkkkkooooooooook....",
  "....kohdhdhdhhhooooooooook....",
  "...kooodododooooooooeooeok....",
  "...koooooooooooooooooeellpk...",
  "..kkoooooooooookllkooollllk...",
  ".kllooooooooooollllorrkllk....",
  ".koooooooooooookllkoooook.....",
  ".koooooooooooooooookkkkk......",
  "..kkkoooooooooooook...........",
};
const char* const SPR_SLEEP1[SPR_H] = {
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "..............................",
  "................k.....k.......",
  "...............kok...kok......",
  "...............kook.kook......",
  "...............kopokopok......",
  ".....kkkkkkkkkkkohhhhhook.....",
  "....kohdhdhdhhhooooooooook....",
  "...kooodododoooooooooooook....",
  "...kooooooooooooooooeooeok....",
  "...koooooooooooooooooeellpk...",
  "..kkoooooooooookllkooollllk...",
  ".kllooooooooooollllorrkllk....",
  ".koooooooooooookllkoooook.....",
  ".koooooooooooooooookkkkk......",
  "..kkkoooooooooooook...........",
};
const char* const SPR_STARTLE[SPR_H] = {
  "...............kok...kok......",
  "...............kook.kook......",
  "..kkkk.........kopokopok......",
  ".kollok........kohhhhhook.....",
  "..koook.......kooododooook....",
  ".kookk........koooodoweook....",
  "..kook........kooooooeeook....",
  ".kook.........kooooooewllpk...",
  "..kook.k..k..k.kllkooeelllk...",
  "..kookkokkokkokllllorrklmk....",
  "...kokhhhhhhhhhkllkoooook.....",
  "....koooooooooooookkkkkk......",
  "....koooooooooooook...........",
  "....koooooooooooook...........",
  "....koolllllllllook...........",
  "....koolllllllllook...........",
  ".....kolllllllllok............",
  ".....kffookkkkkoofk...........",
  ".....kffook...koofk...........",
  ".....kffook...koofk...........",
  ".....kffook...koofk...........",
  ".....khhllk...kllhk...........",
};
const char* const SPR_PEEK0[SPR_H] = {
  "..............................",
  "..............................",
  "..............................",
  ".........k.........k..........",
  "........kok.......kok.........",
  "........kook.....kook.........",
  "........kopokkkkkopok.........",
  ".........kohhhhhhhok..........",
  "........koooododooook.........",
  "........koweoodweoook.........",
  "........koeeoooeeoook.........",
  "........koeeoooeeoook.........",
  "........koooklplkoook.........",
  "........korrlllllrrok.........",
  "........koookmlmkoook.........",
  ".......kkkoooooooookkk........",
  "......kllllkkkkkkkllllk.......",
  "......kllllk.....kllllk.......",
  ".......kkkk.......kkkk........",
  "..............................",
  "..............................",
  "..............................",
};
const char* const SPR_PEEK1[SPR_H] = {
  "..............................",
  "..............................",
  "..............................",
  ".........k.........k..........",
  "........kok.......kok.........",
  "........kook.....kook.........",
  "........kopokkkkkopok.........",
  ".........kohhhhhhhok..........",
  "........koooododooook.........",
  "........kooowedooweok.........",
  "........koooeeoooeeok.........",
  "........koooeeoooeeok.........",
  "........koooklplkoook.........",
  "........korrlllllrrok.........",
  "........koookmlmkoook.........",
  ".......kkkoooooooookkk........",
  "......kllllkkkkkkkllllk.......",
  "......kllllk.....kllllk.......",
  ".......kkkk.......kkkk........",
  "..............................",
  "..............................",
  "..............................",
};
const char* const SPR_PEEKBLINK[SPR_H] = {
  "..............................",
  "..............................",
  "..............................",
  ".........k.........k..........",
  "........kok.......kok.........",
  "........kook.....kook.........",
  "........kopokkkkkopok.........",
  ".........kohhhhhhhok..........",
  "........koooododooook.........",
  "........kooooodoooook.........",
  "........kooooeooooeok.........",
  "........koooeoeooeoek.........",
  "........koooklplkoook.........",
  "........korrlllllrrok.........",
  "........koookmlmkoook.........",
  ".......kkkoooooooookkk........",
  "......kllllkkkkkkkllllk.......",
  "......kllllk.....kllllk.......",
  ".......kkkk.......kkkk........",
  "..............................",
  "..............................",
  "..............................",
};

uint16_t spriteColor(char ch) {
  switch (ch) {
    case 'k': return CAT_LINE;  case 'o': return FUR;      case 'h': return FUR_HI;
    case 'd': return FUR_DARK;  case 'f': return FUR_FAR;  case 'l': return FUR_LITE;
    case 'p': return NOSE;      case 'e': return EYE;      case 'w': return 0xFFFF;
    case 't': return TONGUE;    case 'b': return SWEAT;    case 'r': return BLUSH;
    case 'm': return MOUTH;     default:  return FUR;
  }
}

// Draws one frame. x, y = top-left on the cat area. dir 1 faces right, -1 faces left.
void drawSprite(const char* const* rows, int x, int y, int dir) {
  for (int r = 0; r < SPR_H; r++) {
    const char* row = rows[r];
    int c = 0;
    while (c < SPR_W) {
      char ch = row[c];
      if (ch == '.') { c++; continue; }
      int run = 1;
      while (c + run < SPR_W && row[c + run] == ch) run++;  // draw same-color runs in one go
      int sx = dir > 0 ? x + c * SPR_S : x + (SPR_W - c - run) * SPR_S;
      lane->fillRect(sx, y + r * SPR_S, run * SPR_S, SPR_S, spriteColor(ch));
      c += run;
    }
  }
}

const int CAT_PX_W = SPR_W * SPR_S, CAT_PX_H = SPR_H * SPR_S;  // 60 x 44 on screen

// =====================================================================
//  Cat behavior
// =====================================================================

int maxLoad() { return max(st.cpu, st.gpu); }

// Walks toward a spot. Returns true once it is there.
bool walkTo(float target, float dt, float speed) {
  float dx = target - cat.x;
  if (fabs(dx) < 2) { cat.x = target; return true; }
  cat.dir = dx > 0 ? 1 : -1;
  float stepPx = speed * dt;
  cat.x += (fabs(dx) < stepPx) ? dx : cat.dir * stepPx;
  return false;
}

void advanceFrame(float dt, float fps) {
  cat.frameTimer += dt;
  if (cat.frameTimer >= 1.0 / fps) { cat.frameTimer = 0; cat.frame = (cat.frame + 1) % 4; }
}

CatMode chooseMode() {
  if (!live) return SLEEP;
  if (cat.startleTimer > 0) return STARTLE;
  if (maxTemp() >= HOT_TEMP) return HOT;
  if (maxLoad() >= RUN_LOAD) return RUN;
  if (st.hh >= 0 && st.hh < 6 && maxLoad() < 20) return SLEEP;  // late night nap
  if (cat.boxTimer > 0) return BOXED;
  if (cat.sitTimer > 0) return SIT;
  return WALK;
}

const char* const* walkFrame() {
  switch (cat.frame) {
    case 0: return cat.blinkTimer > 0 ? SPR_WALKBLINK : SPR_WALK0;
    case 1: return SPR_WALK1;
    case 2: return SPR_WALK2;
    default: return SPR_WALK3;
  }
}

void drawWalking(float dt, float fps) {
  advanceFrame(dt, fps);
  drawSprite(walkFrame(), (int)cat.x, GY - CAT_PX_H, cat.dir);
}

void updateAndDrawCat(float dt, unsigned long ms) {
  cat.t += dt;
  cat.blinkTimer -= dt;
  if (random(1000) < (long)(dt * 350)) cat.blinkTimer = 0.18;
  if (cat.startleTimer > 0) cat.startleTimer -= dt;
  if (cat.sitTimer > 0) cat.sitTimer -= dt;
  if (cat.boxTimer > 0) {
    cat.boxTimer -= dt;
    if (maxLoad() >= IDLE_LOAD) cat.boxTimer = 0;  // PC got busy, hop out
  } else if (live && idleSeconds >= 20 && random(1000) < (long)(dt * 60)) {
    cat.boxTimer = 10 + random(11);
  }

  CatMode m = chooseMode();
  const int top = GY - CAT_PX_H;
  int tick = (int)(cat.t * 4);

  drawBoxBack();

  switch (m) {
    case SLEEP: {
      if (walkTo(SLEEP_X, dt, 36)) drawSprite(((int)cat.t) % 2 ? SPR_SLEEP1 : SPR_SLEEP0, (int)cat.x, top, 1);
      else drawWalking(dt, 7);
      if (cat.x == SLEEP_X) {  // floating Z's above its head
        lane->setFont(NULL);
        for (int i = 0; i < 3; i++) {
          float p = fmod(cat.t * 0.6 + i / 3.0, 1.0);
          int zx = (int)cat.x + 52 + (int)(p * 6), zy = top + 10 - (int)(p * 30);
          if (zy < 2) continue;
          lane->setTextSize(i == 2 ? 2 : 1);
          lane->setTextColor(p < 0.6 ? rgb(159, 216, 255) : rgb(70, 100, 130));
          lane->setCursor(zx, zy);
          lane->print(i % 2 ? "Z" : "z");
        }
        lane->setTextSize(1);
      }
      break;
    }
    case HOT: {
      if (walkTo(CAT_MIN_X, dt, 40)) { cat.dir = -1; drawSprite(tick % 2 ? SPR_HOT1 : SPR_HOT0, (int)cat.x, top, -1); }
      else drawWalking(dt, 9);
      put(lane, &FreeSansBold9pt7b, RED, (int)cat.x + 14, top - 4, "HOT!");
      lane->setFont(NULL);
      break;
    }
    case STARTLE: {
      float p = 1.4 - cat.startleTimer;  // seconds since it started
      int jump = (p < 0.6) ? (int)(16 * sin(3.14159 * p / 0.6)) : 0;
      drawSprite(SPR_STARTLE, (int)cat.x, top - jump, cat.dir);
      lane->setFont(&FreeSansBold9pt7b); lane->setTextColor(YELLOW);
      lane->setCursor((int)cat.x + (cat.dir > 0 ? 54 : 0), top + 6 - jump); lane->print("!");
      lane->setFont(NULL);
      break;
    }
    case RUN: {
      walkTo(cat.dir > 0 ? CAT_MAX_X : CAT_MIN_X, dt, 70);
      if (cat.x >= CAT_MAX_X) cat.dir = -1;
      if (cat.x <= CAT_MIN_X) cat.dir = 1;
      advanceFrame(dt, 10);
      drawSprite(cat.frame % 2 ? SPR_RUN1 : SPR_RUN0, (int)cat.x, top, cat.dir);
      int sx = cat.dir > 0 ? (int)cat.x - 12 : (int)cat.x + CAT_PX_W + 2;  // speed lines
      lane->fillRect(sx, GY - 30, 10, 2, rgb(90, 96, 110));
      lane->fillRect(sx + 4, GY - 22, 10, 2, rgb(90, 96, 110));
      lane->fillRect(sx, GY - 14, 10, 2, rgb(90, 96, 110));
      break;
    }
    case BOXED: {
      if (walkTo(BOX_PEEK_X, dt, 24)) {
        const char* const* f = cat.blinkTimer > 0 ? SPR_PEEKBLINK : ((ms / 2000) % 2 ? SPR_PEEK1 : SPR_PEEK0);
        drawSprite(f, BOX_PEEK_X, GY - BOX_H - 32, 1);  // paws rest on the box rim
      } else drawWalking(dt, 7);
      break;
    }
    case SIT: {
      drawSprite(cat.blinkTimer > 0 ? SPR_SITBLINK : SPR_SIT, (int)cat.x, top, cat.dir);
      break;
    }
    case WALK:
    default: {
      walkTo(cat.dir > 0 ? CAT_MAX_X : CAT_MIN_X, dt, 24);
      if (cat.x >= CAT_MAX_X) cat.dir = -1;
      if (cat.x <= CAT_MIN_X) cat.dir = 1;
      drawWalking(dt, 7);
      if (random(1000) < (long)(dt * 80)) cat.sitTimer = 2.5 + random(20) / 10.0;
      break;
    }
  }
}

void drawLane(float dt, unsigned long ms) {
  lane->fillScreen(BG);
  drawWindow(ms);
  lane->fillRect(0, GY, 320, LANE_H - GY, FLOOR);
  lane->drawFastHLine(0, GY, 320, FLOOR_LN);
  drawFan(dt);
  updateAndDrawCat(dt, ms);
  tft.drawRGBBitmap(0, LANE_Y, lane->getBuffer(), 320, LANE_H);
}

// =====================================================================
//  Setup and loop
// =====================================================================

unsigned long lastFrameMs = 0;

void setup() {
  Serial.begin(115200);
  randomSeed(micros());

  tft.begin(SPI_SPEED_HZ);
  tft.setRotation(1);  // landscape, 320 x 240

  // Self test: red, green, blue. If you see these, the wiring works.
  tft.fillScreen(0xF800); delay(300);
  tft.fillScreen(0x07E0); delay(300);
  tft.fillScreen(0x001F); delay(300);
  tft.fillScreen(BG);

  hdr  = new GFXcanvas16(320, HDR_H);
  card = new GFXcanvas16(CARD_W, CARD_H);
  lane = new GFXcanvas16(320, LANE_H);
  if (!hdr->getBuffer() || !card->getBuffer() || !lane->getBuffer()) {
    tft.setTextColor(RED);
    tft.setTextSize(2);
    tft.setCursor(10, 100);
    tft.print("Not enough memory");
    Serial.println("Not enough memory for the screen buffers");
    while (true) delay(1000);
  }
  hdr->cp437(true);
  card->cp437(true);
  lane->cp437(true);

  drawPanels();
  lastFrameMs = millis();
}

void loop() {
  readSerial();

  unsigned long now = millis();
  if (live && now - lastDataMs > NO_DATA_MS) {
    live = false;
    drawPanels();
  }

  if (now - lastFrameMs >= FRAME_MS) {
    float dt = (now - lastFrameMs) / 1000.0;
    if (dt > 0.25) dt = 0.25;
    lastFrameMs = now;
    drawLane(dt, now);
  }
}
