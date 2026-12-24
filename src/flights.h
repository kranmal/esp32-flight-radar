// Aircraft model, geometry and the streaming parser for adsb.fi responses.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <math.h>

struct Flight {
  char hex[8] = "";
  char callsign[10] = "";
  char type[32] = "";  // such as "Boeing 737-800"
  char reg[10] = "";
  float lat = 0, lon = 0;
  int altitudeFt = 0;
  float speedKt = 0, trackDeg = 0;
  int climbFpm = 0;
  float distKm = 0, bearingDeg = 0;
  uint32_t seenMs = 0;  // millis() when this position was true
};

constexpr int MAX_FLIGHTS = 40;

struct FlightList {
  Flight items[MAX_FLIGHTS];
  int count = 0;
  int received = 0;  // every aircraft in the response, including ignored ones
};

inline void locate(Flight &f, double lat0, double lon0) {
  double p1 = radians(lat0), p2 = radians(f.lat), dl = radians(f.lon - lon0);
  double a = pow(sin((p2 - p1) / 2), 2) + cos(p1) * cos(p2) * pow(sin(dl / 2), 2);
  f.distKm = 2 * 6371.0 * asin(sqrt(min(1.0, a)));
  double b = degrees(atan2(sin(dl) * cos(p2), cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl)));
  f.bearingDeg = b < 0 ? b + 360 : b;
}

// Where the aircraft should be now, given its last known speed and heading.
inline Flight projected(const Flight &f, double lat0, double lon0, uint32_t now) {
  Flight p = f;
  float secs = min((now - f.seenMs) / 1000.0f, 60.0f);
  float km = f.speedKt * 1.852f * secs / 3600;
  p.lat += km * cosf(radians(f.trackDeg)) / 111.2f;
  p.lon += km * sinf(radians(f.trackDeg)) / (111.2f * max(0.05, cos(radians(f.lat))));
  locate(p, lat0, lon0);
  return p;
}

inline void copyText(char *dst, size_t size, const char *src) {
  strlcpy(dst, src ? src : "", size);
  for (int i = strlen(dst) - 1; i >= 0 && dst[i] == ' '; i--) dst[i] = 0;
}

// "BOEING 737-800" -> "Boeing 737-800", "AIRBUS A-320neo" -> "Airbus A320neo".
inline void tidyType(char *dst, size_t size, const char *src) {
  size_t n = 0;
  while (*src && *src != '(' && n + 1 < size) {
    size_t len = strcspn(src, " ");
    bool shout = len > 3;  // a long word all in capitals
    for (size_t i = 0; i < len; i++) shout &= isupper((uint8_t)src[i]) != 0;
    for (size_t i = 0; i < len && n + 1 < size; i++) {
      if (i == 1 && src[0] == 'A' && src[1] == '-' && isdigit((uint8_t)src[2])) continue;
      dst[n++] = shout && i ? tolower(src[i]) : src[i];
    }
    src += len;
    while (*src == ' ') src++;
    if (*src && *src != '(' && n + 1 < size) dst[n++] = ' ';
  }
  dst[n] = 0;
}

// Reads one aircraft at a time so a busy sky never needs one big buffer.
// Returns false if the response was cut short or malformed.
inline bool parseFlights(Stream &in, FlightList &out, double lat0, double lon0) {
  out.count = out.received = 0;
  if (!in.find("\"ac\":[")) return false;
  JsonDocument filter;
  for (const char *k : {"hex", "flight", "t", "desc", "r", "alt_baro", "alt_geom", "gs", "track",
                        "baro_rate", "lat", "lon", "seen_pos"})
    filter[k] = true;

  uint32_t started = millis();
  while (true) {
    int c = -1;
    uint32_t waitFrom = millis();
    while ((c = in.peek()) < 0 || isspace(c) || c == ',') {
      if (c >= 0) in.read();
      else if (millis() - waitFrom > 5000) return false;
      else delay(2);
    }
    if (c == ']') return true;
    if (millis() - started > 20000) return false;

    JsonDocument doc;
    if (deserializeJson(doc, in, DeserializationOption::Filter(filter))) return false;
    out.received++;
    if (doc["alt_baro"].is<const char *>()) continue;  // "ground"
    const char *code = doc["t"] | "";
    if (!strcmp(code, "GND") || !strcmp(code, "TWR") || !strcmp(code, "SERV")) continue;  // vehicles and masts
    if (!doc["lat"].is<float>() || !doc["lon"].is<float>()) continue;

    Flight f;
    copyText(f.hex, sizeof f.hex, doc["hex"]);
    copyText(f.callsign, sizeof f.callsign, doc["flight"]);
    tidyType(f.type, sizeof f.type, doc["desc"] | code);
    if (!f.type[0]) strlcpy(f.type, "Unknown type", sizeof f.type);
    copyText(f.reg, sizeof f.reg, doc["r"]);
    if (!f.callsign[0]) strlcpy(f.callsign, f.reg[0] ? f.reg : f.hex, sizeof f.callsign);
    f.lat = doc["lat"];
    f.lon = doc["lon"];
    f.altitudeFt = doc["alt_baro"] | (doc["alt_geom"] | 0);
    f.speedKt = doc["gs"] | 0.0f;
    f.trackDeg = doc["track"] | 0.0f;
    f.climbFpm = doc["baro_rate"] | 0;
    f.seenMs = millis() - (uint32_t)((doc["seen_pos"] | 0.0f) * 1000);
    locate(f, lat0, lon0);

    // Keep the list sorted by distance, dropping the farthest when full.
    int at = out.count;
    while (at > 0 && out.items[at - 1].distKm > f.distKm) at--;
    if (at >= MAX_FLIGHTS) continue;
    int last = min(out.count, MAX_FLIGHTS - 1);
    for (int i = last; i > at; i--) out.items[i] = out.items[i - 1];
    out.items[at] = f;
    if (out.count < MAX_FLIGHTS) out.count++;
  }
}
