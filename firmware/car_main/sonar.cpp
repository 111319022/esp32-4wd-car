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
unsigned long ghosts[SONAR_COUNT] = {0, 0, 0};
int pendingCm[SONAR_COUNT] = {-1, -1, -1};  // 突然變近、還在等確認的讀值（-1 = 沒有）
unsigned long pendingMs[SONAR_COUNT] = {0, 0, 0};
unsigned long lastEchoMs = 0;  // 任一顆最近一次收到回音（包含還在等確認的讀值）
int orderIndex = 0;
unsigned long lastPingMs = 0;

void accept(int i, int cm, unsigned long now) {
  distancesCm[i] = cm;
  lastValidCm[i] = cm;
  lastValidMs[i] = now;
  pendingCm[i] = -1;
}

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
  if (cm >= 0 && cm < SONAR_MIN_VALID_CM) {
    // D36：比 HC-SR04 最短距離還短的回波 = 雜訊（馬達轉動時常出現 0 cm），不採用，當作沒收到回波
    ghosts[i]++;
    cm = -1;
  }
  if (cm >= 0) {
    lastEchoMs = now;
    // 假回音確認（D20，只用在左前、右前）：2026-12-01 第二次 LOG，沒固定的超音波常單獨一顆讀到 9～13 cm、
    // 另外兩顆 300 → 手動路中誤停、自動一直後退。側邊讀值「突然變近很多」先不採用，
    // SONAR_CONFIRM_WINDOW_MS 內同一顆再量到差不多的距離才算數（中間漏回音不影響）。
    // 正前不做確認（第三次 LOG：正前漏回音很多，真的障礙物是 300、40、300、35… 斷斷續續出現，
    // 要求連續兩次會一直確認不了，車子到 7～13 cm 才擋 → 撞上）
    bool needConfirm = i != SONAR_CENTER && cm < distancesCm[i] - SONAR_JUMP_CM;
    bool confirmed = pendingCm[i] >= 0 && now - pendingMs[i] <= SONAR_CONFIRM_WINDOW_MS &&
                     abs(cm - pendingCm[i]) <= SONAR_CONFIRM_TOL_CM;
    if (!needConfirm || confirmed) {
      if (pendingCm[i] >= 0 && !confirmed) ghosts[i]++;  // 待確認的被更遠的讀值推翻 → 假回音
      accept(i, cm, now);
    } else {
      if (pendingCm[i] >= 0) ghosts[i]++;
      pendingCm[i] = cm;
      pendingMs[i] = now;
    }
  } else {
    if (pendingCm[i] >= 0 && now - pendingMs[i] > SONAR_CONFIRM_WINDOW_MS) {
      ghosts[i]++;  // 等太久都沒再量到 → 假回音
      pendingCm[i] = -1;
    }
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

int sonarPendingCm(SonarId id) {
  if (pendingCm[id] < 0 || millis() - pendingMs[id] > SONAR_CONFIRM_WINDOW_MS) return -1;
  return pendingCm[id];
}

unsigned long sonarAllSilentMs() {
  return millis() - lastEchoMs;
}

unsigned long sonarTakeGhosts(SonarId id) {
  unsigned long n = ghosts[id];
  ghosts[id] = 0;
  return n;
}
