// battery.h — 2S 18650 電池電壓監測（GPIO 39，20kΩ + 10kΩ 分壓）
#pragma once

void batteryBegin();

// 每次 loop 呼叫；每 100 ms 拿取樣工作的最新電壓做平滑（取樣工作每 POWER_SAMPLE_MS 量一次，見 D26）
void batteryUpdate();

float batteryVolts();
bool batteryLow();       // 低於 BATTERY_LOW_V：該充電了
bool batteryCritical();  // 低於 BATTERY_CRITICAL_V：必須停車；持續過低會鎖定，重開機才解除

// 供電保護（D26）的統計：從上次呼叫到現在的最低瞬間電壓（沒接電池為 0）、馬達 PWM 最低被壓到幾 %，
// 以及開機以來開始壓 PWM 的次數（主程式拿來寫 LOG）
struct BatteryPowerStats {
  float minVolts = 0.0f;
  int minScalePct = 100;
  unsigned long sagEpisodes = 0;
};
BatteryPowerStats batteryTakePowerStats();
