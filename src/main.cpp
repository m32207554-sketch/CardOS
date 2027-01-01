#include <M5Cardputer.h>
#include <algorithm>
#include <vector>

M5Canvas screen(&M5Cardputer.Display);

enum class App { Menu, Notepad, Info };
App app = App::Menu;

const char* ITEMS[] = {"Notepad", "System Info"};
const int ITEM_COUNT = 2;
int selected = 0;

String note;
std::vector<char> lastKeys;
bool lastEnter = false;
bool lastDel = false;
uint32_t lastRefresh = 0;

void header(const char* title) {
  screen.fillScreen(TFT_BLACK);
  screen.fillRect(0, 0, screen.width(), 22, TFT_NAVY);
  screen.setTextSize(2);
  screen.setTextColor(TFT_WHITE);
  screen.setCursor(6, 3);
  screen.print(title);
}

void hint(const char* text) {
  screen.setTextSize(1);
  screen.setTextColor(TFT_DARKGREY);
  screen.setCursor(4, 125);
  screen.print(text);
}

void drawMenu() {
  header("CardOS 0.1");
  for (int i = 0; i < ITEM_COUNT; i++) {
    screen.setTextColor(i == selected ? TFT_GREEN : TFT_WHITE);
    screen.setCursor(8, 36 + i * 26);
    screen.print(i == selected ? "> " : "  ");
    screen.print(ITEMS[i]);
  }
  hint("; up   . down   Enter open");
}

void drawNotepad() {
  header("Notepad");
  std::vector<String> lines(1);
  String text = note + "_";
  for (unsigned int i = 0; i < text.length(); i++) {
    char c = text[i];
    if (c == '\n') {
      lines.push_back("");
      continue;
    }
    if (lines.back().length() >= 19) lines.push_back("");
    lines.back() += c;
  }
  int first = std::max(0, (int)lines.size() - 5);
  screen.setTextColor(TFT_WHITE);
  for (int i = first; i < (int)lines.size(); i++) {
    screen.setCursor(4, 28 + (i - first) * 18);
    screen.print(lines[i]);
  }
  hint("` back to menu");
}

void drawInfo() {
  header("System Info");
  screen.setTextColor(TFT_WHITE);
  screen.setCursor(0, 30);
  screen.printf(" Battery: %d%%\n", (int)M5Cardputer.Power.getBatteryLevel());
  screen.printf(" Free RAM: %u KB\n", (unsigned)(ESP.getFreeHeap() / 1024));
  screen.printf(" Flash: %u MB\n", (unsigned)(ESP.getFlashChipSize() / 1048576));
  screen.printf(" CPU: %u MHz\n", (unsigned)ESP.getCpuFreqMHz());
  screen.printf(" Uptime: %u s\n", (unsigned)(millis() / 1000));
  hint("` back to menu");
}

void draw() {
  if (app == App::Menu) drawMenu();
  else if (app == App::Notepad) drawNotepad();
  else drawInfo();
  screen.pushSprite(0, 0);
}

void onChar(char c) {
  if (app != App::Menu && c == '`') {
    app = App::Menu;
  } else if (app == App::Menu) {
    if (c == ';') selected = (selected + ITEM_COUNT - 1) % ITEM_COUNT;
    if (c == '.') selected = (selected + 1) % ITEM_COUNT;
  } else if (app == App::Notepad && note.length() < 500) {
    note += c;
  }
}

void onEnter() {
  if (app == App::Menu) {
    app = (selected == 0) ? App::Notepad : App::Info;
  } else if (app == App::Notepad && note.length() < 500) {
    note += '\n';
  }
}

void onDelete() {
  if (app == App::Notepad && note.length() > 0) {
    note.remove(note.length() - 1);
  }
}

void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);
  M5Cardputer.Display.setRotation(1);
  screen.createSprite(M5Cardputer.Display.width(), M5Cardputer.Display.height());

  screen.fillScreen(TFT_BLACK);
  screen.setTextColor(TFT_GREEN);
  screen.setTextSize(4);
  screen.setCursor(48, 40);
  screen.print("CardOS");
  screen.setTextSize(1);
  screen.setCursor(90, 90);
  screen.print("booting...");
  screen.pushSprite(0, 0);
  delay(1500);
  draw();
}

void loop() {
  M5Cardputer.update();
  auto keys = M5Cardputer.Keyboard.keysState();
  bool changed = false;

  // Only react to keys that were not already held down
  for (char c : keys.word) {
    if (std::find(lastKeys.begin(), lastKeys.end(), c) == lastKeys.end()) {
      onChar(c);
      changed = true;
    }
  }
  if (keys.enter && !lastEnter) { onEnter(); changed = true; }
  if (keys.del && !lastDel) { onDelete(); changed = true; }

  lastKeys = keys.word;
  lastEnter = keys.enter;
  lastDel = keys.del;

  if (app == App::Info && millis() - lastRefresh > 1000) changed = true;
  if (changed) {
    lastRefresh = millis();
    draw();
  }
  delay(10);
}
