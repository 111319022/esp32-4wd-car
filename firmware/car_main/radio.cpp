#include "radio.h"

#include <Arduino.h>
#include <Preferences.h>

#include "config.h"
#include "logger.h"
#include "motors.h"
#include "phone.h"

namespace {

RadioMode mode = RadioMode::BLUETOOTH;
bool pressed = false;
unsigned long pressStartMs = 0;

const char* nameOf(RadioMode m) {
  return m == RadioMode::WIFI ? "WIFI" : "BT";
}

void saveMode(RadioMode m) {
  Preferences prefs;
  if (prefs.begin("car", false)) {
    prefs.putUChar("radio", m == RadioMode::WIFI ? 1 : 0);
    prefs.end();
  }
}

}  // namespace

void radioBegin() {
  if (RADIO_BUTTON_INSTALLED) {
    Preferences prefs;
    if (prefs.begin("car", true)) {
      mode = prefs.getUChar("radio", 0) == 1 ? RadioMode::WIFI : RadioMode::BLUETOOTH;
      prefs.end();
    }
    pinMode(PIN_RADIO_BUTTON, INPUT_PULLUP);  // 按鈕一腳接 GPIO、一腳接 GND
  } else {
    mode = RadioMode::BLUETOOTH;  // 按鈕還沒裝：一律藍牙，WiFi 不開
  }
  if (!FEATURE_PHONE) mode = RadioMode::BLUETOOTH;
  pinMode(PIN_STATUS_LED, OUTPUT);
  digitalWrite(PIN_STATUS_LED, mode == RadioMode::WIFI ? HIGH : LOW);
  logEvent("radio", "%s", mode == RadioMode::WIFI
                              ? "WiFi 模式：開熱點給手機遙控，不接受手把（長按模式按鈕切回藍牙）"
                          : RADIO_BUTTON_INSTALLED
                              ? "藍牙模式：只接受手把，WiFi 不開（長按模式按鈕切到 WiFi）"
                              : "藍牙模式：只接受手把，WiFi 不開（模式按鈕還沒裝，固定藍牙）");
}

RadioMode radioMode() {
  return mode;
}

const char* radioModeName() {
  return nameOf(mode);
}

void radioSwitchTo(RadioMode next, const char* why) {
  if (!RADIO_BUTTON_INSTALLED || !FEATURE_PHONE) {
    logEvent("radio", "模式按鈕還沒裝（config.h 的 RADIO_BUTTON_INSTALLED），固定藍牙模式，不切換");
    return;
  }
  if (next == mode) {
    logEvent("radio", "已經是 %s 模式", nameOf(mode));
    return;
  }
  logEvent("radio", "%s：切換到 %s 模式，停車並重開機", why, nameOf(next));
  motorsStop();
  saveMode(next);
  logFlushAll();
  Serial.flush();
  phonePrepareRestart();  // WiFi 開著時重開機不能跑 esp_wifi_stop（D25）
  ESP.restart();
}

void radioUpdate() {
  if (!RADIO_BUTTON_INSTALLED) return;
  unsigned long now = millis();
  bool down = digitalRead(PIN_RADIO_BUTTON) == LOW;
  if (down && !pressed) pressStartMs = now;
  pressed = down;
  if (down) {
    digitalWrite(PIN_STATUS_LED, (now / 100) % 2 ? HIGH : LOW);  // 按住：快閃
    if (now - pressStartMs >= RADIO_BUTTON_HOLD_MS) {
      radioSwitchTo(mode == RadioMode::WIFI ? RadioMode::BLUETOOTH : RadioMode::WIFI, "長按模式按鈕");
    }
  } else {
    digitalWrite(PIN_STATUS_LED, mode == RadioMode::WIFI ? HIGH : LOW);
  }
}
