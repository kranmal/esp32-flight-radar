// Live flight radar for a round ESP32-C3 touchscreen (GUITION ESP32-2424S012).
// Aircraft: adsb.fi. Routes: adsbdb.com. Places and time zone: open-meteo.com.
// All free for personal, non-commercial use.
//
// Map: Natural Earth and GeoNames. Four screens: radar, nearby planes, plane
// details and Wi-Fi, where a new network can be joined with an on-screen keyboard.
// Swipe sideways to change screen; tap a plane to select it. On the radar, swipe
// up/down to zoom and tap the top line to turn the overhead alert on or off.
// On any screen, hold for 3 seconds to open setup.
#include <DNSServer.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_wifi.h>
#include <time.h>

#include <vector>

#include "body_stream.h"
#include "certs.h"
#include "draw.h"

constexpr uint32_t FLIGHT_MS = 10000, RETRY_MS = 30000, DIM_MS = 60000, ZONE_MS = 6 * 3600000, WAKE_MS = 15000;
constexpr int BRIGHT = 170, DIM = 10;

RoundDisplay lcd;
Painter p(&lcd);
Touch touch;
Preferences prefs;
WebServer web(80);
DNSServer dns;

enum Units { METRIC, IMPERIAL };

struct Settings {
  String ssid, pass, place;
  double lat = 0, lon = 0;
  bool located = false;
  int units = METRIC;
  bool alert = true;  // ring when a plane is overhead
  int nightFrom = 22, nightTo = 7;  // hours; equal = off
} settings;

bool inSetup = false;
volatile bool demo = false;  // for screenshots: see startDemo()
std::vector<String> networks;
int formViews = 0, badSaves = 0;
String apName = "RadarSetup", apPass, networkOptions;
volatile bool dirty = true, flightsDue = false, dimmed = false;
volatile bool zoneKnown = false;
volatile long utcOffset = 0;
uint32_t lastTouchMs = 0, drawMs = 0;
int brightness = BRIGHT;
volatile int wifiReason = 0;

SemaphoreHandle_t lock;  // guards what the network task and drawing share
struct Guard {
  Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(lock); }
};
void setStatus(const char *s);

// ---------------------------------------------------------------- network

// Recent requests for the "log" test command: host, result, time and memory.
struct Request { char host[28]; int code; uint32_t ms, heap, block; } requests[10];
int requestCount = 0;

void logRequest(const char *host, int code, uint32_t ms) {
  Request &q = requests[requestCount++ % 10];
  strlcpy(q.host, host, sizeof q.host);
  q = {{}, code, ms, ESP.getFreeHeap(), ESP.getMaxAllocHeap()};
  strlcpy(q.host, host, sizeof q.host);
}

int httpsGet(HTTPClient &http, WiFiClientSecure &client, const String &url) {
  client.setCACert(ROOT_CERTS);
  client.setTimeout(8);
  client.setHandshakeTimeout(10);  // the default waits two minutes on a stall
  http.setConnectTimeout(8000);
  http.setTimeout(8000);
  http.setUserAgent("esp32-flight-radar");
  if (!http.begin(client, url)) return -1;
  static const char *wanted[] = {"Transfer-Encoding"};
  http.collectHeaders(wanted, 1);
  String host = url.substring(8, url.indexOf('/', 8));
  int code = 0;
  for (int attempt = 0; attempt < 3; attempt++) {
    uint32_t t0 = millis();
    code = http.GET();
    logRequest(host.c_str(), code, millis() - t0);
    if (code > 0) break;  // negative means the connection itself failed
    delay(500);
  }
  return code;
}

BodyStream body(HTTPClient &http) {
  return BodyStream(http.getStream(), http.header("Transfer-Encoding").equalsIgnoreCase("chunked"), http.getSize());
}

String urlEncode(const String &s) {
  String out;
  char hex[4];
  for (uint8_t c : s) {
    if (isalnum(c)) out += (char)c;
    else {
      snprintf(hex, sizeof hex, "%%%02X", c);
      out += hex;
    }
  }
  return out;
}

// "Boston, Lincolnshire" -> search "Boston", then prefer the result whose
// county, region or country mentions "Lincolnshire".
bool findPlace() {
  int comma = settings.place.indexOf(',');
  String town = comma < 0 ? settings.place : settings.place.substring(0, comma);
  String area = comma < 0 ? String() : settings.place.substring(comma + 1);
  town.trim();
  area.trim();
  area.toLowerCase();
  setStatus("Finding your place");
  WiFiClientSecure client;
  HTTPClient http;
  int code = httpsGet(http, client,
                      "https://geocoding-api.open-meteo.com/v1/search?count=10&format=json&name=" +
                          urlEncode(town));
  JsonDocument doc;
  if (code == 200) {
    BodyStream in = body(http);
    if (deserializeJson(doc, in)) code = -1;
  }
  if (code != 200) {
    setStatus("Place lookup failed");
    return false;
  }
  JsonVariantConst r = doc["results"][0];
  bool matched = !area.length();
  for (JsonVariantConst option : doc["results"].as<JsonArrayConst>()) {
    if (matched) break;
    for (const char *key : {"admin1", "admin2", "admin3", "country", "country_code"}) {
      String name = option[key] | "";
      name.toLowerCase();
      if (!name.length() || (name.indexOf(area) < 0 && area.indexOf(name) < 0)) continue;
      if (!strcmp(key, "country_code") && name != area) continue;
      r = option;
      matched = true;
      break;
    }
  }
  if (r.isNull()) {
    setStatus("Place not found");
    return false;
  }
  settings.lat = r["latitude"];
  settings.lon = r["longitude"];
  settings.located = true;
  prefs.putDouble("lat", settings.lat);
  prefs.putDouble("lon", settings.lon);
  prefs.putBool("located", true);
  return true;
}

String coordinate(double v) { return String(v, 2); }  // about 1 km

// Night mode needs local time, including daylight saving.
bool fetchZone() {
  WiFiClientSecure client;
  HTTPClient http;
  if (httpsGet(http, client, "https://api.open-meteo.com/v1/forecast?current=is_day&timezone=auto&latitude=" +
                                 coordinate(settings.lat) + "&longitude=" + coordinate(settings.lon)) != 200)
    return false;
  JsonDocument doc;
  BodyStream in = body(http);
  if (deserializeJson(doc, in) || !doc["utc_offset_seconds"].is<long>()) return false;
  utcOffset = doc["utc_offset_seconds"];
  zoneKnown = true;
  return true;
}

int speed(float kmh) { return lroundf(settings.units == METRIC ? kmh : kmh * 0.621371f); }

String fit(SmoothFont &f, String t, int width) {
  p.s.setFont(&f.font);
  if (p.s.textWidth(t) <= width) return t;
  while (t.length() > 1 && p.s.textWidth(t + "...") > width) t.remove(t.length() - 1);
  t.trim();
  return t + "...";
}

void setAlert(bool on);

#include "flight_page.h"
#include "wifi_page.h"

void setAlert(bool on) {
  settings.alert = on;
  prefs.putBool("alert", on);
  alertNoteAt = millis();
}

void setStatus(const char *s) {
  Guard g;
  strlcpy(flightNote, s, sizeof flightNote);
}

const char *wifiProblem(int reason) {
  switch (reason) {
    case WIFI_REASON_NO_AP_FOUND: return "Wi-Fi name not found";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT: return "Check Wi-Fi password";
  }
  return "Can't join Wi-Fi";
}

// Networks that have worked before, most recent first. Only the network task
// touches these once it is running.
struct Known { String ssid, pass; };
std::vector<Known> known;
constexpr size_t MAX_KNOWN = 5;

void loadKnown() {
  JsonDocument d;
  deserializeJson(d, prefs.getString("known", "[]"));
  if (settings.ssid.length()) known.push_back({settings.ssid, settings.pass});
  for (JsonVariantConst k : d.as<JsonArrayConst>()) {
    String ssid = k[0] | "";
    if (ssid.length() && ssid != settings.ssid && known.size() < MAX_KNOWN) known.push_back({ssid, k[1] | ""});
  }
}

// Makes a network that has just worked the one to use from now on.
void rememberNetwork(const String &ssid, const String &pass) {
  if (ssid == prefs.getString("ssid", "") && pass == prefs.getString("pass", "") && known.size() && known[0].ssid == ssid) return;
  for (size_t i = 0; i < known.size(); i++)
    if (known[i].ssid == ssid) known.erase(known.begin() + i--);
  known.insert(known.begin(), {ssid, pass});
  if (known.size() > MAX_KNOWN) known.pop_back();
  JsonDocument d;
  for (auto &k : known) {
    JsonArray a = d.add<JsonArray>();
    a.add(k.ssid);
    a.add(k.pass);
  }
  String json;
  serializeJson(d, json);
  prefs.putString("known", json);
  prefs.putString("ssid", ssid);
  prefs.putString("pass", pass);
}

void useNetwork(const String &ssid, const String &pass) {
  Guard g;  // the main loop reads these
  settings.ssid = ssid;
  settings.pass = pass;
}

void joinWifi(const String &ssid, const String &pass) {
  WiFi.begin(ssid.c_str(), pass.c_str(), 0, nullptr, false);
  // Arduino leaves the WPA3 method unset, which fails on routers that only
  // accept hash-to-element (H2E). Allow both methods.
  wifi_config_t c;
  if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK) {
    c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    esp_wifi_set_config(WIFI_IF_STA, &c);
  }
  esp_wifi_connect();
}

// Fills the list on the Wi-Fi screen.
void scanForList() {
  if (demo) {  // made-up names, so screenshots never show anyone's network
    static const Net made[] = {{"Home Wi-Fi", -52, false, true, true, true}, {"Phone hotspot", -58, false, true, true, false},
                               {"Cafe Guest", -66, true, true, false, false}, {"Studio", -71, false, true, false, false},
                               {"Workshop", -80, false, true, false, false}};
    netCount = 0;
    for (auto &m : made) nets[netCount++] = m;
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {  // a join in progress blocks scanning
    esp_wifi_disconnect();
    delay(200);
  }
  int n = WiFi.scanNetworks();
  if (n < 0) {
    delay(500);
    n = WiFi.scanNetworks();
  }
  netCount = 0;
  for (int i = 0; i < n && netCount < MAX_NETS; i++) {  // strongest first
    String name = WiFi.SSID(i);
    bool repeat = !name.length();
    for (int j = 0; j < netCount; j++) repeat |= name == nets[j].ssid;
    if (repeat) continue;
    Net &t = nets[netCount++];
    strlcpy(t.ssid, name.c_str(), sizeof t.ssid);
    t.rssi = WiFi.RSSI(i);
    wifi_auth_mode_t mode = WiFi.encryptionType(i);
    t.open = mode == WIFI_AUTH_OPEN;
    t.supported = t.open || mode == WIFI_AUTH_WPA2_PSK || mode == WIFI_AUTH_WPA_WPA2_PSK || mode == WIFI_AUTH_WPA3_PSK ||
                  mode == WIFI_AUTH_WPA2_WPA3_PSK;
    t.current = WiFi.status() == WL_CONNECTED && name == settings.ssid;
    t.known = false;
    for (auto &k : known) t.known |= k.ssid == name;
  }
  WiFi.scanDelete();
}

// Tries a network twice, as the first attempt can fail by chance. Returns 0 if
// it worked, or the reason it did not.
int tryNetwork(const String &ssid, const String &pass) {
  int reason = -1;
  for (int attempt = 0; attempt < 2; attempt++) {
    // Switch the radio right off first. Otherwise the chip can rejoin with a
    // remembered session key, and a wrong password would seem to work.
    esp_wifi_disconnect();
    delay(200);
    WiFi.mode(WIFI_OFF);
    delay(200);
    WiFi.mode(WIFI_STA);
    delay(100);
    wifiReason = 0;
    joinWifi(ssid, pass);
    for (uint32_t t0 = millis(); millis() - t0 < 12000 && (!wifiReason || millis() - t0 < 1500);) {
      delay(100);
      if (WiFi.status() == WL_CONNECTED) return 0;
    }
    if (wifiReason) reason = wifiReason;
    esp_wifi_disconnect();
    delay(300);
  }
  return reason;
}

// Joins what was chosen on the Wi-Fi screen. It is only saved if it works;
// otherwise the radar goes back to the network it was using.
void joinChosen() {
  String ssid = target.ssid, pass = entry;
  if (useKnown)
    for (auto &k : known)
      if (k.ssid == ssid) pass = k.pass;
  int reason = tryNetwork(ssid, pass);
  if (!reason) {
    if (!testTyping) {  // tests must never replace a real password
      useNetwork(ssid, pass);
      rememberNetwork(ssid, pass);
    }
    closeWifi();
    return;
  }
  strlcpy(wifiError, wifiProblem(reason), sizeof wifiError);
  wifiStep = FAILED;
  lastTouchMs = millis();
  dirty = true;
  if (settings.ssid.length()) joinWifi(settings.ssid, settings.pass);
}

void networkTask(void *) {
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) { wifiReason = info.wifi_sta_disconnected.reason; },
               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  loadKnown();
  size_t tryNext = 0;
  bool wasOnline = false;
  joinWifi(settings.ssid, settings.pass);
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  uint32_t offlineSince = millis(), lastJoin = millis();
  uint32_t lastFlights = 0, flightWait = 0, lastRoute = 0, routeWait = 2000, lastZone = 0, zoneWait = 0;
  while (true) {
    delay(100);
    if (wifiAsk == SCAN) {
      scanForList();
      wifiAsk = NOTHING;
      if (wifiStep == SCANNING) wifiStep = PICK;  // unless it was cancelled
      lastTouchMs = millis();
      dirty = true;
    } else if (wifiAsk == JOIN) {
      wifiAsk = NOTHING;
      joinChosen();
      flightWait = 0;
      wasOnline = false;
    }
    if (wifiStep != HOME) {  // stay responsive while the Wi-Fi pages are open
      offlineSince = lastJoin = millis();
      continue;
    }
    if (WiFi.status() != WL_CONNECTED) {
      wasOnline = false;
      setStatus(millis() - offlineSince < 15000 ? "Joining Wi-Fi" : wifiProblem(wifiReason));
      if (millis() - lastJoin > 20000) {
        esp_wifi_disconnect();
        delay(200);
        if (known.size() > 1) {  // perhaps the radar has moved: try the others too
          tryNext = (tryNext + 1) % known.size();
          useNetwork(known[tryNext].ssid, known[tryNext].pass);
        }
        joinWifi(settings.ssid, settings.pass);
        lastJoin = millis();
      }
      continue;
    }
    offlineSince = lastJoin = millis();
    if (!wasOnline) {
      wasOnline = true;
      tryNext = 0;
      rememberNetwork(settings.ssid, settings.pass);
    }
    if (millis() - lastFlights >= flightWait || (flightsDue && settings.located && millis() - lastFlights >= 1500)) {
      flightsDue = false;
      if (!flightsAt) setStatus("Finding planes");
      bool ok = (settings.located || findPlace()) && fetchFlights();
      flightWait = !ok ? RETRY_MS : dimmed ? DIM_MS : FLIGHT_MS;
      lastFlights = millis();
    } else if (!settings.located) {
      continue;
    } else if (millis() - lastZone >= zoneWait) {
      zoneWait = fetchZone() ? ZONE_MS : 5 * 60000;
      lastZone = millis();
    } else if (millis() - lastRoute >= routeWait) {
      String callsign = routeNeeded();
      if (!callsign.length()) continue;
      routeWait = fetchRoute(callsign) ? 1000 : 15000;
      lastRoute = millis();
    }
  }
}

// ------------------------------------------------------------------ setup

// Accepts "22-7" or "off".
bool parseNight(String s, int &from, int &to) {
  s.trim();
  if (s.equalsIgnoreCase("off")) {
    from = to = 0;
    return true;
  }
  int a, b;
  char extra;
  if (sscanf(s.c_str(), "%d - %d %c", &a, &b, &extra) != 2 || a < 0 || a > 23 || b < 0 || b > 23) return false;
  from = a;
  to = b;
  return true;
}
String nightText() {
  return settings.nightFrom == settings.nightTo ? String("off") : String(settings.nightFrom) + "-" + settings.nightTo;
}
void saveNight() {
  prefs.putInt("nightFrom", settings.nightFrom);
  prefs.putInt("nightTo", settings.nightTo);
}

String htmlEscape(String s) {
  s.replace("&", "&amp;");
  s.replace("<", "&lt;");
  s.replace(">", "&gt;");
  s.replace("\"", "&quot;");
  s.replace("'", "&#39;");
  return s;
}

void findNetworks() {
  int n = WiFi.scanNetworks();
  networkOptions = "";
  bool savedSeen = false;
  for (int i = 0; i < n; i++) {
    String name = WiFi.SSID(i);
    bool repeat = !name.length();
    for (int j = 0; j < i && !repeat; j++) repeat = WiFi.SSID(j) == name;
    if (repeat) continue;
    networks.push_back(name);
    bool saved = name == settings.ssid;
    savedSeen |= saved;
    networkOptions += "<option value=\"" + htmlEscape(name) + "\"" + (saved ? " selected" : "") + ">" +
                      htmlEscape(name) + (WiFi.RSSI(i) < -75 ? " (weak)" : "") + "</option>";
  }
  WiFi.scanDelete();
  if (settings.ssid.length() && !savedSeen)
    networkOptions = "<option value=\"\" selected>Choose your network</option>" + networkOptions;
}

void sendForm(const String &note = "") {
  formViews++;
  String h = F("<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
               "<title>Flight radar setup</title><style>body{font:17px sans-serif;max-width:26em;margin:1.5em auto;"
               "padding:0 1em;background:#07131f;color:#eef}input,select,button{width:100%;box-sizing:border-box;"
               "font:inherit;padding:.6em;margin:.3em 0 1em;border-radius:8px;border:1px solid #378add}"
               "button{background:#ef9f27;color:#210;font-weight:bold;border:0}small{color:#b5d4f4}a{color:#85b7eb}"
               "</style><h2>Flight radar setup</h2>");
  if (note.length()) h += "<p><b>" + note + "</b></p>";
  h += "<form method=post action=/save><label>Wi-Fi network<select name=ssid>" + networkOptions + "</select></label>";
  h += F("<label>Not listed? Type its name<input name=other maxlength=32 autocapitalize=off autocorrect=off></label>"
         "<label>Wi-Fi password<input name=pass type=password maxlength=63></label>");
  h += "<label>Town, or latitude,longitude<input name=place maxlength=60 required value=\"" +
       htmlEscape(settings.place) + "\"></label><label>Units<select name=units>";
  static const char *names[] = {"km and km/h", "miles and mph"};
  for (int i = 0; i < 2; i++)
    h += "<option value=" + String(i) + (min(settings.units, 1) == i ? " selected>" : ">") + names[i] + "</option>";
  h += "</select></label><label>Night mode hours, such as 22-7, or off<input name=night maxlength=7 value=\"" + nightText() + "\"></label>";
  h += String("<label>Ring when a plane is within 3 miles (5 km)<select name=alert><option value=1>On</option><option value=0") +
       (settings.alert ? "" : " selected") + ">Off</option></select></label>";
  h += F("<button>Save</button><p><small>Only 2.4 GHz networks are listed. Leave the password blank to keep the saved "
         "one. Wi-Fi details stay on this device. Your location, rounded to about 1 km, is sent to "
         "<a href='https://adsb.fi'>adsb.fi</a> for flights and to <a href='https://open-meteo.com'>Open-Meteo.com</a> "
         "for place names and the time zone. Callsigns are sent to adsbdb.com for routes.</small></form>");
  web.send(200, "text/html; charset=utf-8", h);
}

bool parseCoordinates(const String &s, double &lat, double &lon) {
  char extra;
  if (sscanf(s.c_str(), " %lf , %lf %c", &lat, &lon, &extra) != 2) return false;
  return fabs(lat) <= 90 && fabs(lon) <= 180;
}

void saveSettings(const String &ssid, String pass, const String &place, int units) {
  {
    Guard g;
    if (!pass.length() && ssid == settings.ssid) pass = settings.pass;
  }
  double lat = settings.lat, lon = settings.lon;
  bool located = settings.located;
  if (place != settings.place || !located) {
    lat = lon = 0;
    located = parseCoordinates(place, lat, lon);
  }
  prefs.putInt("saves", prefs.getInt("saves", 0) + 1);
  prefs.putString("ssid", ssid);
  prefs.putString("pass", pass);
  prefs.putString("place", place);
  prefs.putDouble("lat", lat);
  prefs.putDouble("lon", lon);
  prefs.putBool("located", located);
  prefs.putInt("units", constrain(units, 0, 1));
}

void saveForm() {
  String ssid = web.arg("other"), pass = web.arg("pass"), place = web.arg("place");
  ssid.trim();
  if (!ssid.length()) ssid = web.arg("ssid");
  place.trim();
  if (!ssid.length() || !place.length()) return badSaves++, sendForm("Choose a Wi-Fi network and enter a location.");
  if (parseNight(web.arg("night"), settings.nightFrom, settings.nightTo)) saveNight();
  setAlert(web.arg("alert") != "0");
  saveSettings(ssid, pass, place, web.arg("units").toInt());
  web.send(200, "text/html; charset=utf-8",
           "<meta name=viewport content='width=device-width'><h2>Saved</h2><p>The radar is restarting.</p>");
  delay(1000);
  ESP.restart();
}

void startSetup() {
  inSetup = true;
  static const char letters[] = "abcdefghjkmnpqrstuvwxyz23456789";
  // Keep the same password between restarts so phones can rejoin.
  apPass = prefs.getString("appass", "");
  if (apPass.length() != 8) {
    apPass = "";
    for (int i = 0; i < 8; i++) apPass += letters[esp_random() % (sizeof letters - 1)];
    prefs.putString("appass", apPass);
  }
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);
  findNetworks();
  WiFi.mode(WIFI_AP);
  WiFi.softAP(apName.c_str(), apPass.c_str());
  // Small C3 boards often distort at full power, which stops phones joining.
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  delay(100);
  dns.start(53, "*", WiFi.softAPIP());
  web.on("/save", HTTP_POST, saveForm);
  web.onNotFound([] { sendForm(); });
  web.begin();
}

// ---------------------------------------------------------------- drawing

void drawSetup() {
  p.s.fillScreen(TFT_WHITE);
  p.text(p.body, "Scan to set up", 0, -88, 0x111111);
  p.s.qrcode("WIFI:T:WPA;S:" + apName + ";P:" + apPass + ";;", 60, 42 - p.stripY, 120, 3);
  p.text(p.small, "Wi-Fi: " + apName, 0, 57, 0x111111);
  p.text(p.small, "Password: " + apPass, 0, 74, 0x111111);
  p.text(p.small, "then 192.168.4.1", 0, 91, 0x111111);
}

void drawStrip(int y) {
  p.stripY = y;
  if (inSetup) return drawSetup();
  p.s.fillScreen(Painter::c(BG));
  if (wv.step == HOME) pageFlights();
  else drawWifi();
}

void render() {
  uint32_t t0 = millis();
  if (!inSetup) {
    prepareFlights();
    prepareWifi();
  }
  lcd.startWrite();
  for (int y = 0; y < 240; y += STRIP_H) {
    drawStrip(y);
    p.s.pushSprite(0, y);
    lcd.waitDMA();  // the strip buffer is reused, so let it finish sending first
  }
  lcd.endWrite();
  drawMs = millis() - t0;
}

// ------------------------------------------------------------- night mode

bool isNight() {
  int from = settings.nightFrom, to = settings.nightTo;
  if (from == to || !zoneKnown || time(nullptr) < 1700000000) return false;
  int h = (time(nullptr) + utcOffset) / 3600 % 24;
  return from < to ? h >= from && h < to : h >= from || h < to;
}

void updateBrightness() {
  static uint32_t last = 0;
  if (millis() - last < 15) return;
  last = millis();
  dimmed = isNight() && millis() - lastTouchMs > WAKE_MS && !inSetup && wifiStep == HOME;
  int target = dimmed ? DIM : BRIGHT;
  if (brightness == target) return;
  brightness = target > brightness ? min(target, brightness + 12) : max(target, brightness - 3);  // wake fast, fade slowly
  lcd.setBrightness(brightness);
}

// ------------------------------------------------------------------ input

void onHold() {
  if (inSetup) {
    if (settings.ssid.length()) ESP.restart();  // leave setup unchanged
    return;
  }
  prefs.putBool("setup", true);
  ESP.restart();
}

void handleTouch() {
  static bool down = false, held = false, wakeOnly = false;
  static int x0, y0, x1, y1, misses = 0, step = HOME;
  static uint32_t t0;
  int x, y;
  if (touch.read(x, y)) {
    misses = 0;
    bool first = !down;
    if (first) {
      down = true;
      step = wifiStep;
      held = false;
      wakeOnly = dimmed;  // the first touch at night just brightens the screen
      x0 = x;
      y0 = y;
      t0 = millis();
    }
    lastTouchMs = millis();
    x1 = x;
    y1 = y;
    if (step != HOME) {
      if (!wakeOnly && step == wifiStep) holdWifi(x - 120, y - 120, first);
      return;
    }
    if (!held && wifiStep == HOME && millis() - t0 > 3000 && abs(x1 - x0) < 25 && abs(y1 - y0) < 25) {
      held = true;
      onHold();
    }
  } else if (down && ++misses >= 2) {
    down = false;
    if (held || wakeOnly || inSetup) return;
    if (step != wifiStep) return;  // the page changed under the finger
    int dx = x1 - x0, dy = y1 - y0;
    if (step != HOME) return releaseWifi(x1 - 120, y1 - 120, dx, dy);
    if (abs(dy) > 40 && abs(dy) > abs(dx)) zoomFlights(dy < 0 ? -1 : 1);  // up = closer
    else if (abs(dx) > 40 && abs(dx) > abs(dy)) changeScreen(dx < 0 ? 1 : -1);
    else if (abs(dx) < 20 && abs(dy) < 20) tapFlights(x0 - 120, y0 - 120);
  }
}

// -------------------------------------------------- USB setup and testing

// USB setup, used by setup_usb.py.
void sendInfo() {
  JsonDocument d;
  d["setup"] = inSetup;
  d["located"] = settings.located;
  d["night"] = nightText();
  d["alert"] = settings.alert;
  {
    Guard g;
    d["ready"] = flightsAt > 0;
    d["status"] = String(flightNote);
  }
  JsonArray list = d["networks"].to<JsonArray>();
  for (auto &n : networks) list.add(n);
  Serial.print("INFO ");
  serializeJson(d, Serial);
  Serial.println();
}

void saveFromUsb(const String &json) {
  JsonDocument d;
  if (demo || deserializeJson(d, json) || !(d["ssid"] | "")[0]) {
    Serial.println("ERROR");
    return;
  }
  if (parseNight(d["night"] | "", settings.nightFrom, settings.nightTo)) saveNight();
  if (d["alert"].is<bool>()) setAlert(d["alert"]);
  String place = d["place"] | "";
  if (!place.length()) place = settings.place;
  saveSettings(d["ssid"].as<String>(), d["pass"] | "", place, d["units"] | settings.units);
  Serial.println("SAVED {}");
  Serial.flush();
  delay(300);
  ESP.restart();
}

// Shows central London with made-up Wi-Fi names until the next restart, so
// screenshots give nothing private away. Nothing here is saved.
void startDemo() {
  Guard g;
  demo = true;
  settings.lat = 51.50;
  settings.lon = -0.12;
  settings.located = true;
  settings.alert = true;
  flights.count = 0;
  flightsAt = 0;
  selectedHex[0] = 0;
  flightsDue = dirty = true;
}

void sendScreenshot() {
  static const char hex[] = "0123456789abcdef";
  static char line[966];
  capturing = true;
  for (int y0 = 0; y0 < 240; y0 += STRIP_H) {
    drawStrip(y0);
    auto *px = (const uint8_t *)p.s.getBuffer();
    for (int y = 0; y < STRIP_H; y++) {
      snprintf(line, sizeof line, "%03d ", y0 + y);
      for (int i = 0; i < 480; i++) {
        uint8_t b = px[y * 480 + i];
        line[4 + i * 2] = hex[b >> 4];
        line[5 + i * 2] = hex[b & 15];
      }
      line[964] = '\n';
      Serial.write((uint8_t *)line, 965);
      Serial.flush();
      delay(6);
    }
  }
  capturing = false;
  Serial.println("END");
}

void runCommand(const String &cmd) {
  int x, y;
  if (cmd == "info") sendInfo();
  else if (cmd.startsWith("save ")) saveFromUsb(cmd.substring(5));
  else if (cmd == "setup") onHold();
  else if (cmd == "shot") sendScreenshot();
  else if (cmd == "demo on" && !inSetup) {
    startDemo();
    Serial.println("DEMO");
  } else if (cmd == "demo off") ESP.restart();
  else if (cmd == "next" && wifiStep == HOME) changeScreen(1);
  else if (cmd == "prev" && wifiStep == HOME) changeScreen(-1);
  else if (cmd == "alert on" || cmd == "alert off") {
    setAlert(cmd == "alert on");
    Serial.println(settings.alert ? "ALERT \"on\"" : "ALERT \"off\"");
  }
  else if (cmd.startsWith("alertkm ")) alertKm = cmd.substring(8).toFloat();  // for testing, not saved
  else if (cmd == "zoom+") zoomFlights(-1);
  else if (cmd == "zoom-") zoomFlights(1);
  else if (sscanf(cmd.c_str(), "tap %d %d", &x, &y) == 2) {
    lastTouchMs = millis();
    if (wifiStep == HOME) tapFlights(x, y);
    else tapWifi(x, y);
  }
  // For testing: ask for a password even if the network is already saved.
  else if (cmd == "testtyping") testTyping = true;
  else if (cmd.startsWith("night ")) {
    if (parseNight(cmd.substring(6), settings.nightFrom, settings.nightTo)) {
      saveNight();
      Serial.println("NIGHT \"" + nightText() + "\"");
    } else {
      Serial.println("ERROR");
    }
  } else if (cmd == "log") {
    for (int i = max(0, requestCount - 10); i < requestCount; i++) {
      Request &q = requests[i % 10];
      Serial.printf("%s %d %u heap=%u block=%u\n", q.host, q.code, q.ms, q.heap, q.block);
    }
  } else if (cmd == "status") {
    Guard g;  // never prints Wi-Fi details or the location
    Serial.printf("reset=%d up=%lus setup=%d wifi=%d reason=%d rssi=%d flights=%d/%d shown=%d age=%lds range=%d screen=%d near=%d over=%d map=%d/%d route=%d "
                  "wstep=%d typed=%d nets=%d note='%s' zone=%d night=%d dim=%d bright=%d draw=%ums requests=%d heap=%u min=%u block=%u\n",
                  (int)esp_reset_reason(), millis() / 1000, inSetup, WiFi.status() == WL_CONNECTED, wifiReason, WiFi.RSSI(),
                  flights.count, flights.received, fv.count, flightsAt ? (long)(millis() - flightsAt) / 1000 : -1L,
                  RANGES_KM[rangeIdx], screen, fv.nearCount, (int)fv.over(), (int)radarMap.lineCount(), (int)radarMap.labelCount(), fv.routeKnown, wifiStep, (int)strlen(entry), netCount, flightNote, (int)zoneKnown, isNight(), (int)dimmed, brightness,
                  drawMs, requestCount, ESP.getFreeHeap(), ESP.getMinFreeHeap(), ESP.getMaxAllocHeap());
  }
}

void handleSerial() {
  static String cmd;
  while (Serial.available()) {
    char c = Serial.read();
    if (c != '\n') {
      if (cmd.length() < 700) cmd += c;
      continue;
    }
    runCommand(cmd);
    cmd = "";
  }
}

// ------------------------------------------------------------------- main

void setup() {
  Serial.begin(115200);
  lock = xSemaphoreCreateMutex();
  lcd.init();
  lcd.setBrightness(BRIGHT);
  if (!p.begin()) {
    lcd.drawString("Out of memory", 80, 115);
    while (true) delay(1000);
  }
  touch.begin();
  prefs.begin("radar");
  settings.ssid = prefs.getString("ssid", "");
  settings.pass = prefs.getString("pass", "");
  settings.place = prefs.getString("place", "");
  settings.lat = prefs.getDouble("lat", 0);
  settings.lon = prefs.getDouble("lon", 0);
  settings.located = prefs.getBool("located", false);
  settings.units = constrain(prefs.getInt("units", METRIC), 0, 1);
  settings.nightFrom = constrain(prefs.getInt("nightFrom", 22), 0, 23);
  settings.nightTo = constrain(prefs.getInt("nightTo", 7), 0, 23);
  settings.alert = prefs.getBool("alert", true);
  rangeIdx = constrain(prefs.getInt("range", 1), 0, 3);
  render();

  bool wantSetup = prefs.getBool("setup", false);
  if (wantSetup) prefs.putBool("setup", false);
  if (wantSetup || !settings.ssid.length()) startSetup();
  else xTaskCreate(networkTask, "network", 12288, nullptr, 1, nullptr);
  dirty = true;
  enableLoopWDT();  // restart if the main loop ever freezes
}

void loop() {
  if (inSetup) {
    dns.processNextRequest();
    web.handleClient();
  }
  handleTouch();
  handleSerial();
  checkWifiIdle();
  updateBrightness();
  static uint32_t lastDraw = 0;
  if (dirty || (!inSetup && millis() - lastDraw >= (dimmed || screen != RADAR ? 500 : 130))) {
    dirty = false;
    lastDraw = millis();
    render();
  }
  delay(5);
}
