# Riddle Safe Box · 수수께끼 비밀 금고

정답을 맞혀야만 열리는 3D 프린팅 금고 · A 3D-printed safe that opens only when you solve its riddles.

**제작 가이드 · 웹 설치 / Build guide · web installer:** https://oddystudio.github.io/riddle-safe-box/

---

## 한국어

폰으로 금고의 와이파이(`OPEN_ME`)에 접속해 문제를 풀면 서보가 걸쇠를 풀고 편지가 나타납니다. 인터넷은 필요 없으며, 문제(최대 5개)·정답·힌트·편지는 폰의 관리 페이지(`192.168.4.1/admin`)에서 바꿀 수 있습니다.

- **부품:** [ESP32-C3 SuperMini](https://a.aliexpress.com/_c3bHmiRj), [0.96" SSD1306 I2C OLED](https://link.coupang.com/a/jhlZHxcMO4), [SG90 서보](https://a.aliexpress.com/_c3PDo8lf), [TP4056 Type-C 모듈](https://a.aliexpress.com/_c3Qdtbpb)(5V 입력만 사용)
- **배선:** 5V ← 모듈 IN+, 서보 빨강 · GND ← 모듈 IN−, 서보 갈색, OLED GND · 3V3 ← OLED VDD · G3 ← 서보 신호 · G9 ← OLED SCK · G8 ← OLED SDA
- **펌웨어 설치:** 제작 가이드의 "펌웨어 자동설치" 버튼 (PC 크롬/엣지). 또는 `firmware/riddle_safe_box`를 아두이노 IDE로 업로드 (ESP32C3 Dev Module, USB CDC On Boot: Enabled, 라이브러리 U8g2 · ESP32Servo)
- **기본 문제 언어:** 가이드 페이지를 영어로 보고 설치하면 영어 기본 문제가 들어갑니다. 아두이노 IDE로 올릴 때는 코드 위쪽의 `DEFAULT_LANG_EN`을 1로 바꾸면 영어가 됩니다.
- **기본 관리자 비밀번호:** `admin1234`

## English

Join the box's own Wi-Fi (`OPEN_ME`) with a phone and answer the riddles; on the last right answer a servo releases the latch and your letter appears. No internet needed. Riddles (up to 5), answers, hints and the letter are edited from the phone at `192.168.4.1/admin`.

- **Parts:** [ESP32-C3 SuperMini](https://a.aliexpress.com/_c3bHmiRj), [0.96" SSD1306 I2C OLED](https://link.coupang.com/a/jhlZHxcMO4), [SG90 servo](https://a.aliexpress.com/_c3PDo8lf), [TP4056 Type-C module](https://a.aliexpress.com/_c3Qdtbpb) (5 V input only)
- **Wiring:** 5V ← module IN+, servo red · GND ← module IN−, servo brown, OLED GND · 3V3 ← OLED VDD · G3 ← servo signal · G9 ← OLED SCK · G8 ← OLED SDA
- **Firmware:** use "Auto-install firmware" in the build guide (Chrome/Edge on a computer), or upload `firmware/riddle_safe_box` with Arduino IDE (ESP32C3 Dev Module, USB CDC On Boot: Enabled, libraries U8g2 and ESP32Servo)
- **Default riddles:** installing from the guide in English puts in English default riddles. With the Arduino IDE, set `DEFAULT_LANG_EN` near the top of the sketch to 1.
- **Default admin password:** `admin1234` — change it on first login.

---

## Repository layout

```
firmware/riddle_safe_box/
  riddle_safe_box.ino
  galmuri_fonts.h     Korean/ASCII bitmap fonts for the OLED
```

The build guide and the prebuilt firmware for the web installer live in [oddystudio/oddystudio.github.io](https://github.com/oddystudio/oddystudio.github.io) (`riddle-safe-box/`).

**Rebuild the firmware:** the prebuilt binaries use esp32 core 3.3.12, U8g2 and ESP32Servo 6.0.0 (about 90% of program storage). After changing the sketch, export the compiled binaries and replace the four files in `riddle-safe-box/firmware/` of the site repository (app at 0x10000, bootloader at 0x0, partitions at 0x8000, boot_app0 at 0xE000). The installer writes these four regions only, so saved riddles survive a reinstall unless "Erase device" is chosen.

## Credits

- [U8g2](https://github.com/olikraus/u8g2) (BSD-2-Clause)
- [ESP32Servo](https://github.com/madhephaestus/ESP32Servo) (LGPL-2.1)
- [Galmuri](https://github.com/quiple/galmuri) font by Minseo Lee (SIL OFL 1.1) — see `firmware/riddle_safe_box/Galmuri_OFL.md`
- [Silkscreen](https://github.com/googlefonts/silkscreen) font by Jason Kottke (SIL OFL 1.1) — see `firmware/riddle_safe_box/Silkscreen_OFL.txt`
- [ESP Web Tools](https://github.com/esphome/esp-web-tools) (Apache-2.0)
