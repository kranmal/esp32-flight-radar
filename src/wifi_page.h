// The Wi-Fi screen: shows the current network, lists others and has a keyboard
// for the password. Included once by main.cpp, after flight_page.h.
// Drawing and touch run in the main loop; the network task does the scanning
// and joining, then moves `wifiStep` on.
#pragma once

enum WifiStep { HOME, SCANNING, PICK, TYPING, JOINING, FAILED };
enum WifiAsk { NOTHING, SCAN, JOIN };
volatile int wifiStep = HOME, wifiAsk = NOTHING;

struct Net {
  char ssid[33];
  int8_t rssi;
  bool open, supported, known, current;
};
constexpr int MAX_NETS = 24, ROWS = 4, NET_H = 35, NET_TOP = -72, MAX_PASS = 64;
Net nets[MAX_NETS];  // written only while scanning, read only while picking
int netCount = 0, netPage = 0;

// What to join. Set by the main loop before it asks, then left alone.
Net target;
char entry[MAX_PASS + 1] = "";
bool useKnown = false;  // use the remembered password

char wifiError[32] = "";
bool showEntry = false, capturing = false, testTyping = false;
int keyPage = 0, shift = 0;  // shift: 0 off, 1 next letter, 2 locked

// Printable keys use their own character as the code.
enum Key { K_NONE, K_SHIFT, K_DEL, K_PAGE, K_JOIN, K_CANCEL, K_SHOW };
int hoverKey = K_NONE;
uint32_t deleteAt = 0;
bool deleteRepeated = false;

struct WifiView {
  int step = HOME, rssi = 0;
  bool online = false;
  char name[33] = "", note[32] = "";
} wv;

void prepareWifi() {
  Guard g;
  wv.step = wifiStep;
  wv.online = WiFi.status() == WL_CONNECTED;
  wv.rssi = wv.online ? WiFi.RSSI() : 0;
  strlcpy(wv.name, demo ? "Home Wi-Fi" : settings.ssid.c_str(), sizeof wv.name);
  strlcpy(wv.note, flightNote, sizeof wv.note);
}

const char *signalWord(int rssi) { return rssi > -60 ? "strong" : rssi > -75 ? "good" : "weak"; }

String netName(const char *ssid) {
  String s = ascii(ssid);
  s.trim();
  return s.length() ? s : String("(unnamed)");
}

void closeWifi() {
  memset(entry, 0, sizeof entry);
  showEntry = testTyping = false;
  hoverKey = K_NONE;
  wifiStep = HOME;
  dirty = true;
}

void openWifi() {
  closeWifi();
  netPage = 0;
  wifiStep = SCANNING;
  wifiAsk = SCAN;
}

void startTyping() {
  keyPage = shift = 0;
  hoverKey = K_NONE;
  wifiStep = TYPING;
}

void startJoin(bool known) {
  useKnown = known;
  showEntry = false;
  hoverKey = K_NONE;
  wifiStep = JOINING;
  wifiAsk = JOIN;
}

// --------------------------------------------------------------- keyboard

bool canJoin() { return strlen(entry) >= 8; }  // the shortest a Wi-Fi password can be

// Calls f(code, x, y, w, h, label) for every key, so that drawing and touch
// always agree.
template <class F>
void eachKey(F f) {
  static const char *rows[3][3] = {{"qwertyuiop", "asdfghjkl", "zxcvbnm"},
                                   {"1234567890", "-/:;()&@\"", ".,?!'#+"},
                                   {"[]{}%^*=_$", "\\|~<>`", ".,?!'#+"}};
  char label[2] = "";
  for (int r = 0; r < 3; r++) {
    const char *keys = rows[keyPage][r];
    int n = strlen(keys), w = r == 1 ? 24 : 22, x = -n * w / 2;
    for (int i = 0; i < n; i++) {
      label[0] = keyPage == 0 && shift ? toupper(keys[i]) : keys[i];
      f(label[0], x + i * w, -44 + r * 32, w, 32, label);
    }
  }
  f(K_SHIFT, -106, 20, 29, 32, keyPage == 0 ? (shift == 2 ? "AA" : "Aa") : keyPage == 1 ? "#=" : "12");
  f(K_DEL, 77, 20, 29, 32, "Del");
  f(K_PAGE, -84, 52, 44, 32, keyPage ? "abc" : "123");
  f(' ', -40, 52, 66, 32, "space");
  f(K_JOIN, 26, 52, 58, 32, "Join");
  f(K_CANCEL, -40, 86, 80, 26, "Cancel");
  f(K_SHOW, -92, -77, 184, 28, "");
}

// The key under a finger, or the closest one to a near miss.
int keyAt(int x, int y) {
  int best = 12 * 12, hit = K_NONE;
  eachKey([&](int code, int kx, int ky, int w, int h, const char *) {
    int dx = max(max(kx - x, x - (kx + w - 1)), 0), dy = max(max(ky - y, y - (ky + h - 1)), 0), d = dx * dx + dy * dy;
    if (d < best) {
      best = d;
      hit = code;
    }
  });
  return hit;
}

void deleteLast() {
  size_t n = strlen(entry);
  if (n) entry[n - 1] = 0;
  dirty = true;
}

void pressKey(int code) {
  size_t n = strlen(entry);
  if (code == K_SHIFT) {
    if (keyPage) keyPage = 3 - keyPage;
    else shift = (shift + 1) % 3;
  } else if (code == K_DEL) deleteLast();
  else if (code == K_PAGE) keyPage = keyPage ? 0 : 1;
  else if (code == K_SHOW) showEntry = !showEntry;
  else if (code == K_CANCEL) closeWifi();
  else if (code == K_JOIN) {
    if (canJoin()) startJoin(false);
  } else if (code >= ' ' && n < MAX_PASS) {
    entry[n] = code;
    entry[n + 1] = 0;
    if (shift == 1 && isalpha(code)) shift = 0;
  }
  dirty = true;
}

// ------------------------------------------------------------------ touch

// Coordinates are relative to the centre of the screen.
void tapWifi(int x, int y) {
  dirty = true;
  if (wifiStep == TYPING) return pressKey(keyAt(x, y));
  if (wifiStep == SCANNING) {
    if (y > 50) closeWifi();
  } else if (wifiStep == FAILED) {
    if (y > 52) closeWifi();
    else if (y > 4) target.open ? startJoin(false) : startTyping();
  } else if (wifiStep == PICK) {
    int pages = max(1, (netCount + ROWS - 1) / ROWS);
    if (y >= NET_TOP + ROWS * NET_H) {
      if (pages > 1 && x > 0) netPage = (netPage + 1) % pages;
      else closeWifi();
      return;
    }
    int i = y < NET_TOP ? -1 : netPage * ROWS + (y - NET_TOP) / NET_H;
    if (i < 0 || i >= netCount || !nets[i].supported) return;
    target = nets[i];
    memset(entry, 0, sizeof entry);
    if (target.known && !testTyping) startJoin(true);
    else if (target.open) startJoin(false);
    else startTyping();
  }
}

// Called while a finger is down: shows which key will be typed when it lifts.
void holdWifi(int x, int y, bool first) {
  if (wifiStep != TYPING) return;
  int key = keyAt(x, y);
  if (first || key != hoverKey) {
    deleteAt = millis() + 600;
    deleteRepeated = false;
    hoverKey = key;
    dirty = true;
  }
  if (key == K_DEL && (int32_t)(millis() - deleteAt) >= 0) {
    deleteLast();
    deleteRepeated = true;
    deleteAt = millis() + 150;
  }
}

void releaseWifi(int x, int y, int dx, int dy) {
  if (wifiStep == TYPING) {
    int key = hoverKey;
    hoverKey = K_NONE;
    dirty = true;
    if (key != K_NONE && !(key == K_DEL && deleteRepeated)) pressKey(key);
  } else if (wifiStep == PICK && abs(dy) > 40 && abs(dy) > abs(dx)) {
    int last = max(0, (netCount - 1) / ROWS);
    netPage = constrain(netPage + (dy < 0 ? 1 : -1), 0, last);
    dirty = true;
  } else if (abs(dx) < 20 && abs(dy) < 20) {
    tapWifi(x, y);
  }
}

// Leaves the pages behind if nobody is using them, so flights resume.
void checkWifiIdle() {
  bool waiting = wifiStep == PICK || wifiStep == TYPING || wifiStep == FAILED;
  if (waiting && millis() - lastTouchMs > 120000) closeWifi();
}

// ---------------------------------------------------------------- drawing

bool onStrip(int y, int h) { return y + 120 < p.stripY + STRIP_H && y + h + 120 > p.stripY; }

void button(const char *label, int x, int y, int w, int h, uint32_t fill = TRACK, uint32_t ink = WHITE) {
  if (!onStrip(y, h)) return;
  p.bar(x, y, w, h, 8, fill);
  p.text(p.small, label, x + w / 2, y + h / 2 + 5, ink);
}

void drawWifiHome() {
  if (!fv.over()) p.text(p.head, "Wi-Fi", 0, -62, WHITE);
  p.text(p.body, wv.name[0] ? fit(p.body, netName(wv.name), 200) : String("No network"), 0, -26, SUN);
  p.text(p.small, wv.online ? String("Joined, ") + signalWord(wv.rssi) + " signal" : String(wv.note), 0, -4, PALE);
  button("Choose network", -76, 16, 152, 42, BLUE);
  p.text(p.small, "Hold for phone setup", 0, 80, 0x7F9BB5);
}

void drawPicker() {
  p.text(p.small, netCount ? "Choose a network" : "No networks found", 0, -82, WHITE);
  for (int r = 0; r < ROWS; r++) {
    int i = netPage * ROWS + r, y = NET_TOP + r * NET_H;
    if (i >= netCount || !onStrip(y, NET_H)) continue;
    const Net &n = nets[i];
    p.bar(-94, y, 188, NET_H - 2, 7, n.current ? 0x1F4D72 : TRACK);
    p.text(p.small, fit(p.small, netName(n.ssid), 172), 0, y + 14, n.supported ? WHITE : 0x7F9BB5);
    String about = !n.supported ? "Not supported"
                                : String(n.current ? "Joined" : n.known ? "Saved" : n.open ? "No password" : "Password") + ", " +
                                      signalWord(n.rssi);
    p.text(p.small, about, 0, y + 29, n.supported ? PALE : 0x7F9BB5);
  }
  if (netCount > ROWS) {
    button("Back", -58, 73, 55, 27);
    button("More", 3, 73, 55, 27);
  } else {
    button("Back", -40, 73, 80, 27);
  }
}

void drawKeyboard() {
  p.text(p.small, fit(p.small, netName(target.ssid), 132), 0, -84, SUN);
  if (hoverKey > ' ') {  // a big preview, as fingers cover the small keys
    p.bar(-92, -77, 184, 28, 8, BLUE);
    char big[2] = {(char)hoverKey, 0};
    p.text(p.head, big, 0, -56, WHITE);
  } else if (onStrip(-77, 28)) {
    p.bar(-92, -77, 184, 28, 8, 0x0E2234);
    size_t n = strlen(entry);
    String shown = entry;
    // Screenshots over USB never include a real password.
    if (!showEntry || (capturing && !testTyping)) {
      shown = "";
      for (size_t i = 0; i < n; i++) shown += '*';
    }
    p.s.setFont(&p.small.font);
    while (p.s.textWidth(shown) > 128) shown.remove(0, 1);
    p.text(p.small, n ? shown : String("Password"), -18, -58, n ? WHITE : 0x7F9BB5);
    p.text(p.small, showEntry ? "Hide" : "Show", 70, -58, SKY);
  }
  eachKey([](int code, int x, int y, int w, int h, const char *label) {
    if (code == K_SHOW || !onStrip(y, h)) return;
    bool lit = code == hoverKey || (code == K_SHIFT && !keyPage && shift);
    bool ready = code == K_JOIN && canJoin();
    uint32_t fill = lit || ready ? BLUE : code < ' ' ? 0x0E2234 : TRACK;
    p.s.fillRoundRect(p.X(x + 1), p.Y(y + 1), w - 2, h - 2, 4, Painter::c(fill));
    bool letter = code > ' ';
    p.text(letter ? p.body : p.small, label, x + w / 2, y + h / 2 + (letter ? 6 : 5),
           code == K_JOIN && !ready ? 0x7F9BB5 : WHITE);
  });
}

void drawWifi() {
  if (wv.step == PICK) drawPicker();
  else if (wv.step == TYPING) drawKeyboard();
  else if (wv.step == SCANNING) {
    p.text(p.body, "Looking for networks", 0, 0, PALE);
    button("Cancel", -44, 58, 88, 32);
  } else if (wv.step == JOINING) {
    p.text(p.body, "Joining", 0, -14, PALE);
    p.text(p.body, fit(p.body, netName(target.ssid), 210), 0, 12, SUN);
  } else if (wv.step == FAILED) {
    p.text(p.body, fit(p.body, netName(target.ssid), 180), 0, -52, SUN);
    p.text(p.body, wifiError, 0, -24, WHITE);
    button("Try again", -66, 8, 132, 38, BLUE);
    button("Back", -44, 56, 88, 34);
  }
}
