// ===== Riddle Safe Box v2 (ESP32-C3 Super Mini + 0.96" OLED + SG90) =====
// Join the box's Wi-Fi with a phone and solve every riddle to open the door and reveal a letter.
// Display: lock icon + Korean riddle (Galmuri font), correct/wrong messages, blinking robot eyes while open
// Riddles, answers, hints and the letter can be edited from a phone: http://192.168.4.1/admin
// Web pages (riddle page and admin page) can be switched between Korean and English.
// Box screen (OLED) messages: Korean or English - automatic (English if the riddles have no Korean) or set on the admin page.
//
// Wiring: OLED 1 GND->GND, 2 VDD->3V3, 3 SCK->G9, 4 SDA->G8
//         Servo brown->GND, red->5V, orange(signal)->G3 / charger module IN+->5V, IN-->GND
// Board: ESP32C3 Dev Module  (Tools > USB CDC On Boot: Enabled)
// Libraries: U8g2 (olikraus), ESP32Servo
// galmuri_fonts.h (Korean font) must be in the same folder.

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <ESP32Servo.h>
#include "galmuri_fonts.h"

// ===== Settings (this is the only part you need to edit) =====
const char* AP_SSID = "OPEN_ME";   // Wi-Fi name (letters/numbers recommended)
const char* AP_PASS = "";          // Leave empty for an open network; otherwise 8+ characters

const int SDA_PIN   = 8;
const int SCL_PIN   = 9;
const int SERVO_PIN = 3;

// Servo lying flat: when locked (0 deg) the horn points into the latch slot on the left wall; when unlocked (90 deg) it points into the box.
// If it turns the wrong way, swap the two numbers.
const int LOCK_ANGLE   = 0;
const int UNLOCK_ANGLE = 90;

// true = a wrong answer sends you back one riddle (default: retry the same riddle)
const bool WRONG_GOES_BACK = false;
// true = closing the door restarts from the first riddle (false = stays solved, so 'Open door' opens it right away)
const bool RESET_ON_CLOSE = true;

// ----- Default riddles -----
// These are used until you save your own on the admin page (http://192.168.4.1/admin).
// After the first save, the riddles and letter live on the board and these defaults are ignored.
// { question, answers (separate several accepted answers with |), hint }
// Answers are compared ignoring spaces and upper/lower case.
// The display font has the 2,350 most common Hangul syllables (very rare ones may show as blanks).
const int MAX_RIDDLES = 5;
struct Riddle { const char* question; const char* answers; const char* hint; };

// Language of the default riddles and letter: 0 = Korean, 1 = English.
// The web installer on the build guide picks this to match the guide's language.
#ifndef DEFAULT_LANG_EN
#define DEFAULT_LANG_EN 0
#endif

#if DEFAULT_LANG_EN
const Riddle DEFAULT_RIDDLES[] = {
  { "What walks on four legs in the morning, two at noon and three in the evening?",
    "human|person|a human|a person|man|사람|인간",
    "The Sphinx asked this one. The answer is you!" },
  { "What gets shorter the more you use it?",
    "pencil|a pencil|crayon|a crayon|연필|크레파스|크레용",
    "You'll find it in a pencil case." },
  { "The day we first met? (4 digits, e.g. 0315)",   // <- replace with a riddle only you two know
    "0315",
    "It was spring, just before the cherry blossoms!" },
};
#else
const Riddle DEFAULT_RIDDLES[] = {
  { "아침엔 네 발, 점심엔 두 발, 저녁엔 세 발로 걷는 것은?",
    "사람|인간|human|person",
    "스핑크스가 낸 문제예요. 정답은 바로 당신!" },
  { "쓰면 쓸수록 키가 작아지는 것은?",
    "연필|pencil|크레파스|크레용",
    "필통 안에 있어요." },
  { "우리가 처음 만난 날은? (숫자 4자리, 예: 0315)",   // <- replace with a riddle only you two know
    "0315",
    "봄이었어. 벚꽃 피기 직전!" },
};
#endif
const int NUM_DEFAULT = sizeof(DEFAULT_RIDDLES) / sizeof(DEFAULT_RIDDLES[0]);

// Default letter shown on the phone once all riddles are solved and the door opens (\n = new line)
#if DEFAULT_LANG_EN
const char* DEFAULT_LETTER =
  "Congratulations! You solved every riddle.\n"
  "The treasure is inside the box. Open it!";
#else
const char* DEFAULT_LETTER =
  "축하해! 모든 문제를 풀었어.\n"
  "보물은 상자 안에 있어. 열어봐!";
#endif

// Admin page password. Log in once and change it on the admin page.
const char* DEFAULT_ADMIN_PW = "admin1234";

const int HINT_AFTER = 2;                  // show the hint on the phone after this many wrong answers
const unsigned long MSG_MS      = 1800;    // how long the correct/wrong screen is shown
const unsigned long OPEN_MSG_MS = 2600;    // how long the 'door is opening' screen is shown
const unsigned long PAGE_MS     = 3500;    // page-flip interval for long riddles
const unsigned long CLOSED_MS   = 3000;    // delay after 'closed' before returning to the first screen
// OLED refresh speed (SSD1306 'display clock' setting). Higher = faster refresh,
// which makes the dark rolling bars thinner when you film the screen with a phone.
// Factory default is 0x80. Try 0xF0 (fastest) ~ 0xA0. Set back to 0x80 if anything looks odd.
const uint8_t OLED_CLOCK = 0xF0;

// ===== Screen layout (pixels) =====
const int LX = 8,  LY = 10;   // lock icon top-left
const int TEXT_X = 44, TEXT_W = 78;   // riddle text start x, width
const int LH = 14;            // riddle line spacing
const int MAX_LINES = 16;

// ===== Hardware and state =====
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE, SCL_PIN, SDA_PIN);
Servo lockServo;
WebServer server(80);
DNSServer dns;
Preferences prefs;    // progress ("riddle2")
Preferences store;    // riddles, letter, admin password ("riddlecfg")

enum Mode { M_CONNECT, M_ADDRESS, M_QUESTION, M_CORRECT, M_WRONG, M_OPENING, M_EYES, M_SOLVED, M_CLOSED };
Mode mode = M_CONNECT;
unsigned long modeSince = 0;

int stage = 0;            // current riddle (0-based). numRiddles means all solved
int wrongCount = 0;
bool unlocked = false;
bool connected = false;   // whether the web page is actually open on the phone
bool servoOpened = false;

String lines[MAX_LINES];
int lineCount = 0;

// Current content (loaded from the board's storage, or the defaults above)
String rQ[MAX_RIDDLES], rA[MAX_RIDDLES], rH[MAX_RIDDLES];
int numRiddles = 1;
String letterText;
String adminPw;
int oledLang = 0;          // box screen language: 0 = auto (English if no riddle has Korean), 1 = Korean, 2 = English
bool oledEn = false;       // resolved: show English messages on the OLED

// Pick the OLED text for the current box language
const char* L(const char* ko, const char* en) { return oledEn ? en : ko; }

bool solved() { return stage >= numRiddles; }
void setMode(Mode m) { mode = m; modeSince = millis(); }
unsigned long inMode() { return millis() - modeSince; }

// ===== Servo =====
void moveServo(int angle) {
  lockServo.attach(SERVO_PIN, 500, 2400);
  lockServo.write(angle);
  delay(500);
  lockServo.detach();
}

// ===== Text wrapping (UTF-8, by pixel width) =====
int u8len(uint8_t c) { return c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4; }

int wrapText(const String& s, int maxW, String* out, int maxOut) {
  int n = 0, i = 0, L = s.length();
  String cur = "";
  while (i <= L && n < maxOut) {
    int j = s.indexOf(' ', i);
    if (j < 0) j = L;
    String word = s.substring(i, j);
    String cand = cur.length() ? cur + " " + word : word;
    if (u8g2.getUTF8Width(cand.c_str()) <= maxW) {
      cur = cand;
    } else {
      if (cur.length()) out[n++] = cur;
      cur = "";
      while (n < maxOut && u8g2.getUTF8Width(word.c_str()) > maxW) {   // a single word too long: break it per character
        int k = 0;
        String part = "";
        while (k < (int)word.length()) {
          int cl = u8len(word[k]);
          String t = part + word.substring(k, k + cl);
          if (u8g2.getUTF8Width(t.c_str()) > maxW) break;
          part = t; k += cl;
        }
        if (k == 0) { k = u8len(word[0]); part = word.substring(0, k); }
        out[n++] = part;
        word = word.substring(k);
      }
      cur = word;
    }
    i = j + 1;
  }
  if (cur.length() && n < maxOut) out[n++] = cur;
  return n;
}

void setLines(const String& text) {
  u8g2.setFont(u8g2_font_galmuri9_ks);
  lineCount = wrapText(text, TEXT_W, lines, MAX_LINES);
}

void prepareQuestion() {
  if (!solved()) setLines(rQ[stage]);
}

// ===== Drawing =====
void drawLock(int x, int y, bool open = false) {
  int sy = open ? y - 5 : y;                       // shackle lifts when open
  u8g2.drawDisc(x + 12, sy + 10, 10, U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT);
  u8g2.setDrawColor(0);
  u8g2.drawDisc(x + 12, sy + 10, 7, U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT);
  u8g2.setDrawColor(1);
  u8g2.drawBox(x + 2, sy + 10, 3, (y + 15) - (sy + 10));      // left leg
  if (!open) u8g2.drawBox(x + 20, y + 10, 3, 5);              // right leg
  else       u8g2.drawBox(x + 20, sy + 10, 3, 2);
  u8g2.drawRBox(x, y + 12, 24, 19, 2);                        // body
  u8g2.setDrawColor(0);                                       // keyhole
  u8g2.drawDisc(x + 12, y + 19, 2);
  u8g2.drawBox(x + 11, y + 19, 3, 6);
  u8g2.setDrawColor(1);
}

void drawLockGroup(int shown, bool open = false, int shake = 0, bool showCount = true) {
  // with no count text below, center the lock (31 px tall) vertically
  drawLock(LX + shake, showCount ? LY : (64 - 31) / 2, open);
  if (!showCount) return;
  u8g2.setFont(u8g2_font_galmuri9_ks);
  u8g2.setFontPosTop();
  String c = String(shown) + "/" + String(numRiddles);
  int w = u8g2.getUTF8Width(c.c_str());
  u8g2.drawUTF8(LX + 12 - w / 2, LY + 35, c.c_str());
}

void drawLinesPaged() {
  u8g2.setFont(u8g2_font_galmuri9_ks);
  u8g2.setFontPosTop();
  int perPage = 64 / LH;                                   // 4 lines
  int pages = (lineCount + perPage - 1) / perPage;
  int page = pages > 1 ? (inMode() / PAGE_MS) % pages : 0;
  int first = page * perPage;
  int n = min(perPage, lineCount - first);
  int y = (64 - n * LH) / 2;
  for (int k = 0; k < n; k++) u8g2.drawUTF8(TEXT_X, y + k * LH, lines[first + k].c_str());
  if (pages > 1) {                                         // page dots, bottom right
    for (int p = 0; p < pages; p++) {
      int dx = 124 - (pages - 1 - p) * 4;
      if (p == page) u8g2.drawBox(dx - 1, 61, 2, 2); else u8g2.drawPixel(dx, 62);
    }
  }
}

// ===== Connect screens: no lock, everything centered, highlighted (inverted) box =====
void drawWifiIcon(int x, int y) {                         // 9 x 7
  u8g2.drawCircle(x + 4, y + 7, 6, U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT);
  u8g2.drawCircle(x + 4, y + 7, 3, U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT);
  u8g2.drawPixel(x + 4, y + 6);
}

void drawCenter(const char* t, int y) {
  u8g2.drawUTF8((128 - u8g2.getUTF8Width(t)) / 2, y, t);
}

void drawGlobeIcon(int x, int y) {                        // 9 x 9
  u8g2.drawCircle(x + 4, y + 4, 4);
  u8g2.drawEllipse(x + 4, y + 4, 1, 4);
  u8g2.drawHLine(x, y + 4, 9);
}

// two centered lines + inverted box (icon + text) [+ small line below]
void drawCardScreen(const char* l1, const char* l2, const char* boxText, bool globe, const char* below) {
  u8g2.setFont(u8g2_font_galmuri9_ks);
  u8g2.setFontPosTop();
  bool hasBelow = below && below[0];
  // height: 2 lines (12+12) + gap 1 + box 13 (+ gap 3 + line below 9)
  int h = 12 + 12 + 1 + 13 + (hasBelow ? 12 : 0);
  int y = (64 - h) / 2 - 1;                               // compensate for the 1 px blank above glyphs
  drawCenter(l1, y);
  drawCenter(l2, y + 12);
  int by = y + 25;
  int bw = u8g2.getUTF8Width(boxText) + 28;
  int bx = (128 - bw) / 2;
  u8g2.drawRBox(bx, by, bw, 13, 3);
  u8g2.setDrawColor(0);
  if (globe) drawGlobeIcon(bx + 5, by + 2); else drawWifiIcon(bx + 5, by + 3);
  u8g2.drawUTF8(bx + 18, by + 2, boxText);
  u8g2.setDrawColor(1);
  if (hasBelow) drawCenter(below, by + 16);
}

// Step 1: ask to join the Wi-Fi
void drawConnectScreen() {
  String pw = strlen(AP_PASS) > 0 ? String(L("비번 ", "PW ")) + AP_PASS : String("");
  drawCardScreen(L("와이파이에 접속해", "Join the Wi-Fi"), L("잠금을 푸세요", "to unlock"), AP_SSID, false, pw.c_str());
}

// Step 2: phone joined the Wi-Fi -> show the address
void drawAddressScreen() {
  String ip = WiFi.softAPIP().toString();
  drawCardScreen(L("인터넷 주소창에", "Type this in"), L("입력해 주세요", "your browser"), ip.c_str(), true, "");
}

void drawBig2(const char* a, const char* b) {             // big text on the right, two lines
  u8g2.setFont(u8g2_font_galmuri14_msg);
  u8g2.setFontPosTop();
  int y = (64 - 36) / 2;
  u8g2.drawUTF8(TEXT_X, y, a);
  u8g2.drawUTF8(TEXT_X, y + 18, b);
}

void drawBig1(const char* a) {                           // big text on the right, one line (vertically centered)
  u8g2.setFont(u8g2_font_galmuri14_msg);
  u8g2.setFontPosTop();
  u8g2.drawUTF8(TEXT_X, (64 - 16) / 2, a);
}

void drawSparkle(int x, int y) {
  u8g2.drawHLine(x - 3, y, 7);
  u8g2.drawVLine(x, y - 3, 7);
}

void drawEyes() {
  static unsigned long nextBlink = 0, blinkStart = 0, nextLook = 0;
  static int lookX = 0, targetX = 0;
  unsigned long t = millis();
  if (t > nextBlink) { blinkStart = t; nextBlink = t + 1800 + random(2600); }
  if (t > nextLook)  { targetX = (int)random(-1, 2) * 9; nextLook = t + 1200 + random(2800); }
  if (lookX < targetX) lookX += 3; else if (lookX > targetX) lookX -= 3;
  if (abs(lookX - targetX) < 3) lookX = targetX;

  int h = 32;
  unsigned long bt = t - blinkStart;
  if (bt < 180) h = 32 - (int)(28 * sin(PI * bt / 180.0));   // close and reopen
  int cy = 28;
  for (int k = 0; k < 2; k++) {
    int x = (k == 0 ? 28 : 76) + lookX;
    int r = min(8, h / 2 - 1);
    if (r >= 1) u8g2.drawRBox(x, cy - h / 2, 24, h, r);
    else        u8g2.drawBox(x, cy - h / 2, 24, max(h, 2));
  }
}

void render() {
  u8g2.clearBuffer();
  switch (mode) {
    case M_CONNECT:
      drawConnectScreen();
      break;
    case M_ADDRESS:
      drawAddressScreen();
      break;
    case M_QUESTION:
      drawLockGroup(stage + 1);
      drawLinesPaged();
      break;
    case M_CORRECT: {
      drawLockGroup(stage);                                 // number solved
      if (oledEn) drawBig1("Correct!"); else drawBig2("정답", "입니다!");
      if ((inMode() / 250) % 2 == 0) { drawSparkle(TEXT_X + 66, 12); drawSparkle(TEXT_X + 74, 46); }
      break;
    }
    case M_WRONG: {
      int shake = inMode() < 600 ? ((inMode() / 60) % 2 ? 2 : -2) : 0;
      drawLockGroup(stage + 1, false, shake);
      drawBig2(L("오답", "Wrong"), L("입니다", "answer"));
      break;
    }
    case M_OPENING:
      drawLockGroup(numRiddles, servoOpened, 0, false);
      drawBig2(L("문이", "Door"), L("열립니다", "opening"));
      break;
    case M_EYES:
      drawEyes();
      break;
    case M_SOLVED:
      drawLockGroup(numRiddles, false, 0, true);
      drawLinesPaged();
      break;
    case M_CLOSED:
      drawLockGroup(0, false, 0, false);
      drawBig1(L("닫혔어요", "Closed"));
      break;
  }
  u8g2.sendBuffer();
}

void enterWaiting() {           // go to the riddle screen, or the 'all solved' screen
  if (solved()) {
    u8g2.setFont(u8g2_font_galmuri9_ks);
    lineCount = 0;
    lines[lineCount++] = L("다 풀었어요!", "All solved!");
    lines[lineCount++] = L("폰에서", "Tap");
    lines[lineCount++] = L("'문 열기'를", "'Open door'");
    lines[lineCount++] = L("눌러 주세요", "on the phone");
    setMode(M_SOLVED);
  } else {
    prepareQuestion();
    setMode(M_QUESTION);
  }
}

void updateMode() {
  switch (mode) {
    case M_CONNECT:                      // someone joined the Wi-Fi -> show the address
      if (connected) enterWaiting();
      else if (WiFi.softAPgetStationNum() > 0) setMode(M_ADDRESS);
      break;
    case M_ADDRESS:                      // page opened at that address -> riddle
      if (connected) enterWaiting();
      else if (WiFi.softAPgetStationNum() == 0) setMode(M_CONNECT);   // Wi-Fi dropped -> back to step 1
      break;
    case M_CORRECT:
    case M_WRONG:
      if (inMode() >= MSG_MS) enterWaiting();
      break;
    case M_OPENING:
      if (!servoOpened && inMode() >= 900) {
        render();
        moveServo(UNLOCK_ANGLE);
        servoOpened = true;
        unlocked = true;
      }
      if (inMode() >= OPEN_MSG_MS) setMode(M_EYES);
      break;
    case M_CLOSED:                       // after 3 s, back to the first screen
      if (inMode() >= CLOSED_MS) {
        connected = false;               // re-opening the page or answering brings back the riddle
        setMode(M_CONNECT);
      }
      break;
    default: break;
  }
}

// ===== Answer check =====
String normalize(String s) {
  s.trim();
  s.toLowerCase();
  s.replace(" ", "");
  return s;
}

bool checkAnswer(const char* answers, const String& rawInput) {
  String input = normalize(rawInput);
  if (input.length() == 0) return false;
  String all = answers;
  int start = 0;
  while (true) {
    int bar = all.indexOf('|', start);
    String one = (bar < 0) ? all.substring(start) : all.substring(start, bar);
    if (normalize(one) == input) return true;
    if (bar < 0) return false;
    start = bar + 1;
  }
}

// ===== Phone web page =====
const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html lang="ko"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="theme-color" content="#0B1020">
<title>Riddle Safe Box</title>
<style>
@font-face{font-family:'Px';src:url(data:font/woff2;base64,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) format('woff2');font-weight:400}
@font-face{font-family:'Px';src:url(data:font/woff2;base64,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) format('woff2');font-weight:700}
*{box-sizing:border-box}
html,body{margin:0;background:#0B1020;color:#E8F6FF}
body{font-family:-apple-system,'Apple SD Gothic Neo','Malgun Gothic',system-ui,sans-serif;-webkit-font-smoothing:antialiased}
.px{font-family:'Px',monospace;letter-spacing:1px}
.wrap{max-width:440px;margin:0 auto;min-height:100vh;min-height:100svh;display:flex;flex-direction:column;padding:28px 28px 38px}
.top{display:flex;justify-content:space-between;align-items:center}
.brand{font-size:12px;color:#9ED4F2}
#lang,#snd{font-family:'Px','Apple SD Gothic Neo',sans-serif;font-size:11px;background:#0B1020;color:#8C877D;border:none;padding:6px 10px;min-height:32px;margin:0 2px;box-shadow:0 -2px 0 0 #8C877D,0 2px 0 0 #8C877D,-2px 0 0 0 #8C877D,2px 0 0 0 #8C877D}
.head{display:flex;flex-direction:column;align-items:center;gap:22px;margin-top:60px}
.head svg{display:block}
#bars{display:flex;gap:6px}
#bars span{width:32px;height:4px;background:#1F2E4A}
#bars span.on{background:#9ED4F2}
#state{font-size:12px;color:#8C877D;text-align:center}
.box{display:none;flex-direction:column;flex-grow:1}
#q{margin:44px 0 0;font-size:25px;line-height:1.55;font-weight:500;text-align:center;letter-spacing:-.3px;word-break:keep-all}
#hint{margin:18px 0 0;font-size:13px;color:#9ED4F2;text-align:center;min-height:18px}
.ans{margin-top:auto;padding-top:40px;display:flex;flex-direction:column;gap:18px}
.ans label{font-size:11px;color:#8C877D}
#a{background:transparent;border:none;border-bottom:3px dotted #4A463E;color:#E8F6FF;font-size:20px;padding:10px 2px;outline:none;font-family:inherit;border-radius:0}
#a:focus{border-bottom-color:#9ED4F2}
#a::placeholder{color:#6E6A62}
.btn{height:52px;border:none;font-family:'Px','Apple SD Gothic Neo',sans-serif;font-size:16px;letter-spacing:1px;margin:0 4px}
.sky{background:#9ED4F2;color:#0B1020;font-weight:700;box-shadow:0 -4px 0 0 #9ED4F2,0 4px 0 0 #9ED4F2,-4px 0 0 0 #9ED4F2,4px 0 0 0 #9ED4F2}
.line{background:#0B1020;color:#E8F6FF;font-size:14px;box-shadow:0 -3px 0 0 #2E4A66,0 3px 0 0 #2E4A66,-3px 0 0 0 #2E4A66,3px 0 0 0 #2E4A66}
.btn:active{transform:translateY(2px)}
#fbBox{align-items:center;justify-content:center;gap:20px}
#fbText{font-size:28px;font-weight:500}
#fbSub{font-size:12px;color:#8C877D}
@keyframes pop{0%{transform:scale(.8);opacity:0}60%{transform:scale(1.06)}100%{transform:scale(1);opacity:1}}
.pop{animation:pop .3s steps(4)}
#final{margin-top:36px;border-top:3px dotted #2E4A66;border-bottom:3px dotted #2E4A66;padding:28px 4px;font-size:16px;line-height:1.9;color:#DCEEFA;white-space:pre-wrap;word-break:keep-all}
.bottom{margin-top:auto;padding-top:32px;display:flex;flex-direction:column}
#msg{min-height:20px;margin-top:14px;font-size:13px;text-align:center;color:#8C877D}
#msg.no{color:#F2A08A}
</style></head><body>
<div class="wrap">
<div class="top"><span class="brand px">RIDDLE SAFE BOX</span><div style="display:flex;gap:12px"><button id="snd" onclick="toggleSnd()" aria-label="sound"></button><button id="lang" onclick="toggleLang()"></button></div></div>

<div class="head">
  <svg id="lkC" width="48" height="52" viewBox="0 0 12 13" shape-rendering="crispEdges" aria-hidden="true"><g fill="#9ED4F2"><rect x="4" y="0" width="4" height="1"/><rect x="3" y="1" width="1" height="1"/><rect x="8" y="1" width="1" height="1"/><rect x="2" y="2" width="1" height="3"/><rect x="9" y="2" width="1" height="3"/><rect x="0" y="5" width="12" height="8"/></g><g fill="#0B1020"><rect x="3" y="7" width="2" height="2"/><rect x="7" y="7" width="2" height="2"/><rect x="5" y="10" width="2" height="1"/></g></svg>
  <svg id="lkO" width="48" height="52" viewBox="0 0 12 13" shape-rendering="crispEdges" aria-hidden="true" style="display:none"><g fill="#9ED4F2"><rect x="4" y="0" width="4" height="1"/><rect x="3" y="1" width="1" height="1"/><rect x="8" y="1" width="1" height="1"/><rect x="2" y="2" width="1" height="2"/><rect x="0" y="5" width="12" height="8"/></g><g fill="#0B1020"><rect x="3" y="8" width="2" height="1"/><rect x="7" y="7" width="2" height="2"/><rect x="5" y="10" width="2" height="1"/></g></svg>
  <div id="bars"></div>
  <div id="state" class="px">&nbsp;</div>
</div>

<div id="quizBox" class="box">
  <p id="q"></p>
  <p id="hint"></p>
  <div class="ans">
    <label for="a" class="px" data-t="answer"></label>
    <input id="a" type="text" autocomplete="off" autocapitalize="off">
    <button class="btn sky" onclick="answer()" data-t="check"></button>
  </div>
</div>

<div id="fbBox" class="box">
  <div id="fbRing">
    <svg id="fbOk" width="96" height="96" viewBox="0 0 12 12" shape-rendering="crispEdges" aria-hidden="true"><g fill="#9ED4F2"><rect x="3" y="0" width="6" height="1"/><rect x="1" y="1" width="2" height="1"/><rect x="9" y="1" width="2" height="1"/><rect x="1" y="2" width="1" height="1"/><rect x="10" y="2" width="1" height="1"/><rect x="0" y="3" width="1" height="6"/><rect x="11" y="3" width="1" height="6"/><rect x="1" y="9" width="1" height="1"/><rect x="10" y="9" width="1" height="1"/><rect x="1" y="10" width="2" height="1"/><rect x="9" y="10" width="2" height="1"/><rect x="3" y="11" width="6" height="1"/><rect x="3" y="6" width="1" height="1"/><rect x="4" y="7" width="1" height="1"/><rect x="5" y="6" width="1" height="1"/><rect x="6" y="5" width="1" height="1"/><rect x="7" y="4" width="1" height="1"/><rect x="8" y="3" width="1" height="1"/></g></svg>
    <svg id="fbNo" width="96" height="96" viewBox="0 0 12 12" shape-rendering="crispEdges" aria-hidden="true" style="display:none"><g fill="#F2A08A"><rect x="3" y="0" width="6" height="1"/><rect x="1" y="1" width="2" height="1"/><rect x="9" y="1" width="2" height="1"/><rect x="1" y="2" width="1" height="1"/><rect x="10" y="2" width="1" height="1"/><rect x="0" y="3" width="1" height="6"/><rect x="11" y="3" width="1" height="6"/><rect x="1" y="9" width="1" height="1"/><rect x="10" y="9" width="1" height="1"/><rect x="1" y="10" width="2" height="1"/><rect x="9" y="10" width="2" height="1"/><rect x="3" y="11" width="6" height="1"/><rect x="4" y="4" width="1" height="1"/><rect x="5" y="5" width="2" height="2"/><rect x="7" y="4" width="1" height="1"/><rect x="4" y="7" width="1" height="1"/><rect x="7" y="7" width="1" height="1"/></g></svg>
  </div>
  <div id="fbText"></div>
  <div id="fbSub" class="px"></div>
</div>

<div id="solvedBox" class="box">
  <div class="bottom"><button class="btn sky" onclick="post('/open')" data-t="openBtn"></button></div>
</div>

<div id="openBox" class="box">
  <div id="final"></div>
  <div class="bottom"><button class="btn line" onclick="post('/close')" data-t="closeBtn"></button></div>
</div>

<div id="msg"></div>
</div>

<script>
const T={
ko:{title:'수수께끼 비밀 금고',placeholder:'정답을 입력하세요',answer:'ANSWER_',check:'확인 ▶',openBtn:'문 열기',closeBtn:'문 닫기',
st_open:'UNLOCKED',st_opening:'OPENING...',st_solved:'ALL CLEAR',st_q:'QUESTION {n}/{t}',hint:'HINT · ',
fb_ok:'정답입니다',fb_no:'오답입니다',fb_next:'NEXT STAGE ▶',fb_open:'DOOR OPEN ▶',fb_hint:'CHECK THE HINT',fb_retry:'TRY AGAIN',
m_already_solved:'이미 다 풀었어요',m_busy:'잠깐만요, 화면을 확인해 주세요',m_correct_open:'정답입니다! 문이 열립니다',m_correct_next:'정답입니다! 다음 문제로',
m_wrong:'오답입니다. 다시 생각해 보세요',m_wrong_hint:'오답입니다. 힌트를 확인해 보세요',m_already_open:'이미 열려 있어요',m_not_solved:'문제를 먼저 다 풀어 주세요',
m_opening:'문이 열립니다',m_already_closed:'이미 닫혀 있어요',m_closed_reset:'문이 닫혔어요. 처음 문제부터 다시 시작해요',m_closed:'문이 닫혔어요'},
en:{title:'Riddle Safe Box',placeholder:'Type your answer',answer:'ANSWER_',check:'OK ▶',openBtn:'Open door',closeBtn:'Close door',
st_open:'UNLOCKED',st_opening:'OPENING...',st_solved:'ALL CLEAR',st_q:'QUESTION {n}/{t}',hint:'HINT · ',
fb_ok:'Correct!',fb_no:'Wrong answer',fb_next:'NEXT STAGE ▶',fb_open:'DOOR OPEN ▶',fb_hint:'CHECK THE HINT',fb_retry:'TRY AGAIN',
m_already_solved:'Already solved',m_busy:'One moment, check the box screen',m_correct_open:'Correct! The door is opening',m_correct_next:'Correct! Next riddle',
m_wrong:'Wrong answer. Think again',m_wrong_hint:'Wrong answer. Check the hint',m_already_open:'Already open',m_not_solved:'Solve all the riddles first',
m_opening:'The door is opening',m_already_closed:'Already closed',m_closed_reset:'Door closed. Starting again from the first riddle',m_closed:'Door closed'}};
let lang='ko'; try{ lang=localStorage.getItem('lang')||(navigator.language||'ko').slice(0,2); }catch(e){}
if(!T[lang]) lang='en';
const $=id=>document.getElementById(id);
const t=(k,v)=>{ let s=T[lang][k]||''; for(const x in (v||{})) s=s.replace('{'+x+'}',v[x]); return s; };
let lastStage=-1, lastS=null, lastMsg='', lastResult='';
let holdUntil=0;              // while a feedback screen is up, ignore status updates
const FEEDBACK_MS=1800;       // same as MSG_MS on the OLED
function applyLang(){
  document.documentElement.lang=lang; document.title=t('title');
  $('lang').textContent= lang==='ko'?'EN':'한국어';
  $('snd').textContent= muted?'♪ OFF':'♪ ON';
  $('a').placeholder=t('placeholder');
  document.querySelectorAll('[data-t]').forEach(e=>e.textContent=t(e.dataset.t));
  if(lastS && Date.now()>=holdUntil){ render(lastS,true); showMsg(); }
}
// ===== 8-bit sound effects (made in the browser, no sound files needed) =====
let AC=null, muted=false;
try{ muted=localStorage.getItem('mute')==='1'; }catch(e){}
function ac(){                       // phones only allow sound after a tap, so this is called from button taps
  if(!AC){ const C=window.AudioContext||window.webkitAudioContext; if(C) AC=new C(); }
  if(AC && AC.state==='suspended') AC.resume();
  return AC;
}
function tone(f,t0,d,type,vol){
  const a=ac(); if(!a) return;
  const o=a.createOscillator(), g=a.createGain(), t=a.currentTime+t0;
  o.type=type||'square'; o.frequency.setValueAtTime(f,t);
  g.gain.setValueAtTime(vol||0.07,t); g.gain.exponentialRampToValueAtTime(0.001,t+d);
  o.connect(g); g.connect(a.destination); o.start(t); o.stop(t+d+0.02);
}
function sfx(kind){
  if(muted) return;
  if(kind==='ok')   [523,659,784,1047].forEach((f,i)=>tone(f,i*0.08,0.12));                    // pling!
  if(kind==='no')   { tone(196,0,0.14); tone(147,0.15,0.3); }                                    // bu-buzz
  if(kind==='open') [523,659,784,1047,784,1047,1319].forEach((f,i)=>tone(f,i*0.11,i==6?0.6:0.13)); // fanfare
}
function toggleSnd(){ muted=!muted; try{localStorage.setItem('mute',muted?'1':'0');}catch(e){} $('snd').textContent= muted?'♪ OFF':'♪ ON'; if(!muted){ ac(); tone(880,0,0.08); } }
function toggleLang(){ lang= lang==='ko'?'en':'ko'; try{localStorage.setItem('lang',lang);}catch(e){} applyLang(); }
async function post(path,data){
  const r=await fetch(path,{method:'POST',body:new URLSearchParams(data||{})});
  const s=await r.json();
  if(path==='/answer' && (s.result==='correct'||s.result==='wrong')) feedback(s);
  else render(s);
}
// Big 'correct / wrong' screen, then the next (or same) riddle
function feedback(s){
  const ok=s.result==='correct';
  sfx(ok ? (s.solved?'open':'ok') : 'no');
  holdUntil=Date.now()+FEEDBACK_MS;
  ['quizBox','solvedBox','openBox'].forEach(id=>show(id,false));
  lastMsg=''; showMsg();
  $('fbOk').style.display= ok?'':'none';
  $('fbNo').style.display= ok?'none':'';
  $('fbText').textContent= ok?t('fb_ok'):t('fb_no');
  $('fbSub').textContent= ok ? (s.solved?t('fb_open'):t('fb_next')) : (s.hint?t('fb_hint'):t('fb_retry'));
  const box=$('fbBox');
  box.classList.remove('pop'); void box.offsetWidth; box.classList.add('pop');
  show('fbBox',true);
  bars(s);
  setTimeout(()=>{ holdUntil=0; show('fbBox',false); refresh(); setTimeout(()=>{const a=$('a'); if(a.offsetParent) a.focus();},50); },FEEDBACK_MS);
}
async function refresh(){ try{ const r=await fetch('/status'); render(await r.json(),true); }catch(e){} }
function show(id,on){ $(id).style.display=on?'flex':'none'; }
// progress bars: one per riddle, gold when solved
function bars(s){ let h=''; for(let i=0;i<s.total;i++) h+='<span'+(i<s.stage?' class="on"':'')+'></span>'; $('bars').innerHTML=h; }
function showMsg(){ const m=$('msg'); m.textContent= lastMsg?t('m_'+lastMsg):''; m.className= lastResult==='wrong'?'no':''; }
function render(s,quiet){
  if(Date.now()<holdUntil) return;
  lastS=s;
  bars(s);
  const st=$('state'), op=s.open||s.opening;
  $('lkC').style.display= op?'none':''; $('lkO').style.display= op?'':'none';
  if(s.open){ st.textContent=t('st_open'); $('final').textContent=s.final; }
  else if(s.opening){ st.textContent=t('st_opening'); }
  else if(s.solved){ st.textContent=t('st_solved'); }
  else { st.textContent=t('st_q',{n:s.stage+1,t:s.total}); $('q').textContent=s.question; }
  $('hint').textContent = s.hint ? t('hint')+s.hint : '';
  show('quizBox', !s.solved && !s.open);
  show('solvedBox', s.solved && !s.open && !s.opening);
  show('openBox', s.open);
  if(s.stage!==lastStage){ $('a').value=''; lastStage=s.stage; }
  if(!quiet){ lastMsg=s.msg||''; lastResult=s.result||''; showMsg(); }
}
function answer(){ ac(); const a=$('a'); if(!a.value.trim()) return; post('/answer',{a:a.value}); a.value=''; a.blur(); }
$('a').addEventListener('keydown',e=>{ if(e.key==='Enter') answer(); });
// Report 'connected' only when the page is actually visible (ignore the phone's background checks)
function hello(){ if(document.visibilityState==='visible') fetch('/hello',{method:'POST'}).catch(()=>{}); }
hello(); document.addEventListener('visibilitychange',hello);
applyLang();
refresh(); setInterval(refresh,2000);
</script></body></html>
)rawliteral";

String jsonEscape(const String& s) {
  String o;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"')       o += "\\\"";
    else if (c == '\\') o += "\\\\";
    else if (c == '\n') o += "\\n";
    else if (c == '\r') continue;
    else if ((uint8_t)c < 0x20) o += ' ';
    else o += c;
  }
  return o;
}

// msg is a short code (e.g. "wrong"); the web page translates it into Korean or English
void sendStatus(const char* msg = "", const char* result = "") {
  String j = "{\"stage\":"; j += stage;
  j += ",\"total\":";       j += numRiddles;
  j += ",\"solved\":";      j += solved() ? "true" : "false";
  j += ",\"open\":";        j += unlocked ? "true" : "false";
  j += ",\"opening\":";     j += (mode == M_OPENING && !unlocked) ? "true" : "false";
  if (!solved()) {
    j += ",\"question\":\""; j += jsonEscape(rQ[stage]); j += "\"";
    if (wrongCount >= HINT_AFTER) { j += ",\"hint\":\""; j += jsonEscape(rH[stage]); j += "\""; }
  }
  if (unlocked) { j += ",\"final\":\""; j += jsonEscape(letterText); j += "\""; }
  j += ",\"result\":\"";    j += result; j += "\"";
  j += ",\"msg\":\"";       j += msg; j += "\"}";
  server.send(200, "application/json; charset=utf-8", j);
}

bool busy() { return mode == M_CORRECT || mode == M_WRONG || mode == M_OPENING || mode == M_CLOSED; }

void handleRoot() {           // just send the page; the page itself reports 'connected' via /hello
  server.send_P(200, "text/html; charset=utf-8", PAGE);
}

void handleAnswer() {
  connected = true;
  if (unlocked || solved()) { sendStatus("already_solved"); return; }
  if (busy())               { sendStatus("busy"); return; }

  if (checkAnswer(rA[stage].c_str(), server.arg("a"))) {
    stage++;
    wrongCount = 0;
    prefs.putInt("stage", stage);           // keep progress across power loss
    if (solved()) {
      servoOpened = false;
      setMode(M_OPENING);
      sendStatus("correct_open", "correct");
    } else {
      setMode(M_CORRECT);
      sendStatus("correct_next", "correct");
    }
  } else {
    wrongCount++;
    if (WRONG_GOES_BACK && stage > 0) { stage--; wrongCount = 0; prefs.putInt("stage", stage); }
    setMode(M_WRONG);
    sendStatus(wrongCount >= HINT_AFTER ? "wrong_hint" : "wrong", "wrong");
  }
}

void handleOpen() {
  if (unlocked)  { sendStatus("already_open"); return; }
  if (!solved()) { sendStatus("not_solved"); return; }
  if (mode != M_OPENING) { servoOpened = false; setMode(M_OPENING); }
  sendStatus("opening");
}

void closeDoor() {
  moveServo(LOCK_ANGLE);
  unlocked = false;
  if (RESET_ON_CLOSE) {
    stage = 0;
    wrongCount = 0;
    prefs.putInt("stage", stage);
  }
  setMode(M_CLOSED);
}

void handleClose() {
  if (!unlocked) { sendStatus("already_closed"); return; }
  closeDoor();
  sendStatus(RESET_ON_CLOSE ? "closed_reset" : "closed");
}

// ===== Stored content (riddles, letter, admin password) =====
const int MAX_TEXT_BYTES   = 400;    // per question / answers / hint
const int MAX_LETTER_BYTES = 3800;   // the board stores up to ~4000 bytes per text

// Does the text contain Hangul (syllables or jamo)?
bool hasHangul(const String& s) {
  for (unsigned int i = 0; i + 2 < s.length(); i++) {
    uint8_t c = s[i];
    if ((c >> 4) == 14) {                                   // 3-byte UTF-8
      uint32_t cp = ((c & 0x0F) << 12) | (((uint8_t)s[i + 1] & 0x3F) << 6) | ((uint8_t)s[i + 2] & 0x3F);
      if ((cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0x3131 && cp <= 0x318E)) return true;
      i += 2;
    }
  }
  return false;
}

void resolveOledLang() {
  if (oledLang == 1)      oledEn = false;
  else if (oledLang == 2) oledEn = true;
  else {                                                    // auto: follow the riddles
    oledEn = true;
    for (int i = 0; i < numRiddles; i++) if (hasHangul(rQ[i])) { oledEn = false; break; }
  }
}

String keyOf(const char* base, int i) { String k = base; k += i; return k; }

void loadContent() {
  bool saved = store.isKey("n");
  numRiddles = saved ? store.getInt("n", NUM_DEFAULT) : NUM_DEFAULT;
  if (numRiddles < 1) numRiddles = 1;
  if (numRiddles > MAX_RIDDLES) numRiddles = MAX_RIDDLES;
  for (int i = 0; i < MAX_RIDDLES; i++) {
    if (saved) {
      rQ[i] = store.getString(keyOf("q", i).c_str(), "");
      rA[i] = store.getString(keyOf("a", i).c_str(), "");
      rH[i] = store.getString(keyOf("h", i).c_str(), "");
    } else if (i < NUM_DEFAULT) {
      rQ[i] = DEFAULT_RIDDLES[i].question;
      rA[i] = DEFAULT_RIDDLES[i].answers;
      rH[i] = DEFAULT_RIDDLES[i].hint;
    } else {
      rQ[i] = ""; rA[i] = ""; rH[i] = "";
    }
  }
  letterText = saved ? store.getString("letter", DEFAULT_LETTER) : String(DEFAULT_LETTER);
  adminPw = store.getString("pw", DEFAULT_ADMIN_PW);
  oledLang = store.getInt("olang", 0);
  resolveOledLang();
}

// One answer per line (or separated by |) -> "a|b|c", empty lines removed
String cleanAnswers(const String& raw) {
  String out, cur;
  for (unsigned int i = 0; i <= raw.length(); i++) {
    char c = i < raw.length() ? raw[i] : '\n';
    if (c == '\n' || c == '|') {
      cur.trim();
      if (cur.length()) { if (out.length()) out += '|'; out += cur; }
      cur = "";
    } else if (c != '\r') {
      cur += c;
    }
  }
  return out;
}

// Characters in the riddles that the OLED font cannot draw (they show as blanks on the box)
String missingGlyphs() {
  u8g2.setFont(u8g2_font_galmuri9_ks);
  String miss;
  for (int r = 0; r < numRiddles; r++) {
    const String& s = rQ[r];
    unsigned int i = 0;
    while (i < s.length()) {
      uint8_t c = s[i];
      int n = u8len(c);
      uint32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
      for (int k = 1; k < n && i + k < s.length(); k++) cp = (cp << 6) | ((uint8_t)s[i + k] & 0x3F);
      String ch = s.substring(i, i + n);
      if (cp != ' ' && (cp > 0xFFFF || !u8g2_IsGlyph(u8g2.getU8g2(), (uint16_t)cp)) && miss.indexOf(ch) < 0) miss += ch;
      i += n;
    }
  }
  return miss;
}

// ===== Admin API =====
int pwFails = 0;
unsigned long lockUntil = 0;

void sendAdminError(const char* code, long wait = 0, int idx = -1) {
  String j = "{\"ok\":false,\"err\":\""; j += code; j += "\"";
  j += ",\"wait\":"; j += (int)wait;
  j += ",\"idx\":";  j += idx; j += "}";
  server.send(200, "application/json; charset=utf-8", j);
}

// 5 wrong passwords in a row -> locked for 30 seconds
bool adminOk() {
  if (lockUntil && millis() < lockUntil) { sendAdminError("locked", (lockUntil - millis()) / 1000 + 1); return false; }
  lockUntil = 0;
  if (server.arg("pw") == adminPw) { pwFails = 0; return true; }
  if (++pwFails >= 5) { pwFails = 0; lockUntil = millis() + 30000; sendAdminError("locked", 30); return false; }
  sendAdminError("pw");
  return false;
}

void sendAdmin(const char* done = "", const String& missing = "") {
  String j = "{\"ok\":true,\"done\":\""; j += done; j += "\"";
  j += ",\"isDefault\":"; j += (adminPw == String(DEFAULT_ADMIN_PW)) ? "true" : "false";
  j += ",\"max\":";       j += MAX_RIDDLES;
  j += ",\"olang\":";     j += oledLang;
  j += ",\"oledEn\":";    j += oledEn ? "true" : "false";
  j += ",\"stage\":";     j += stage;
  j += ",\"open\":";      j += unlocked ? "true" : "false";
  j += ",\"missing\":\""; j += jsonEscape(missing); j += "\"";
  j += ",\"riddles\":[";
  for (int i = 0; i < numRiddles; i++) {
    if (i) j += ",";
    j += "{\"q\":\""; j += jsonEscape(rQ[i]);
    j += "\",\"a\":\""; j += jsonEscape(rA[i]);
    j += "\",\"h\":\""; j += jsonEscape(rH[i]); j += "\"}";
  }
  j += "],\"letter\":\""; j += jsonEscape(letterText); j += "\"}";
  server.send(200, "application/json; charset=utf-8", j);
}

// Refresh the OLED if it is showing a riddle (after content or progress changed)
void refreshRiddleScreen() {
  if (!unlocked && (mode == M_QUESTION || mode == M_SOLVED || mode == M_CORRECT || mode == M_WRONG)) enterWaiting();
}

void resetProgress() {
  stage = 0;
  wrongCount = 0;
  prefs.putInt("stage", 0);
  refreshRiddleScreen();
}

void handleAdminLogin() {
  if (!adminOk()) return;
  sendAdmin();
}

void handleAdminSave() {
  if (!adminOk()) return;
  int n = server.arg("n").toInt();
  if (n < 1 || n > MAX_RIDDLES) { sendAdminError("n"); return; }
  String q[MAX_RIDDLES], a[MAX_RIDDLES], h[MAX_RIDDLES];
  for (int i = 0; i < n; i++) {
    q[i] = server.arg(keyOf("q", i).c_str());
    q[i].replace("\r", ""); q[i].replace("\n", " "); q[i].trim();
    a[i] = cleanAnswers(server.arg(keyOf("a", i).c_str()));
    h[i] = server.arg(keyOf("h", i).c_str());
    h[i].replace("\r", ""); h[i].replace("\n", " "); h[i].trim();
    if (q[i].length() == 0) { sendAdminError("noQuestion", 0, i); return; }
    if (a[i].length() == 0) { sendAdminError("noAnswer", 0, i); return; }
    if ((int)q[i].length() > MAX_TEXT_BYTES || (int)a[i].length() > MAX_TEXT_BYTES || (int)h[i].length() > MAX_TEXT_BYTES) {
      sendAdminError("tooLong", 0, i); return;
    }
  }
  String letter = server.arg("letter");
  letter.replace("\r", "");
  int ol = server.arg("olang").toInt();
  if (ol < 0 || ol > 2) ol = 0;
  if ((int)letter.length() > MAX_LETTER_BYTES) { sendAdminError("letterTooLong"); return; }

  store.putInt("n", n);
  for (int i = 0; i < n; i++) {
    store.putString(keyOf("q", i).c_str(), q[i]);
    store.putString(keyOf("a", i).c_str(), a[i]);
    store.putString(keyOf("h", i).c_str(), h[i]);
    rQ[i] = q[i]; rA[i] = a[i]; rH[i] = h[i];
  }
  store.putString("letter", letter);
  store.putInt("olang", ol);
  numRiddles = n;
  letterText = letter;
  oledLang = ol;
  resolveOledLang();
  resetProgress();                 // new riddles -> start again from riddle 1
  sendAdmin("saved", missingGlyphs());
}

void handleAdminPassword() {
  if (!adminOk()) return;
  String np = server.arg("newpw");
  np.trim();
  if (np.length() < 4 || np.length() > 32) { sendAdminError("pwLength"); return; }
  store.putString("pw", np);
  adminPw = np;
  sendAdmin("pwChanged");
}

void handleAdminOpen() {           // emergency open, no riddles needed
  if (!adminOk()) return;
  if (!unlocked && mode != M_OPENING) { servoOpened = false; setMode(M_OPENING); }
  sendAdmin("opened");
}

void handleAdminClose() {
  if (!adminOk()) return;
  if (unlocked) closeDoor();
  sendAdmin("closed");
}

void handleAdminReset() {
  if (!adminOk()) return;
  resetProgress();
  sendAdmin("reset");
}

// ===== Admin web page =====
const char ADMIN_PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html lang="ko"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Admin</title>
<style>
@font-face{font-family:'Px';src:url(data:font/woff2;base64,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) format('woff2');font-weight:400}
@font-face{font-family:'Px';src:url(data:font/woff2;base64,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) format('woff2');font-weight:700}
*{box-sizing:border-box}
body{font-family:-apple-system,'Apple SD Gothic Neo','Malgun Gothic',system-ui,sans-serif;background:#0B1020;color:#E8F6FF;margin:0;padding:24px 18px 100px;-webkit-font-smoothing:antialiased}
.wrap{max-width:520px;margin:0 auto}
h1{font-family:'Px',sans-serif;font-size:13px;letter-spacing:2px;font-weight:400;color:#9ED4F2;margin:6px 0 20px}
.card{background:#121A30;border:1px solid #1F2E4A;border-radius:6px;padding:18px 16px;margin:14px 0}
.card h2{font-size:12px;letter-spacing:1px;font-weight:700;margin:0 0 12px;color:#9ED4F2}
label{display:block;font-size:12px;color:#8C877D;margin:14px 0 6px;letter-spacing:.5px}
input,textarea,select{width:100%;font-size:16px;padding:11px 12px;border-radius:4px;border:1px solid #2E4A66;background:#0B1020;color:#E8F6FF;font-family:inherit;outline:none}
input:focus,textarea:focus,select:focus{border-color:#9ED4F2}
textarea{resize:vertical;line-height:1.6}
button{font-size:14px;padding:11px 16px;border:1px solid #2E4A66;border-radius:4px;color:#E8F6FF;background:transparent;margin:4px 4px 4px 0;font-family:inherit;letter-spacing:.5px}
button:active{opacity:.8}
.go{background:#9ED4F2;border-color:#9ED4F2;color:#0B1020;font-weight:600}.red{border-color:#F2A08A;color:#F2A08A}.amber{border-color:#9ED4F2;color:#9ED4F2}
.row{display:flex;align-items:center;gap:10px;flex-wrap:wrap}
.cnt{font-size:20px;font-weight:300;min-width:28px;text-align:center}
.small{font-size:12px;color:#8C877D;margin-top:8px}
.warn{border:1px solid #6B5528;background:#1C1810;color:#E4C98F;border-radius:4px;padding:11px 13px;margin:10px 0;font-size:13px;line-height:1.5}
.msg{min-height:20px;font-size:13px;margin:10px 0;line-height:1.5}
.ok{color:#9ED4F2}.no{color:#F2A08A}
#lang{position:fixed;top:16px;right:16px;margin:0;padding:6px 10px;font-size:11px;font-family:'Px',sans-serif;border:none;border-radius:0;color:#8C877D;background:#0B1020;box-shadow:0 -2px 0 0 #8C877D,0 2px 0 0 #8C877D,-2px 0 0 0 #8C877D,2px 0 0 0 #8C877D}
#saveBar{position:fixed;left:0;right:0;bottom:0;background:rgba(11,16,32,.96);border-top:1px solid #1F2E4A;padding:12px 18px;text-align:center;display:none}
#saveBar button{width:100%;max-width:520px;margin:0;font-size:15px;padding:14px;letter-spacing:1px}
.hide{display:none}
</style></head><body>
<button id="lang" onclick="toggleLang()"></button>
<div class="wrap">
<h1 data-t="title"></h1>

<div id="loginBox" class="card">
  <h2 data-t="login"></h2>
  <input id="pw" type="password" autocomplete="current-password">
  <button class="go" onclick="login()" data-t="loginBtn"></button>
  <div id="loginMsg" class="msg no"></div>
</div>

<div id="main" class="hide">
  <div id="defWarn" class="warn hide" data-t="defaultPw"></div>

  <div class="card">
    <h2 data-t="status"></h2>
    <div id="statusText"></div>
    <div class="row" style="margin-top:8px">
      <button class="amber" onclick="act('open','confirmOpen')" data-t="openBtn"></button>
      <button onclick="act('close')" data-t="closeBtn"></button>
      <button onclick="act('reset','confirmReset')" data-t="resetBtn"></button>
    </div>
    <div id="actMsg" class="msg"></div>
  </div>

  <div class="card">
    <h2 data-t="riddles"></h2>
    <div class="row">
      <span data-t="count"></span>
      <button onclick="setCount(-1)">−</button><span id="cnt" class="cnt"></span><button onclick="setCount(1)">+</button>
    </div>
    <label data-t="oledLang"></label>
    <select id="olang" onchange="dirty=true">
      <option value="0" data-t="olAuto"></option><option value="1">한국어</option><option value="2">English</option>
    </select>
    <div id="olNow" class="small"></div>
    <div class="small" data-t="saveNote"></div>
  </div>
  <div id="riddleList"></div>

  <div class="card">
    <h2 data-t="letter"></h2>
    <textarea id="letter" rows="9"></textarea>
    <div id="letterCount" class="small"></div>
  </div>

  <div class="card">
    <h2 data-t="pwTitle"></h2>
    <label data-t="newPw"></label><input id="np1" type="password" autocomplete="new-password">
    <label data-t="newPw2"></label><input id="np2" type="password" autocomplete="new-password">
    <button onclick="changePw()" data-t="pwBtn"></button>
    <div id="pwMsg" class="msg"></div>
  </div>
  <div id="saveMsg" class="msg"></div>
</div>
</div>
<div id="saveBar"><button class="go" onclick="save()" data-t="saveBtn"></button></div>

<script>
const T={
ko:{title:'RIDDLE SAFE BOX · 관리',login:'관리자 비밀번호',loginBtn:'로그인',status:'상태',openBtn:'비상 열기',closeBtn:'문 닫기',resetBtn:'진행 초기화',
riddles:'문제',count:'문제 개수',saveNote:'저장하면 1번 문제부터 다시 시작해요.',q:'문제',question:'문제 내용',answers:'정답 (한 줄에 하나씩, 여러 개 가능)',hint:'힌트 (틀리면 보여줘요, 비워도 돼요)',
letter:'편지 (문이 열리면 폰에 나와요)',pwTitle:'비밀번호 바꾸기',newPw:'새 비밀번호 (4~32자)',newPw2:'새 비밀번호 한 번 더',pwBtn:'비밀번호 바꾸기',saveBtn:'저장하기',
oledLang:'금고 화면 언어',olAuto:'자동 (문제에 한글이 없으면 영어)',olNowKo:'지금 금고 화면: 한국어',olNowEn:'지금 금고 화면: English',
defaultPw:'⚠️ 기본 비밀번호를 쓰고 있어요. 아래에서 꼭 바꿔 주세요. (푸는 사람이 이 페이지에 들어올 수 있어요)',
progress:'진행: {s} / {t}',doorOpen:'문: 열림',doorLocked:'문: 잠김',
err_pw:'비밀번호가 틀렸어요',err_locked:'너무 많이 틀렸어요. {w}초 뒤에 다시 해 주세요',err_n:'문제 개수가 이상해요',
err_noQuestion:'{i}번 문제 내용을 입력해 주세요',err_noAnswer:'{i}번 문제의 정답을 입력해 주세요',err_tooLong:'{i}번 문제의 글이 너무 길어요',
err_letterTooLong:'편지가 너무 길어요',err_pwLength:'비밀번호는 4~32자로 해 주세요',err_net:'금고와 연결이 안 돼요. 와이파이를 확인해 주세요',
pwMismatch:'두 비밀번호가 달라요',done_saved:'저장했어요! 1번 문제부터 다시 시작해요',done_pwChanged:'비밀번호를 바꿨어요',
done_opened:'문을 열었어요',done_closed:'문을 닫았어요',done_reset:'1번 문제부터 다시 시작해요',
missing:'⚠️ 금고 화면에는 이 글자가 빈칸으로 보여요 (폰에서는 정상): ',
confirmOpen:'문제를 풀지 않고 문을 열까요?',confirmReset:'진행 상황을 1번 문제로 되돌릴까요?',
bytes:'{b} / {m} 바이트 (한글 한 글자 = 3바이트)',unsaved:'저장하지 않은 변경이 있어요'},
en:{title:'RIDDLE SAFE BOX · ADMIN',login:'Admin password',loginBtn:'Log in',status:'Status',openBtn:'Emergency open',closeBtn:'Close door',resetBtn:'Reset progress',
riddles:'Riddles',count:'Number of riddles',saveNote:'Saving restarts from riddle 1.',q:'Riddle',question:'Question',answers:'Answers (one per line, several allowed)',hint:'Hint (shown after wrong answers, optional)',
letter:'Letter (shown on the phone when the door opens)',pwTitle:'Change password',newPw:'New password (4–32 characters)',newPw2:'New password again',pwBtn:'Change password',saveBtn:'Save',
oledLang:'Box screen language',olAuto:'Auto (English if the riddles have no Korean)',olNowKo:'Box screen now: Korean',olNowEn:'Box screen now: English',
defaultPw:'⚠️ You are using the default password. Please change it below (the solver could open this page).',
progress:'Progress: {s} / {t}',doorOpen:'Door: open',doorLocked:'Door: locked',
err_pw:'Wrong password',err_locked:'Too many tries. Try again in {w} s',err_n:'Invalid number of riddles',
err_noQuestion:'Please enter the question for riddle {i}',err_noAnswer:'Please enter an answer for riddle {i}',err_tooLong:'Riddle {i} is too long',
err_letterTooLong:'The letter is too long',err_pwLength:'Password must be 4–32 characters',err_net:'Cannot reach the box. Check the Wi-Fi',
pwMismatch:'The two passwords do not match',done_saved:'Saved! Starting again from riddle 1',done_pwChanged:'Password changed',
done_opened:'Door opened',done_closed:'Door closed',done_reset:'Restarted from riddle 1',
missing:'⚠️ These characters show as blanks on the box screen (fine on the phone): ',
confirmOpen:'Open the door without solving the riddles?',confirmReset:'Reset progress to riddle 1?',
bytes:'{b} / {m} bytes (one Korean character = 3 bytes)',unsaved:'You have unsaved changes'}};
const MAX_LETTER=3800;
let lang='ko'; try{ lang=localStorage.getItem('lang')||(navigator.language||'ko').slice(0,2); }catch(e){}
if(!T[lang]) lang='en';
let PW='', R=[], MAX=5, st=null, dirty=false;
const $=id=>document.getElementById(id);
const t=(k,v)=>{ let s=T[lang][k]||k; for(const x in (v||{})) s=s.replace('{'+x+'}',v[x]); return s; };
function applyLang(){
  document.documentElement.lang=lang;
  $('lang').textContent= lang==='ko'?'EN':'한국어';
  document.querySelectorAll('[data-t]').forEach(e=>e.textContent=t(e.dataset.t));
  if(st){ showStatus(); drawRiddles(); countLetter(); }
}
function toggleLang(){ lang= lang==='ko'?'en':'ko'; try{localStorage.setItem('lang',lang);}catch(e){} applyLang(); }
async function api(path,data){
  const body=new URLSearchParams(Object.assign({pw:PW},data||{}));
  try{ const r=await fetch('/admin/'+path,{method:'POST',body}); return await r.json(); }
  catch(e){ return {ok:false,err:'net'}; }
}
function errText(j){ return t('err_'+j.err,{w:j.wait,i:(j.idx|0)+1}); }
function setMsg(id,text,ok){ const m=$(id); m.textContent=text; m.className='msg '+(ok?'ok':'no'); }
async function login(){
  PW=$('pw').value; const j=await api('login');
  if(!j.ok){ setMsg('loginMsg',errText(j),false); return; }
  load(j); $('loginBox').classList.add('hide'); $('main').classList.remove('hide'); $('saveBar').style.display='block';
}
function load(j){
  st=j; MAX=j.max;
  R=j.riddles.map(r=>({q:r.q,a:r.a.split('|').join('\n'),h:r.h}));
  $('letter').value=j.letter; $('olang').value=String(j.olang); dirty=false;
  showStatus(); drawRiddles(); countLetter();
}
function showStatus(){
  $('defWarn').classList.toggle('hide',!st.isDefault);
  $('olNow').textContent=t(st.oledEn?'olNowEn':'olNowKo');
  $('statusText').textContent=t('progress',{s:Math.min(st.stage,R.length),t:R.length})+' · '+(st.open?t('doorOpen'):t('doorLocked'));
}
function esc(s){ return s.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/"/g,'&quot;'); }
function drawRiddles(){
  $('cnt').textContent=R.length;
  $('riddleList').innerHTML=R.map((r,i)=>
    '<div class="card"><h2>'+t('q')+' '+(i+1)+'</h2>'+
    '<label>'+t('question')+'</label><textarea rows="2" data-i="'+i+'" data-k="q">'+esc(r.q)+'</textarea>'+
    '<label>'+t('answers')+'</label><textarea rows="3" data-i="'+i+'" data-k="a">'+esc(r.a)+'</textarea>'+
    '<label>'+t('hint')+'</label><input data-i="'+i+'" data-k="h" value="'+esc(r.h)+'"></div>').join('');
  document.querySelectorAll('#riddleList [data-k]').forEach(e=>e.addEventListener('input',()=>{ R[e.dataset.i][e.dataset.k]=e.value; dirty=true; }));
}
function setCount(d){
  const n=R.length+d; if(n<1||n>MAX) return;
  if(d>0) R.push({q:'',a:'',h:''}); else R.pop();
  dirty=true; drawRiddles();
}
function countLetter(){
  const b=new TextEncoder().encode($('letter').value).length;
  const c=$('letterCount'); c.textContent=t('bytes',{b:b,m:MAX_LETTER}); c.style.color= b>MAX_LETTER?'#ff6b6b':'';
}
$('letter').addEventListener('input',()=>{ dirty=true; countLetter(); });
async function save(){
  const d={n:R.length,letter:$('letter').value,olang:$('olang').value};
  R.forEach((r,i)=>{ d['q'+i]=r.q; d['a'+i]=r.a; d['h'+i]=r.h; });
  const j=await api('save',d);
  if(!j.ok){ setMsg('saveMsg',errText(j),false); $('saveMsg').scrollIntoView({block:'center'}); return; }
  load(j);
  setMsg('saveMsg',t('done_saved')+(j.missing?'\n'+t('missing')+j.missing:''),true);
  $('saveMsg').style.whiteSpace='pre-wrap'; $('saveMsg').scrollIntoView({block:'center'});
}
async function act(what,ask){
  if(ask && !confirm(t(ask))) return;
  const j=await api(what);
  if(!j.ok){ setMsg('actMsg',errText(j),false); return; }
  st.stage=j.stage; st.open=j.open; showStatus(); setMsg('actMsg',t('done_'+j.done),true);
}
async function changePw(){
  const a=$('np1').value, b=$('np2').value;
  if(a!==b){ setMsg('pwMsg',t('pwMismatch'),false); return; }
  const j=await api('password',{newpw:a});
  if(!j.ok){ setMsg('pwMsg',errText(j),false); return; }
  PW=a.trim(); st.isDefault=j.isDefault; showStatus(); $('np1').value=$('np2').value='';
  setMsg('pwMsg',t('done_pwChanged'),true);
}
$('pw').addEventListener('keydown',e=>{ if(e.key==='Enter') login(); });
window.addEventListener('beforeunload',e=>{ if(dirty){ e.preventDefault(); e.returnValue=''; } });
applyLang();
setInterval(async()=>{ if(!PW) return; const j=await api('login'); if(j.ok){ st.stage=j.stage; st.open=j.open; st.isDefault=j.isDefault; showStatus(); } },5000);
</script></body></html>
)rawliteral";

void handleNotFound() {         // any other URL redirects to the main page
  server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
  server.send(302, "text/plain", "");
}

void setup() {
  Serial.begin(115200);

  store.begin("riddlecfg", false);
  loadContent();

  prefs.begin("riddle2", false);                     // new name so old data from the previous sketch ("riddle") is ignored
  stage = prefs.getInt("stage", 0);
  // If it was switched off while solved, or the number of riddles changed, start over
  // (the door always locks at power-on, so there is no reason to start at 'all solved')
  if (stage < 0 || stage >= numRiddles) { stage = 0; prefs.putInt("stage", 0); }

  u8g2.begin();
  u8g2.sendF("ca", 0xD5, OLED_CLOCK);              // display clock / frame rate (see OLED_CLOCK)
  u8g2.enableUTF8Print();

  if (strlen(AP_PASS) > 0) WiFi.softAP(AP_SSID, AP_PASS);
  else                     WiFi.softAP(AP_SSID);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  dns.start(53, "*", WiFi.softAPIP());
  Serial.print("Open: "); Serial.println(WiFi.softAPIP());

  server.on("/",       HTTP_GET,  handleRoot);
  server.on("/hello",  HTTP_POST, []() { connected = true; server.send(200, "text/plain", "ok"); });
  // Answer the phone's 'is there internet?' checks with 'yes' so the page does not pop up on its own
  // -> the person has to type the IP in the address bar to get to the riddles
  server.on("/generate_204",        HTTP_GET, []() { server.send(204, "text/plain", ""); });   // Android
  server.on("/gen_204",             HTTP_GET, []() { server.send(204, "text/plain", ""); });
  server.on("/hotspot-detect.html", HTTP_GET, []() {                                           // iPhone
    server.send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>"); });
  server.on("/library/test/success.html", HTTP_GET, []() {
    server.send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>"); });
  server.on("/connecttest.txt",     HTTP_GET, []() { server.send(200, "text/plain", "Microsoft Connect Test"); });  // Windows
  server.on("/ncsi.txt",            HTTP_GET, []() { server.send(200, "text/plain", "Microsoft NCSI"); });
  server.on("/status", HTTP_GET,  []() { sendStatus(); });
  server.on("/answer", HTTP_POST, handleAnswer);
  server.on("/open",   HTTP_POST, handleOpen);
  server.on("/close",  HTTP_POST, handleClose);
  server.on("/admin",          HTTP_GET,  []() { server.send_P(200, "text/html; charset=utf-8", ADMIN_PAGE); });
  server.on("/admin/login",    HTTP_POST, handleAdminLogin);
  server.on("/admin/save",     HTTP_POST, handleAdminSave);
  server.on("/admin/password", HTTP_POST, handleAdminPassword);
  server.on("/admin/open",     HTTP_POST, handleAdminOpen);
  server.on("/admin/close",    HTTP_POST, handleAdminClose);
  server.on("/admin/reset",    HTTP_POST, handleAdminReset);
  server.onNotFound(handleNotFound);
  server.begin();

  moveServo(LOCK_ANGLE);        // always lock at power-on
  unlocked = false;
  setMode(M_CONNECT);
  render();
}

void loop() {
  dns.processNextRequest();
  server.handleClient();
  updateMode();

  static unsigned long lastDraw = 0;
  unsigned long interval = (mode == M_EYES || mode == M_WRONG || mode == M_CORRECT) ? 40 : 200;
  if (millis() - lastDraw >= interval) {
    render();
    lastDraw = millis();
  }
}
