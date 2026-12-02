#include "battery.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "config.h"
#include "logger.h"
#include "motors.h"

namespace {

float smoothedVolts = 0.0f;
unsigned long lastSampleMs = 0;
// 一旦鎖定就不再解除，必須重開機（停車後電壓會回升，不鎖定的話車子會停停走走）
bool criticalLatched = false;
unsigned long notCriticalSinceMs = 0;  // 最近一次「不在危險電壓範圍」的時間

// ===== 供電保護（D26）=====
// 取樣工作每 POWER_SAMPLE_MS 量一次電壓：loop 常被超音波 pulseIn 卡 20 ms，等 loop 來看會太慢。
// ADC 只在這個工作裡讀（主程式用 latestVolts），避免兩邊同時讀 ADC
volatile float latestVolts = 0.0f;
portMUX_TYPE statMux = portMUX_INITIALIZER_UNLOCKED;
float periodMinVolts = 99.0f;   // 從上次 batteryTakePowerStats() 到現在的最低瞬間電壓
float periodMinScale = 1.0f;    // 同期間馬達 PWM 被壓到最低多少
unsigned long sagEpisodes = 0;  // 開始壓 PWM 的次數（從 1.0 往下壓算一次）

float readVolts() {
  // analogReadMilliVolts 會套用 ESP32 出廠校正，比 analogRead 準
  return analogReadMilliVolts(PIN_BATTERY) / 1000.0f * BATTERY_DIVIDER_RATIO;
}

void powerTask(void*) {
  float scale = 1.0f;
  float slowVolts = readVolts();  // 約 1 秒的慢速平均：判斷有沒有接電池（瞬間被拉低時不會誤判成沒接）
  TickType_t lastWake = xTaskGetTickCount();
  const TickType_t period = pdMS_TO_TICKS(POWER_SAMPLE_MS) > 0 ? pdMS_TO_TICKS(POWER_SAMPLE_MS) : 1;
  const float dt = period * portTICK_PERIOD_MS / 1000.0f;
  for (;;) {
    vTaskDelayUntil(&lastWake, period);
    float v = readVolts();
    latestVolts = v;
    slowVolts += (v - slowVolts) * min(1.0f, dt / 1.0f);

    float next = scale;
    if (slowVolts < BATTERY_ABSENT_V) {
      next = 1.0f;  // 沒接電池（只插 USB）：不作用
    } else if (v < POWER_SAG_V) {
      next = max(POWER_SAG_MIN_SCALE, scale - POWER_SAG_STEP);
    } else if (v >= POWER_SAG_RELEASE_V && scale < 1.0f) {
      next = min(1.0f, scale + POWER_SAG_RECOVER_PER_S * dt);
    }
    bool started = scale >= 1.0f && next < 1.0f;
    if (next != scale) {
      scale = next;
      motorsSetPowerScale(scale);
    }

    portENTER_CRITICAL(&statMux);
    if (slowVolts >= BATTERY_ABSENT_V && v < periodMinVolts) periodMinVolts = v;
    if (scale < periodMinScale) periodMinScale = scale;
    if (started) sagEpisodes++;
    portEXIT_CRITICAL(&statMux);
  }
}

}  // namespace

void batteryBegin() {
#if FEATURE_BATTERY_MONITOR
  pinMode(PIN_BATTERY, INPUT);
  latestVolts = readVolts();
  smoothedVolts = latestVolts;
  notCriticalSinceMs = millis();
  // 跑在 loop 那個核心（1；藍牙在 0），優先權比 loop 高：每 2 ms 一定會量到
  if (POWER_SAG_GUARD_ENABLED) xTaskCreatePinnedToCore(powerTask, "power", 3072, nullptr, 5, nullptr, 1);
#endif
}

void batteryUpdate() {
#if FEATURE_BATTERY_MONITOR
  unsigned long now = millis();
  if (now - lastSampleMs < 100) return;
  lastSampleMs = now;
  // 馬達起步時電壓會瞬間下降，用平滑值判斷，避免誤判成沒電
  if (!POWER_SAG_GUARD_ENABLED) latestVolts = readVolts();  // 沒有取樣工作（D28 開關）：自己讀
  smoothedVolts = smoothedVolts * 0.9f + latestVolts * 0.1f;

  // 低於 BATTERY_ABSENT_V 視為沒接電池（例如只插 USB、電池開關關著），不鎖定；
  // 打開電池開關時平滑值會從 0 慢慢爬升，要連續低於門檻 BATTERY_CRITICAL_HOLD_MS 才鎖定，避免誤判
  bool inCriticalRange = smoothedVolts >= BATTERY_ABSENT_V && smoothedVolts < BATTERY_CRITICAL_V;
  if (!inCriticalRange) {
    notCriticalSinceMs = now;
  } else if (!criticalLatched && now - notCriticalSinceMs >= BATTERY_CRITICAL_HOLD_MS) {
    criticalLatched = true;
    logEvent("battery", "電壓 %.2f V 過低，停車鎖定；請關機充電，重開機才會解除", smoothedVolts);
  }
#endif
}

float batteryVolts() {
  return smoothedVolts;
}

bool batteryLow() {
#if FEATURE_BATTERY_MONITOR
  return smoothedVolts < BATTERY_LOW_V;
#else
  return false;
#endif
}

bool batteryCritical() {
#if FEATURE_BATTERY_MONITOR
  return criticalLatched || smoothedVolts < BATTERY_CRITICAL_V;
#else
  return false;
#endif
}

BatteryPowerStats batteryTakePowerStats() {
  BatteryPowerStats st;
  portENTER_CRITICAL(&statMux);
  st.minVolts = periodMinVolts < 90.0f ? periodMinVolts : 0.0f;
  st.minScalePct = static_cast<int>(periodMinScale * 100.0f + 0.5f);
  st.sagEpisodes = sagEpisodes;
  periodMinVolts = 99.0f;
  periodMinScale = 1.0f;
  portEXIT_CRITICAL(&statMux);
  return st;
}
