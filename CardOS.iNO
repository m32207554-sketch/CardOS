// CardOS: a small OS-like shell for the M5Stack Cardputer ADV
// Board: M5Cardputer. Libraries: M5Cardputer (1.1.0+), M5Unified, M5GFX
#include <M5Cardputer.h>
#include <SPI.h>
#include <SD.h>
#include <WiFi.h>
#include <Preferences.h>
#include <time.h>
#include <vector>
#include <esp_rom_sys.h>

// Startup checkpoints, shown once each in the serial console
#define STEP(s) do { static bool done = false; if (!done) { done = true; esp_rom_printf("CardOS: %s\n", s); } } while (0)

#define TZ_RULE "EST5EDT,M3.2.0,M11.1.0"  // US Eastern; change for your zone
const int COLS = 39, ROWS = 10, LH = 12, TOP = 15, MAXFILE = 8000;

M5Canvas cv(&M5.Display);
Preferences prefs;
bool sdOk = false;
int bright = 115, vol = 80;

struct Press { char c = 0; bool enter = false, del = false, esc = false, fn = false; };
String queued, held;
bool wasEnter = false, wasDel = false;

// ---------- Keyboard ----------
bool readKey(Press &k) {
  STEP("7 reading keys");
  M5Cardputer.update();
  STEP("8 keys ok");
  auto &kb = M5Cardputer.Keyboard;
  if (kb.isChange()) {
    auto s = kb.keysState();
    String now;
    for (char c : s.word) { now += c; if (held.indexOf(c) < 0) queued += c; }
    held = now;
    bool en = s.enter && !wasEnter, dl = s.del && !wasDel;
    wasEnter = s.enter; wasDel = s.del;
    if (en || dl) { k = Press(); k.enter = en; k.del = dl; return true; }
  }
  if (!queued.length()) return false;
  k = Press();
  k.c = queued[0];
  queued.remove(0, 1);
  k.fn = kb.keysState().fn;
  k.esc = k.fn && k.c == '`';
  return true;
}

Press waitKey() {  // returns an empty press every 10 s so the clock refreshes
  Press k;
  uint32_t t = millis();
  while (!readKey(k)) {
    if (millis() - t > 10000) return Press();
    delay(10);
  }
  return k;
}

// ---------- UI ----------
void header(const String &title) {
  cv.fillScreen(TFT_BLACK);
  cv.fillRect(0, 0, 240, 13, TFT_NAVY);
  cv.setTextColor(TFT_WHITE);
  cv.setCursor(3, 3);
  cv.print(title.substring(0, 25));
  struct tm now;
  char clk[8] = "--:--";
  if (getLocalTime(&now, 0)) strftime(clk, sizeof clk, "%H:%M", &now);
  cv.setCursor(164, 3);
  cv.printf("%c %s %3d%%", WiFi.status() == WL_CONNECTED ? 'W' : '-', clk,
            (int)M5Cardputer.Power.getBatteryLevel());
}

void splash(const String &title, const String &body) {
  header(title);
  cv.setCursor(0, TOP + 2);
  cv.print(body);
  cv.pushSprite(0, 0);
}

void message(const String &title, const String &body) {
  while (true) {
    splash(title, body);
    Press k = waitKey();
    if (k.c || k.enter || k.del) return;
  }
}

int pickList(const String &title, const std::vector<String> &items, int &sel, char &hot) {
  int n = items.size();
  if (sel >= n) sel = 0;
  while (true) {
    header(title);
    int first = max(0, sel - ROWS + 1);
    for (int i = first; i < n && i < first + ROWS; i++) {
      int y = TOP + (i - first) * LH;
      if (i == sel) cv.fillRect(0, y - 1, 240, LH, TFT_DARKGREEN);
      cv.setCursor(4, y + 1);
      cv.print(items[i].substring(0, COLS));
    }
    STEP("5 menu drawn");
    cv.pushSprite(0, 0);
    STEP("6 menu on screen");
    Press k = waitKey();
    hot = k.c;
    if (k.c == '`' || k.del) return -1;
    if (!n) continue;
    if (k.c == ';') sel = (sel + n - 1) % n;
    if (k.c == '.') sel = (sel + 1) % n;
    if (k.enter || k.c == 'd') return sel;
    if (k.c >= '1' && k.c <= '9' && k.c - '1' < n) return sel = k.c - '1';
  }
}

bool prompt(const String &title, String &out, bool secret) {
  while (true) {
    String shown = out;
    if (secret) for (int i = 0; i < shown.length(); i++) shown[i] = '*';
    splash(title, String("> ") + shown + "_\n\nEnter = OK    Fn+` = cancel");
    Press k = waitKey();
    if (k.esc) return false;
    if (k.enter) return out.length() > 0;
    if (k.del) { if (out.length()) out.remove(out.length() - 1); }
    else if (k.c && out.length() < 64) out += k.c;
  }
}

// ---------- Storage ----------
bool needSD() {
  if (!sdOk) sdOk = SD.begin(12, SPI, 25000000);
  if (!sdOk) message("SD card", "No card found.\nInsert a FAT32 microSD.");
  return sdOk;
}

String joinPath(const String &d, const String &n) {
  if (n.startsWith("/")) return n;
  return d == "/" ? d + n : d + "/" + n;
}

String parentDir(const String &p) {
  int i = p.lastIndexOf('/');
  return i <= 0 ? String("/") : p.substring(0, i);
}

std::vector<String> listDir(const String &path) {
  std::vector<String> out;
  File d = SD.open(path);
  if (!d) return out;
  for (File f = d.openNextFile(); f; f = d.openNextFile())
    out.push_back(String(f.name()) + (f.isDirectory() ? "/" : ""));
  return out;
}

bool saveFile(const String &path, const String &text) {
  String tmp = path + ".tmp";
  File f = SD.open(tmp, FILE_WRITE);
  if (!f) return false;
  bool ok = f.print(text) == text.length();
  f.close();
  if (!ok) return false;
  SD.remove(path);
  return SD.rename(tmp, path);
}

// ---------- Text editor ----------
void editor(const String &path) {
  String text;
  if (SD.exists(path)) {
    File f = SD.open(path);
    if (!f || f.size() > MAXFILE) { message("Editor", "Can't open (max 8 KB)."); return; }
    while (f.available()) { char c = f.read(); if (c != '\r') text += c; }
  }
  int cur = text.length(), top = 0;
  bool dirty = false;
  while (true) {
    std::vector<int> start = {0};  // where each screen line begins
    for (int i = 0, col = 0; i < text.length(); i++)
      if (text[i] == '\n' || ++col == COLS) { start.push_back(i + 1); col = 0; }
    int line = start.size() - 1;
    while (start[line] > cur) line--;
    int col = cur - start[line];
    if (line < top) top = line;
    if (line >= top + ROWS) top = line - ROWS + 1;

    header(String(dirty ? "*" : "") + path);
    for (int l = top; l < (int)start.size() && l < top + ROWS; l++) {
      int end = l + 1 < (int)start.size() ? start[l + 1] : text.length();
      cv.setCursor(2, TOP + (l - top) * LH);
      for (int i = start[l]; i < end; i++)
        if (text[i] != '\n') cv.print(text[i]);
    }
    cv.fillRect(2 + col * 6, TOP + (line - top) * LH + 9, 6, 2, TFT_YELLOW);
    cv.pushSprite(0, 0);

    Press k = waitKey();
    auto moveTo = [&](int l) {
      if (l < 0 || l >= (int)start.size()) return;
      int len = l + 1 < (int)start.size() ? start[l + 1] - start[l] - 1
                                          : text.length() - start[l];
      cur = start[l] + min(col, len);
    };
    if (k.esc) {
      if (!dirty || saveFile(path, text)) return;
      message("Editor", "Save failed! Fn+X discards.");
    } else if (k.fn && k.c) {
      if (k.c == ';') moveTo(line - 1);
      if (k.c == '.') moveTo(line + 1);
      if (k.c == ',' && cur > 0) cur--;
      if (k.c == '/' && cur < text.length()) cur++;
      if (k.c == 's') { if (saveFile(path, text)) dirty = false; else message("Editor", "Save failed!"); }
      if (k.c == 'x') return;
    } else if (k.del) {
      if (cur > 0) { text.remove(cur - 1, 1); cur--; dirty = true; }
    } else if ((k.c || k.enter) && text.length() < MAXFILE) {
      char ch = k.enter ? '\n' : k.c;
      text = text.substring(0, cur) + ch + text.substring(cur);
      cur++;
      dirty = true;
    }
  }
}

// ---------- Apps ----------
void filesApp(const String &root) {
  if (!needSD()) return;
  if (!SD.exists(root)) SD.mkdir(root);
  String dir = root;
  int sel = 0;
  char hot;
  while (true) {
    std::vector<String> items = listDir(dir);
    items.insert(items.begin(), "+ New file");
    int i = pickList(dir + "  (d=del)", items, sel, hot);
    if (i < 0) {
      if (dir == root) return;
      dir = parentDir(dir); sel = 0;
      continue;
    }
    if (i == 0) {
      String name;
      if (hot != 'd' && prompt("File name", name, false)) {
        if (name.indexOf('.') < 0) name += ".txt";
        editor(joinPath(dir, name));
      }
      continue;
    }
    String name = items[i];
    bool isDir = name.endsWith("/");
    if (isDir) name.remove(name.length() - 1);
    String p = joinPath(dir, name);
    if (hot == 'd') {
      int yn = 0; char h;
      if (pickList("Delete " + name + "?", {"No", "Yes"}, yn, h) == 1) {
        if (!(isDir ? SD.rmdir(p) : SD.remove(p))) message("Files", "Delete failed (folder not empty?)");
        sel = 0;
      }
    } else if (isDir) { dir = p; sel = 0; }
    else editor(p);
  }
}

std::vector<String> term = {"CardOS shell. Type help"};

void say(const String &s) {
  int i = 0;
  do { term.push_back(s.substring(i, i + COLS)); i += COLS; } while (i < s.length());
  while (term.size() > 100) term.erase(term.begin());
}

void runCommand(const String &line, String &cwd) {
  say("$ " + line);
  int sp = line.indexOf(' ');
  String cmd = sp < 0 ? line : line.substring(0, sp);
  String arg = sp < 0 ? String("") : line.substring(sp + 1);
  String p = joinPath(cwd, arg);
  if (cmd == "help") say("ls cd cat mkdir rm edit echo free ip uptime clear reboot exit");
  else if (cmd == "echo") say(arg);
  else if (cmd == "free") say(String(ESP.getFreeHeap()) + " bytes free");
  else if (cmd == "ip") say(WiFi.localIP().toString());
  else if (cmd == "uptime") say(String(millis() / 1000) + " s");
  else if (cmd == "clear") term.clear();
  else if (cmd == "reboot") ESP.restart();
  else if (!needSD()) say("no SD card");
  else if (cmd == "ls") for (auto &n : listDir(arg.length() ? p : cwd)) say(n);
  else if (cmd == "cd") {
    if (arg == "..") cwd = parentDir(cwd);
    else { File f = SD.open(p); if (f && f.isDirectory()) cwd = p; else say("no such folder"); }
  }
  else if (!arg.length()) say("unknown command or missing name");
  else if (cmd == "mkdir") say(SD.mkdir(p) ? "ok" : "failed");
  else if (cmd == "rm") say(SD.remove(p) ? "removed" : "failed");
  else if (cmd == "edit") editor(p);
  else if (cmd == "cat") {
    File f = SD.open(p);
    if (!f || f.isDirectory()) say("can't open");
    else for (int n = 0; f.available() && n < 60; n++) say(f.readStringUntil('\n'));
  }
  else say("unknown command");
}

void terminalApp() {
  static String cwd = "/";
  String in;
  int back = 0;
  while (true) {
    header("Terminal " + cwd);
    int end = (int)term.size() - back;
    int first = max(0, end - (ROWS - 1));
    for (int i = first; i < end; i++) {
      cv.setCursor(2, TOP + (i - first) * LH);
      cv.print(term[i]);
    }
    cv.setTextColor(TFT_GREEN);
    cv.setCursor(2, TOP + (ROWS - 1) * LH);
    cv.print("$ " + in.substring(max(0, (int)in.length() - (COLS - 3))) + "_");
    cv.pushSprite(0, 0);
    Press k = waitKey();
    if (k.esc) return;
    if (k.fn && k.c == ';') { if (back < (int)term.size() - 1) back++; }
    else if (k.fn && k.c == '.') { if (back > 0) back--; }
    else if (k.del) { if (in.length()) in.remove(in.length() - 1); }
    else if (k.enter) {
      if (in == "exit") return;
      if (in.length()) runCommand(in, cwd);
      in = ""; back = 0;
    } else if (k.c) in += k.c;
  }
}

void wifiApp() {
  splash("WiFi", "Scanning...");
  if (WiFi.status() != WL_CONNECTED) WiFi.disconnect();
  int n = WiFi.scanNetworks();
  if (n <= 0) { message("WiFi", "No networks found."); return; }
  std::vector<String> names, rows;
  std::vector<bool> locked;
  for (int i = 0; i < n; i++) {
    names.push_back(WiFi.SSID(i));
    locked.push_back(WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
    rows.push_back(String(WiFi.RSSI(i)) + (locked[i] ? " * " : "   ") + names[i]);
  }
  WiFi.scanDelete();
  int sel = 0; char hot;
  int i = pickList("Pick a network", rows, sel, hot);
  if (i < 0) return;
  String pass;
  if (locked[i] && !prompt("Password", pass, true)) return;
  splash("WiFi", "Connecting...");
  WiFi.disconnect();
  WiFi.begin(names[i].c_str(), pass.c_str());
  for (int t = 0; t < 60 && WiFi.status() != WL_CONNECTED; t++) delay(250);
  if (WiFi.status() != WL_CONNECTED) { message("WiFi", "Connection failed."); return; }
  prefs.putString("ssid", names[i]);
  prefs.putString("pass", pass);
  configTzTime(TZ_RULE, "pool.ntp.org");
  message("WiFi", "Connected!\nIP: " + WiFi.localIP().toString());
}

void settingsApp() {
  int sel = 0; char hot;
  while (true) {
    int i = pickList("Settings", {"Brightness: " + String(bright), "Volume: " + String(vol), "Forget WiFi"}, sel, hot);
    if (i < 0) return;
    if (i == 0) {
      bright = bright >= 250 ? 25 : bright + 45;
      M5Cardputer.Display.setBrightness(bright);
      prefs.putInt("bright", bright);
    } else if (i == 1) {
      vol = vol >= 240 ? 0 : vol + 40;
      M5Cardputer.Speaker.setVolume(vol);
      M5Cardputer.Speaker.tone(1500, 80);
      prefs.putInt("vol", vol);
    } else {
      prefs.remove("ssid"); prefs.remove("pass");
      WiFi.disconnect();
      message("Settings", "WiFi forgotten.");
    }
  }
}

void infoApp() {
  String s = "CardOS 1.0\nFree RAM: " + String(ESP.getFreeHeap() / 1024) + " KB";
  s += "\nFlash: " + String(ESP.getFlashChipSize() / 1048576) + " MB";
  s += "\nBattery: " + String(M5Cardputer.Power.getBatteryVoltage()) + " mV";
  s += "\nSD: " + (sdOk ? String((uint32_t)(SD.cardSize() / 1048576)) + " MB" : String("none"));
  s += "\nIP: " + WiFi.localIP().toString();
  s += "\nMAC: " + WiFi.macAddress();
  message("System info", s);
}

// ---------- Boot and launcher ----------
void setup() {
  STEP("1 starting");
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);
  esp_rom_printf("CardOS: 2 board=%d\n", (int)M5.getBoard());
  M5Cardputer.Display.setRotation(1);
  esp_rom_printf("CardOS: 3 buffer=%p\n", cv.createSprite(240, 135));
  prefs.begin("cardos");
  bright = prefs.getInt("bright", bright);
  vol = prefs.getInt("vol", vol);
  M5Cardputer.Display.setBrightness(bright);
  M5Cardputer.Speaker.setVolume(vol);
  SPI.begin(40, 39, 14, 12);
  sdOk = SD.begin(12, SPI, 25000000);
  STEP("4 SD checked");
  WiFi.mode(WIFI_STA);
  String ssid = prefs.getString("ssid", "");
  if (ssid.length()) WiFi.begin(ssid.c_str(), prefs.getString("pass", "").c_str());
  configTzTime(TZ_RULE, "pool.ntp.org");
}

void loop() {
  static int sel = 0;
  char hot;
  int i = pickList("CardOS", {"1 Files", "2 Notes", "3 Terminal", "4 WiFi", "5 Settings", "6 System info"}, sel, hot);
  if (hot == 'd') return;
  if (i == 0) filesApp("/");
  if (i == 1) filesApp("/notes");
  if (i == 2) terminalApp();
  if (i == 3) wifiApp();
  if (i == 4) settingsApp();
  if (i == 5) infoApp();
}