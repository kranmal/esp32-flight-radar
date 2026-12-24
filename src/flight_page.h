// The flight radar screen. Included once by main.cpp, after its helpers.
// Aircraft: adsb.fi (personal use, up to 1 request a second). Routes: adsbdb.com.
#pragma once
#include "flights.h"
#include "radar_map.h"

constexpr int RANGES_KM[] = {10, 25, 50, 100};
constexpr float RADAR_R = 112, NEARBY_KM = 50;
constexpr int NEARBY = 3, ROW_H = 50;
constexpr uint32_t ALERT = 0xFF6B5E;
float alertKm = 4.8f;  // 3 miles

enum Screen { RADAR, LIST, DETAILS, NETWORK, SCREENS };
RadarMap radarMap;

struct Route {
  char callsign[10] = "", from[5] = "", to[5] = "", fromCity[24] = "", toCity[24] = "", airline[28] = "";
};

// Guarded by `lock`.
FlightList flights;
Route routes[12];
int nextRoute = 0;
char wantedRoutes[NEARBY + 1][10] = {}, flightNote[32] = "Starting";
uint32_t flightsAt = 0;

volatile int rangeIdx = 1;
char selectedHex[8] = "";
bool pinned = false;  // selected by the details screen, not by a tap
int screen = RADAR;
uint32_t alertNoteAt = 0;

// What the current frame shows, worked out once rather than for every strip.
struct Blip { int16_t x, y; float track; int alt; char hex[8]; };
struct FlightView {
  Blip blips[MAX_FLIGHTS];
  int count = 0;
  bool any = false, stale = true, routeKnown = false;
  Flight focus;
  Route route;
  Flight near[NEARBY];
  char nearRoute[NEARBY][16] = {};
  int nearCount = 0;
  char overHex[8] = "", overName[10] = "";
  bool over() const { return overHex[0]; }
  char note[32] = "";
  float sweep = 0;
} fv;

// The display fonts are ASCII only, so fold common accents (é -> e).
String ascii(const char *s) {
  static const char fold[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
  static const char extended[] =  // U+0100 to U+017F, such as Gdansk and Lodz
      "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlL"
      "lLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
  String out;
  for (; s && *s; s++) {
    uint8_t c = *s;
    if (c < 0x80) out += (char)c;
    else if ((c == 0xC4 || c == 0xC5) && (uint8_t)s[1] >= 0x80) out += extended[(c - 0xC4) * 64 + (uint8_t) * ++s - 0x80];
    else if (c == 0xC3 && (uint8_t)s[1] >= 0x80) out += fold[(uint8_t) * ++s - 0x80];
  }
  return out;
}

void drawWifiHome();  // in wifi_page.h
void openWifi();

bool fetchFlights() {
  static FlightList fresh;
  WiFiClientSecure client;
  HTTPClient http;
  int nm = ceil(max<float>(RANGES_KM[rangeIdx], NEARBY_KM) / 1.852) + 2;
  int code = httpsGet(http, client,
                      "https://opendata.adsb.fi/api/v3/lat/" + coordinate(settings.lat) + "/lon/" +
                          coordinate(settings.lon) + "/dist/" + String(nm));
  bool ok = false;
  if (code == 200) {
    BodyStream in = body(http);
    ok = parseFlights(in, fresh, settings.lat, settings.lon);
  }
  Guard g;
  if (ok) {
    flights = fresh;
    flightsAt = millis();
    flightNote[0] = 0;
  } else {
    strlcpy(flightNote, "Flights unavailable", sizeof flightNote);
  }
  return ok;
}

// The first plane on show whose route has not been looked up, or "".
String routeNeeded() {
  Guard g;
  for (auto &w : wantedRoutes) {
    bool known = !w[0];
    for (auto &r : routes) known |= !strcmp(r.callsign, w);
    if (!known) return w;
  }
  return "";
}

bool fetchRoute(const String &callsign) {
  Route r;
  strlcpy(r.callsign, callsign.c_str(), sizeof r.callsign);
  WiFiClientSecure client;
  HTTPClient http;
  int code = httpsGet(http, client, "https://api.adsbdb.com/v0/callsign/" + urlEncode(r.callsign));
  if (code != 200 && code != 404 && code != 400) return false;  // try again later
  if (code == 200) {
    JsonDocument doc;
    BodyStream in = body(http);
    if (!deserializeJson(doc, in)) {
      JsonVariantConst f = doc["response"]["flightroute"];
      strlcpy(r.from, f["origin"]["iata_code"] | "", sizeof r.from);
      strlcpy(r.to, f["destination"]["iata_code"] | "", sizeof r.to);
      strlcpy(r.fromCity, ascii(f["origin"]["municipality"] | "").c_str(), sizeof r.fromCity);
      strlcpy(r.toCity, ascii(f["destination"]["municipality"] | "").c_str(), sizeof r.toCity);
      strlcpy(r.airline, ascii(f["airline"]["name"] | "").c_str(), sizeof r.airline);
    }
  }
  Guard g;
  routes[nextRoute] = r;
  nextRoute = (nextRoute + 1) % 12;
  return true;
}

const Route *findRoute(const char *callsign) {
  for (auto &r : routes)
    if (r.callsign[0] && !strcmp(r.callsign, callsign)) return &r;
  return nullptr;
}

void prepareFlights() {
  static Flight now[MAX_FLIGHTS];
  Guard g;
  uint32_t ms = millis();
  float range = RANGES_KM[rangeIdx];
  if (settings.located) radarMap.locate(settings.lat, settings.lon, RADAR_R / range);
  fv.stale = !flightsAt || ms - flightsAt > 90000;
  strlcpy(fv.note, flightNote, sizeof fv.note);
  fv.sweep = radians((ms % 4000) * 0.09f);

  int selected = -1, nearest = -1, overhead = -1, order[NEARBY + 1];
  fv.count = fv.nearCount = 0;
  for (int i = 0; i < flights.count; i++) {
    Flight &f = now[i] = projected(flights.items[i], settings.lat, settings.lon, ms);
    if (selectedHex[0] && !strcmp(f.hex, selectedHex)) selected = i;
    if (f.distKm <= range) {
      Blip &b = fv.blips[fv.count++];
      float r = f.distKm / range * RADAR_R, a = radians(f.bearingDeg);
      b.x = lroundf(r * sinf(a));
      b.y = -lroundf(r * cosf(a));
      b.track = radians(f.trackDeg);
      b.alt = f.altitudeFt;
      strlcpy(b.hex, f.hex, sizeof b.hex);
    }
    if (f.distKm <= (screen == RADAR ? range : NEARBY_KM) && (nearest < 0 || f.distKm < now[nearest].distKm)) nearest = i;
    // A little slack stops the alert flickering as a plane skirts the edge.
    float limit = alertKm * (strcmp(f.hex, fv.overHex) ? 1 : 1.15f);
    if (settings.alert && !fv.stale && f.distKm <= limit && (overhead < 0 || f.distKm < now[overhead].distKm)) overhead = i;
    if (f.distKm <= NEARBY_KM) {
      int at = fv.nearCount;
      for (; at > 0 && now[order[at - 1]].distKm > f.distKm; at--) order[at] = order[at - 1];
      order[at] = i;
      if (fv.nearCount < NEARBY) fv.nearCount++;
    }
  }

  // Details stay on one plane until it leaves, then move to the nearest. The
  // screen itself only ever changes on a swipe.
  if (selected < 0) {
    pinned = screen == DETAILS && nearest >= 0;
    strlcpy(selectedHex, pinned ? now[nearest].hex : "", sizeof selectedHex);
  }
  int pick = selected >= 0 && (screen != RADAR || now[selected].distKm <= range) ? selected : nearest;
  fv.any = pick >= 0;
  if (fv.any) fv.focus = now[pick];
  strlcpy(fv.overHex, overhead >= 0 ? now[overhead].hex : "", sizeof fv.overHex);
  strlcpy(fv.overName, overhead >= 0 ? now[overhead].callsign : "", sizeof fv.overName);

  memset(wantedRoutes, 0, sizeof wantedRoutes);
  if (fv.any) strlcpy(wantedRoutes[0], fv.focus.callsign, sizeof wantedRoutes[0]);
  const Route *r = fv.any ? findRoute(fv.focus.callsign) : nullptr;
  fv.routeKnown = r;
  if (r) fv.route = *r;
  for (int i = 0; i < fv.nearCount; i++) {
    fv.near[i] = now[order[i]];
    r = findRoute(fv.near[i].callsign);
    fv.nearRoute[i][0] = 0;
    if (r && r->from[0]) snprintf(fv.nearRoute[i], sizeof fv.nearRoute[i], "%s to %s", r->from, r->to);
    if (screen == LIST) strlcpy(wantedRoutes[i + 1], fv.near[i].callsign, sizeof wantedRoutes[0]);
  }
}

const char *compass(float d) {
  static const char *dirs[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  return dirs[(int)lroundf(d / 45) % 8];
}

String distanceText(float km) {
  return settings.units == METRIC ? String(km, 1) + " km" : String(km * 0.621371f, 1) + " miles";
}
uint32_t altitudeColour(int ft) { return ft < 5000 ? AMBER : ft < 20000 ? 0xFFE066 : 0x6FE0F0; }

void drawPlane(const Blip &b) {
  constexpr float S = 7.5f;
  float s = sinf(b.track), c = cosf(b.track);
  auto x = [&](float fwd, float side) { return p.X(b.x + fwd * s + side * c); };
  auto y = [&](float fwd, float side) { return p.Y(b.y - fwd * c + side * s); };
  uint16_t col = Painter::c(altitudeColour(b.alt));
  for (int side : {-1, 1})
    p.s.fillTriangle(x(S, 0), y(S, 0), x(-S * .8f, side * S * .75f), y(-S * .8f, side * S * .75f), x(-S * .4f, 0),
                     y(-S * .4f, 0), col);
}

void drawFlightDetail() {
  const Flight &f = fv.focus;
  if (!fv.over()) p.arc(0, 0, 114, 5, 0, 360, altitudeColour(f.altitudeFt), false);
  p.text(p.head, f.callsign, 0, -72, WHITE);
  p.text(p.small, fit(p.small, fv.routeKnown && fv.route.airline[0] ? fv.route.airline : f.reg, 170), 0, -53, PALE);
  if (fv.routeKnown && fv.route.from[0]) {
    p.text(p.body, fit(p.body, String(fv.route.fromCity) + " (" + fv.route.from + ")", 200), 0, -27, SUN);
    p.text(p.body, fit(p.body, String("to ") + fv.route.toCity + " (" + fv.route.to + ")", 208), 0, -7, SUN);
  } else {
    p.text(p.body, fv.routeKnown ? "Route not known" : "Looking up route...", 0, -16, SUN);
  }
  const char *trend = f.climbFpm > 250 ? ", climbing" : f.climbFpm < -250 ? ", descending" : "";
  p.text(p.small, fit(p.small, f.type, 210), 0, 15, PALE);
  p.text(p.small, String(f.altitudeFt) + " ft" + trend, 0, 34, WHITE);
  p.text(p.small, String(speed(f.speedKt * 1.852f)) + (settings.units == METRIC ? " km/h" : " mph") + ", heading " + compass(f.trackDeg), 0, 53, WHITE);
  p.text(p.small, distanceText(f.distKm) + ", look " + compass(f.bearingDeg), 0, 74, SKY);
  bool problem = fv.stale && fv.note[0];
  if (fv.over() && !problem) p.text(p.small, String("Overhead ") + fv.overName, 0, 91, ALERT);
  else p.text(p.small, problem ? fv.note : "Data: adsb.fi", 0, 91, problem ? SUN : 0x7F9BB5);
}

void drawList(bool problem) {
  if (!fv.over()) p.text(p.small, "Nearby planes", 0, -86, WHITE);
  if (problem || !fv.nearCount) {
    p.text(p.body, problem ? fv.note : "No planes nearby", 0, 4, problem ? SUN : PALE);
    return;
  }
  for (int i = 0; i < fv.nearCount; i++) {
    const Flight &f = fv.near[i];
    int y = -62 + i * ROW_H;
    if (selectedHex[0] && !strcmp(f.hex, selectedHex)) p.bar(-88, y - 14, 176, ROW_H - 1, 8, TRACK);
    String name = f.callsign;
    if (fv.nearRoute[i][0]) name += String("  ") + fv.nearRoute[i];
    p.text(p.small, name, 0, y, altitudeColour(f.altitudeFt));
    p.text(p.small, distanceText(f.distKm) + " " + compass(f.bearingDeg) + ", " + f.altitudeFt + " ft", 0, y + 30, PALE);
    p.text(p.small, fit(p.small, f.type, 176), 0, y + 15, WHITE);
  }
}

void drawRadar(bool problem) {
  constexpr uint32_t GRID = 0x1B5E45;
  for (int i = 14; i >= 0; i--) {
    float a = fv.sweep - i * 0.035f;
    p.s.drawLine(p.X(0), p.Y(0), p.X(RADAR_R * sinf(a)), p.Y(-RADAR_R * cosf(a)),
                 lgfx::color565(4, 130 - i * 8, 70 - i * 4));
  }
  for (int i = 1; i <= 3; i++) p.s.drawCircle(p.X(0), p.Y(0), lroundf(RADAR_R * i / 3), Painter::c(GRID));
  p.s.drawLine(p.X(-RADAR_R), p.Y(0), p.X(RADAR_R), p.Y(0), Painter::c(GRID));
  p.s.drawLine(p.X(0), p.Y(-RADAR_R), p.X(0), p.Y(RADAR_R), Painter::c(GRID));
  radarMap.draw(p);
  p.disc(0, 0, 3, WHITE);
  for (int i = fv.count - 1; i >= 0; i--) drawPlane(fv.blips[i]);
  if (fv.any && !problem)
    for (int i = 0; i < fv.count; i++)
      if (!strcmp(fv.blips[i].hex, fv.focus.hex)) p.s.drawCircle(p.X(fv.blips[i].x), p.Y(fv.blips[i].y), 12, TFT_WHITE);
  float range = RANGES_KM[rangeIdx];
  String scale = settings.units == METRIC ? String((int)range) + " km" : String((int)lroundf(range * 0.621371f)) + " miles";
  if (alertNoteAt && millis() - alertNoteAt < 3000) p.text(p.small, settings.alert ? "Alert on" : "Alert off", 0, -84, SUN);
  else if (!fv.over()) p.text(p.small, scale + ", " + fv.count + (fv.count == 1 ? " plane" : " planes"), 0, -84, WHITE);
  p.bar(-74, 58, 148, 42, 9, BG);
  if (problem || !fv.any) {
    p.text(p.small, problem ? fv.note : "No planes in range", 0, 75, problem ? SUN : PALE);
    p.text(p.small, problem ? "Swipe right for Wi-Fi" : rangeIdx < 3 ? "Swipe down for more" : "", 0, 92, PALE);
    return;
  }
  bool overhead = !strcmp(fv.focus.hex, fv.overHex);
  String top = fv.focus.callsign;
  if (fv.routeKnown && fv.route.from[0]) top += String("  ") + fv.route.from + " to " + fv.route.to;
  p.text(p.small, fit(p.small, top, 146), 0, 75, overhead ? ALERT : WHITE);
  p.text(p.small, distanceText(fv.focus.distKm) + "  " + fv.focus.altitudeFt + " ft", 0, 92, overhead ? ALERT : 0x7FD8A8);
}

void pageFlights() {
  bool problem = fv.stale && fv.note[0];
  if (screen == RADAR) drawRadar(problem);
  else if (screen == LIST) drawList(problem);
  else if (screen == NETWORK) drawWifiHome();
  else if (fv.any) drawFlightDetail();
  else p.text(p.body, problem ? fv.note : "No planes nearby", 0, 4, problem ? SUN : PALE);
  if (fv.over()) {
    // Steady, not flashing, and shown on whichever screen is open.
    p.arc(0, 0, 116, 6, 0, 360, ALERT, false);
    if (screen != DETAILS) p.text(p.small, String("Overhead ") + fv.overName, 0, -79, ALERT);
  }
  for (int i = 0; i < SCREENS; i++) p.disc(i * 12 - (SCREENS - 1) * 6, 105, 3, i == screen ? WHITE : 0x3A5068);
}

// Coordinates are relative to the centre of the screen.
void tapFlights(int x, int y) {
  if (screen == NETWORK) {
    if (y >= 10 && y <= 64 && abs(x) <= 84) openWifi();
    return;
  }
  if (screen == DETAILS || (screen == RADAR && y >= 54 && abs(x) <= 80)) return;
  dirty = true;
  pinned = false;
  selectedHex[0] = 0;
  if (screen == LIST) {
    int row = y < -76 ? -1 : (y + 76) / ROW_H;
    if (row >= 0 && row < fv.nearCount) strlcpy(selectedHex, fv.near[row].hex, sizeof selectedHex);
    return;
  }
  int best = 26 * 26;
  for (int i = 0; i < fv.count; i++) {
    int dx = fv.blips[i].x - x, dy = fv.blips[i].y - y, d = dx * dx + dy * dy;
    if (d < best) {
      best = d;
      strlcpy(selectedHex, fv.blips[i].hex, sizeof selectedHex);
    }
  }
  if (!selectedHex[0] && y < -70) setAlert(!settings.alert);  // tap the top line
}

void changeScreen(int step) {
  if (pinned) selectedHex[0] = 0;  // the radar goes back to following the nearest
  pinned = false;
  screen = (screen + step + SCREENS) % SCREENS;
  dirty = true;
}

void zoomFlights(int step) {
  int next = constrain(rangeIdx + step, 0, 3);
  if (screen != RADAR || next == rangeIdx) return;
  rangeIdx = next;
  prefs.putInt("range", next);
  flightsDue = dirty = true;
}
