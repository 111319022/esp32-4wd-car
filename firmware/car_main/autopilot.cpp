#include "autopilot.h"

#include <Arduino.h>

#include "config.h"

// 自動避障（2026-12-01 改版，見 decisions.md D19）
//
// CRUISE（直行）：速度隨正前距離遞減；左前／右前靠近時按距離比例往另一邊修正（以前只固定修 25%，閃不開柱子）
//   - 任一顆 < AUTO_EMERGENCY_CM → BACKUP
//   - 正前 < AUTO_FRONT_CM → TURN
// BACKUP（後退）：後退 AUTO_BACKUP_MS → TURN
// TURN（原地轉）：至少轉 AUTO_TURN_MIN_MS，之後正前、左前、右前都淨空、而且持續 AUTO_TURN_EXTRA_MS 才回 CRUISE
//   （以前一進 TURN 就檢查，後退完正前常常已經淨空 → 沒轉就直行，又撞同一根柱子）
//   - 轉太久 → BACKUP
// 轉向方向：往比較空的一邊；但剛轉過（AUTO_TURN_MEMORY_MS 內）就沿用上次方向，避免在角落左右來回
// 卡住：AUTO_STUCK_WINDOW_MS 內後退 AUTO_STUCK_BACKUPS 次，或直行時三個距離 AUTO_NO_PROGRESS_MS 都沒變（車子沒在動）
//   → 後退後至少轉 AUTO_STUCK_TURN_MS（約半圈）

namespace {

AutoState state = AutoState::CRUISE;
unsigned long stateStartMs = 0;
int turnDir = 1;  // +1 原地右轉，-1 原地左轉
unsigned long turnMinMs = AUTO_TURN_MIN_MS;
unsigned long clearSinceMs = 0;
bool clearSeen = false;
unsigned long lastTurnEndMs = 0;
bool hasTurned = false;
unsigned long backupTimes[AUTO_STUCK_BACKUPS] = {};
int backupIndex = 0;
int progressRefCm[3] = {0, 0, 0};  // 沒在前進的偵測：直行時三個距離的參考值與時間
unsigned long progressRefMs = 0;

// 跟參考值比，有沒有任何一顆「量得到東西」的距離變了 → 有變就是車子有在動
// 三顆都量不到近的東西（>= AUTO_NO_PROGRESS_MAX_CM）時無法判斷，也當作有在動
bool progressed(const int cm[3]) {
  bool anyNear = false;
  for (int i = 0; i < 3; i++) {
    bool near = cm[i] < AUTO_NO_PROGRESS_MAX_CM || progressRefCm[i] < AUTO_NO_PROGRESS_MAX_CM;
    if (!near) continue;
    anyNear = true;
    if (abs(cm[i] - progressRefCm[i]) > AUTO_NO_PROGRESS_CM) return true;
  }
  return !anyNear;
}

void resetProgress(const int cm[3]) {
  for (int i = 0; i < 3; i++) progressRefCm[i] = cm[i];
  progressRefMs = millis();
}

void enter(AutoState next) {
  state = next;
  stateStartMs = millis();
}

// 往比較空的那一側轉；剛轉過就沿用上次的方向
int chooseTurnDir(int leftCm, int rightCm) {
  if (hasTurned && millis() - lastTurnEndMs < AUTO_TURN_MEMORY_MS) return turnDir;
  if (abs(leftCm - rightCm) < 5) return turnDir;  // 差不多空：沿用上次
  return leftCm > rightCm ? -1 : 1;
}

// 記一次後退；回傳是否判定卡住
bool recordBackup() {
  unsigned long now = millis();
  backupTimes[backupIndex] = now;
  backupIndex = (backupIndex + 1) % AUTO_STUCK_BACKUPS;
  for (int i = 0; i < AUTO_STUCK_BACKUPS; i++) {
    if (backupTimes[i] == 0 || now - backupTimes[i] > AUTO_STUCK_WINDOW_MS) return false;
  }
  for (int i = 0; i < AUTO_STUCK_BACKUPS; i++) backupTimes[i] = 0;  // 判定一次就重新計數
  return true;
}

void startBackup(int leftCm, int rightCm, bool stuck = false) {
  turnDir = chooseTurnDir(leftCm, rightCm);  // 撞到前一刻的距離最可靠，後退時就決定等一下往哪轉
  if (recordBackup()) stuck = true;
  turnMinMs = stuck ? AUTO_STUCK_TURN_MS : AUTO_TURN_MIN_MS;
  enter(AutoState::BACKUP);
}

void enterCruise(int leftCm, int centerCm, int rightCm) {
  int cm[3] = {leftCm, centerCm, rightCm};
  resetProgress(cm);
  enter(AutoState::CRUISE);
}

void startTurn() {
  clearSeen = false;
  enter(AutoState::TURN);
}

}  // namespace

void autopilotReset() {
  turnMinMs = AUTO_TURN_MIN_MS;
  hasTurned = false;
  for (int i = 0; i < AUTO_STUCK_BACKUPS; i++) backupTimes[i] = 0;
  enterCruise(SONAR_MAX_CM, SONAR_MAX_CM, SONAR_MAX_CM);
}

void autopilotStep(int leftCm, int centerCm, int rightCm, int& leftPct, int& rightPct) {
  unsigned long now = millis();
  unsigned long elapsed = now - stateStartMs;
  int nearest = min(leftCm, min(centerCm, rightCm));

  switch (state) {
    case AutoState::BACKUP:
      leftPct = -AUTO_BACKUP_PCT;
      rightPct = -AUTO_BACKUP_PCT;
      if (elapsed >= AUTO_BACKUP_MS) startTurn();
      return;

    case AutoState::TURN: {
      leftPct = turnDir * AUTO_TURN_PCT;
      rightPct = -turnDir * AUTO_TURN_PCT;
      bool clear = centerCm > AUTO_FRONT_CM + AUTO_CLEAR_MARGIN_CM && leftCm > AUTO_SIDE_CLEAR_CM &&
                   rightCm > AUTO_SIDE_CLEAR_CM;
      if (!clear) {
        clearSeen = false;
      } else if (!clearSeen) {
        clearSeen = true;
        clearSinceMs = now;
      }
      if (elapsed >= turnMinMs && clearSeen && now - clearSinceMs >= AUTO_TURN_EXTRA_MS) {
        lastTurnEndMs = now;
        hasTurned = true;
        turnMinMs = AUTO_TURN_MIN_MS;
        enterCruise(leftCm, centerCm, rightCm);
      } else if (elapsed >= turnMinMs + AUTO_TURN_TIMEOUT_MS) {
        startBackup(leftCm, rightCm);  // 轉太久還沒脫困，再退一次（方向通常沿用）
      }
      return;
    }

    case AutoState::CRUISE: {
      if (nearest < AUTO_EMERGENCY_CM) {
        startBackup(leftCm, rightCm);
        leftPct = rightPct = 0;
        return;
      }
      if (centerCm < AUTO_FRONT_CM) {
        turnDir = chooseTurnDir(leftCm, rightCm);
        startTurn();
        leftPct = rightPct = 0;
        return;
      }
      // 沒在前進：量得到東西，距離卻一直沒變 → 車角卡在柱子、紙箱角上了（那個角度超音波收不到回音）
      int cm[3] = {leftCm, centerCm, rightCm};
      if (progressed(cm)) {
        resetProgress(cm);
      } else if (now - progressRefMs >= AUTO_NO_PROGRESS_MS) {
        startBackup(leftCm, rightCm, true);
        leftPct = rightPct = 0;
        return;
      }
      // 速度：正前越近越慢，超音波才來得及量到、停得住
      int speed = AUTO_CRUISE_PCT;
      if (centerCm < AUTO_SLOW_CM) {
        speed = map(centerCm, AUTO_FRONT_CM, AUTO_SLOW_CM, AUTO_CRUISE_MIN_PCT, AUTO_CRUISE_PCT);
      }
      // 轉向：左前、右前誰比 AUTO_SIDE_CM 近就往另一邊，越近修越多；兩邊都近（走廊）就看哪邊比較近
      int leftPush = max(0, AUTO_SIDE_CM - leftCm);    // 左邊太近 → 往右
      int rightPush = max(0, AUTO_SIDE_CM - rightCm);  // 右邊太近 → 往左
      int steer = constrain((leftPush - rightPush) * AUTO_STEER_GAIN_X10 / 10, -AUTO_STEER_MAX_PCT, AUTO_STEER_MAX_PCT);
      leftPct = constrain(speed + steer, -100, 100);
      rightPct = constrain(speed - steer, -100, 100);
      return;
    }
  }
}

AutoState autopilotState() {
  return state;
}

const char* autopilotStateName() {
  switch (state) {
    case AutoState::CRUISE:
      return "CRUISE";
    case AutoState::BACKUP:
      return "BACKUP";
    case AutoState::TURN:
      return "TURN";
  }
  return "?";
}
