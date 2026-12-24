// Coastlines, borders and towns behind the radar, packed by make_map.py from
// Natural Earth and, for UK towns, GeoNames (geonames.org, CC BY 4.0).
#pragma once
#include <vector>

#include "draw.h"

extern const uint8_t MAP_BIN[] asm("_binary_data_map_bin_start");

class RadarMap {
 public:
  // Works out what is near a place once per zoom level, as the chip has no
  // hardware floating point. `scale` is pixels per km.
  void locate(float lat, float lon, float pixelsPerKm) {
    if (ready && lat == lat0 && lon == lon0 && pixelsPerKm == scale) return;
    lat0 = lat;
    lon0 = lon;
    scale = pixelsPerKm;
    squeeze = max(0.05f, cosf(radians(lat)));
    lines.clear();
    labels.clear();
    auto *head = (const Word *)MAP_BIN;
    auto *chunk = (const Chunk *)(head + 3);
    auto *pts = (const Point *)(chunk + (uint32_t)head[0]);
    auto *city = (const City *)(pts + (uint32_t)head[1]);
    float dLat = EDGE / scale / KM_PER_DEG, dLon = dLat / squeeze;
    for (uint32_t i = 0; i < head[0]; i++) {
      const Chunk &c = chunk[i];
      if (deg(c.minY) > lat + dLat || deg(c.maxY) < lat - dLat) continue;
      float mid = wrap((deg(c.minX) + deg(c.maxX)) / 2 - lon), half = (deg(c.maxX) - deg(c.minX)) / 2;
      if (fabsf(mid) > dLon + half) continue;
      float px = 0, py = 0;
      for (int k = 0; k < c.count; k++) {
        float x, y;
        project(pts[c.start + k].x, pts[c.start + k].y, x, y);
        if (k) addLine(px, py, x, y, c.kind);
        px = x;
        py = y;
      }
    }
    // Biggest towns come first in the data, so they win when names collide.
    size_t most = scale > 3 ? 9 : 6;  // room for more names when zoomed in
    for (uint32_t i = 0; i < head[2] && labels.size() < most; i++) {
      if (fabsf(deg(city[i].y) - lat) > dLat || fabsf(wrap(deg(city[i].x) - lon)) > dLon) continue;
      float x, y;
      project(city[i].x, city[i].y, x, y);
      int half = strlen(city[i].name) * 4;
      if (hypotf(x, y) > 106 || y < -62 || y > 50) continue;
      // Near the edge, slide the name inward as long as it stays over its dot.
      float room = sqrtf(108 * 108 - y * y) - half, textX = constrain(x, -room, room);
      if (room < 0 || fabsf(textX - x) > half) continue;
      // Names sit above their dots; keep them off the centre marker.
      bool clash = (fabsf(textX) < half + 8 && y > -6 && y < 26) || hypotf(x, y) < 10;
      for (auto &l : labels) clash |= fabsf(l.textX - textX) < half + (int)strlen(l.name) * 4 + 4 && fabsf(l.y - y) < 20;
      if (clash) continue;
      Label l;
      l.x = lroundf(x);
      l.y = lroundf(y);
      l.textX = lroundf(textX);
      strlcpy(l.name, city[i].name, sizeof l.name);
      labels.push_back(l);
    }
    ready = true;
  }

  // Kept dim so the planes stand out.
  void draw(Painter &p) {
    for (auto &l : lines) {
      int top = min(l.y0, l.y1) + 120 - p.stripY, bottom = max(l.y0, l.y1) + 120 - p.stripY;
      if (bottom < 0 || top >= STRIP_H) continue;
      p.s.drawLine(p.X(l.x0), p.Y(l.y0), p.X(l.x1), p.Y(l.y1), Painter::c(l.kind ? 0x3A4658 : 0x3F6E96));
    }
    for (auto &l : labels) {
      p.disc(l.x, l.y, 1, 0x7F9BB5);
      p.text(p.small, l.name, l.textX, l.y - 5, 0x6F8AA5);
    }
  }

  size_t lineCount() const { return lines.size(); }
  size_t labelCount() const { return labels.size(); }

 private:
  static constexpr float EDGE = 122, KM_PER_DEG = 111.2f;
  // Packed because the linker may place the embedded file at any address.
  struct __attribute__((packed)) Word { uint32_t v; operator uint32_t() const { return v; } };
  struct __attribute__((packed)) Chunk { uint32_t start; uint16_t count, kind; int16_t minX, maxX, minY, maxY; };
  struct __attribute__((packed)) Point { int16_t x, y; };
  struct __attribute__((packed)) City { int16_t x, y; char name[16]; };
  struct Line { int16_t x0, y0, x1, y1; uint16_t kind; };
  struct Label { int16_t x, y, textX; char name[16]; };

  std::vector<Line> lines;
  std::vector<Label> labels;
  float lat0 = 0, lon0 = 0, scale = 0, squeeze = 1;
  bool ready = false;

  static float deg(int16_t v) { return v * (180.0f / 32767); }
  static float wrap(float d) { return d > 180 ? d - 360 : d < -180 ? d + 360 : d; }
  void project(int16_t lon, int16_t lat, float &x, float &y) const {
    x = wrap(deg(lon) - lon0) * squeeze * KM_PER_DEG * scale;
    y = (lat0 - deg(lat)) * KM_PER_DEG * scale;
  }

  // Clips to the screen: when zoomed in, both ends can be far outside it.
  void addLine(float x0, float y0, float x1, float y1, uint16_t kind) {
    float dx = x1 - x0, dy = y1 - y0, from = 0, to = 1;
    const float step[] = {-dx, dx, -dy, dy}, room[] = {x0 + EDGE, EDGE - x0, y0 + EDGE, EDGE - y0};
    for (int i = 0; i < 4; i++) {
      if (step[i] == 0) {
        if (room[i] < 0) return;
        continue;
      }
      float t = room[i] / step[i];
      if (step[i] < 0) from = max(from, t);
      else to = min(to, t);
    }
    if (from >= to || lines.size() >= 400) return;
    lines.push_back({(int16_t)lroundf(x0 + from * dx), (int16_t)lroundf(y0 + from * dy), (int16_t)lroundf(x0 + to * dx),
                     (int16_t)lroundf(y0 + to * dy), kind});
  }
};
