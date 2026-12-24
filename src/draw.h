// Smooth drawing for the round screen, in coordinates centred on the display.
// The picture is rendered in strips: a full 16-bit frame would not leave
// enough memory for Wi-Fi and encryption.
#pragma once
#include "board.h"
#include "fonts.h"

constexpr int STRIP_H = 48;
constexpr uint32_t BG = 0x07131F, TRACK = 0x17314A, BLUE = 0x378ADD, PALE = 0xB5D4F4, SKY = 0x85B7EB,
                   AMBER = 0xEF9F27, SUN = 0xFAC775, CLOUD = 0xD1D1D1, WHITE = 0xFFFFFF, GREEN = 0x97C459;

struct SmoothFont {
  lgfx::PointerWrapper data;
  lgfx::VLWfont font;
  bool begin(const uint8_t *bytes, size_t size) {
    data.set(bytes, size);
    return font.loadFont(&data);
  }
};

class Painter {
 public:
  LGFX_Sprite s;
  SmoothFont head, body, small;
  int ox = 0;       // horizontal slide offset
  int stripY = 0;   // top row of the strip being drawn

  explicit Painter(LGFX_Device *d) : s(d) {}

  bool begin() {
    s.setColorDepth(16);
    return s.createSprite(240, STRIP_H) &&
           head.begin(FONT_HEAD, sizeof FONT_HEAD) && body.begin(FONT_BODY, sizeof FONT_BODY) &&
           small.begin(FONT_SMALL, sizeof FONT_SMALL);
  }

  static uint16_t c(uint32_t rgb) { return lgfx::color565(rgb >> 16, rgb >> 8, rgb); }
  int X(float x) const { return lroundf(x) + 120 + ox; }
  int Y(float y) const { return lroundf(y) + 120 - stripY; }

  void text(SmoothFont &f, const String &t, float x, float y, uint32_t col) {
    s.setFont(&f.font);
    s.setTextDatum(lgfx::baseline_center);
    s.setTextColor(c(col));
    s.drawString(t, X(x), Y(y));
  }
  void disc(float x, float y, float r, uint32_t col) { s.fillSmoothCircle(X(x), Y(y), lroundf(r), c(col)); }
  void line(float x0, float y0, float x1, float y1, float r, uint32_t col) {
    s.drawWideLine(X(x0), Y(y0), X(x1), Y(y1), r, c(col));
  }
  void bar(float x, float y, float w, float h, int r, uint32_t col) {
    if (w >= 1 && h >= 1) s.fillSmoothRoundRect(X(x), Y(y), lroundf(w), lroundf(h), r, c(col));
  }
  // Angles are clockwise degrees from the top.
  void arc(float cx, float cy, float r, float width, float from, float to, uint32_t col, bool round = true) {
    if (to <= from) return;
    s.fillArc(X(cx), Y(cy), lroundf(r - width / 2), lroundf(r + width / 2), from - 90, to - 90, c(col));
    if (!round) return;
    for (float a : {from, to})
      disc(cx + r * sinf(radians(a)), cy - r * cosf(radians(a)), width / 2, col);
  }
};
