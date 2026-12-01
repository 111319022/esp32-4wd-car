#include "sonar.h"

#include <Arduino.h>

#include "config.h"

namespace {

const int kTrigPins[SONAR_COUNT] = {PIN_TRIG_LEFT, PIN_TRIG_CENTER, PIN_TRIG_RIGHT};
const int kEchoPins[SONAR_COUNT] = {PIN_ECHO_LEFT, PIN_ECHO_CENTER, PIN_ECHO_RIGHT};

// 量測順序：正前、左前、正前、右前 → 正前每 2 × SONAR_INTERVAL_MS 更新一次（直線衝撞最危險），
// 左前、右前每 4 × SONAR_INTERVAL_MS 一次
const SonarId kOrder[] = {SONAR_CENTER, SONAR_LEFT, SONAR_CENTER, SONAR_RIGHT};
constexpr int kOrderCount = sizeof(kOrder) / sizeof(kOrder[0]);

int distancesCm[SONAR_COUNT] = {SONAR_MAX_CM, SONAR_MAX_CM, SONAR_MAX_CM};
int lastValidCm[SONAR_COUNT] = {SONAR_MAX_CM, SONAR_MAX_CM, SONAR_MAX_CM};
unsigned long lastValidMs[SONAR_COUNT] = {0, 0, 0};
unsigned long dropouts[SONAR_COUNT] = {0, 0, 0};
int orderIndex = 0;
unsigned long lastPingMs = 0;

// 回傳 cm；沒收到回波回傳 -1
int measureCm(int i) {
  digitalWrite(kTrigPins[i], LOW);
  delayMicroseconds(2);
  digitalWrite(kTrigPins[i], HIGH);
  delayMicroseconds(10);
  digitalWrite(kTrigPins[i], LOW);

  unsigned long echoUs = pulseIn(kEchoPins[i], HIGH, SONAR_TIMEOUT_US);
  if (echoUs == 0) return -1;  // 逾時：前方沒有東西、東西太遠，或回音彈開了（斜面、圓柱）

  // 聲速約 343 m/s，來回距離 → d(cm) ≈ t(µs) / 58
  int cm = static_cast<int>(echoUs / 58);
  return min(cm, SONAR_MAX_CM);
}

}  // namespace

void sonarBegin() {
  for (int i = 0; i < SONAR_COUNT; i++) {
    pinMode(kTrigPins[i], OUTPUT);
    digitalWrite(kTrigPins[i], LOW);
    pinMode(kEchoPins[i], INPUT);
  }
}

bool sonarUpdate() {
  unsigned long now = millis();
  if (now - lastPingMs < SONAR_INTERVAL_MS) return false;
  lastPingMs = now;

  int i = kOrder[orderIndex];
  orderIndex = (orderIndex + 1) % kOrderCount;

  int cm = measureCm(i);
  if (cm >= 0) {
    distancesCm[i] = cm;
    lastValidCm[i] = cm;
    lastValidMs[i] = now;
  } else {
    // 漏回音保持（2026-12-01 實測：車子斜著靠近牆或柱子時常收不到回音，以前直接當 300 cm「前面很空」，
    // 防撞輔助就不煞車）。上一次真的量到「近的東西」而且還沒過太久 → 沿用上一次的距離
    dropouts[i]++;
    bool recentNear = lastValidCm[i] < SONAR_HOLD_MAX_CM && now - lastValidMs[i] < SONAR_DROPOUT_HOLD_MS;
    distancesCm[i] = recentNear ? lastValidCm[i] : SONAR_MAX_CM;
  }
  return true;
}

int sonarCm(SonarId id) {
  return distancesCm[id];
}

unsigned long sonarTakeDropouts(SonarId id) {
  unsigned long n = dropouts[id];
  dropouts[id] = 0;
  return n;
}
