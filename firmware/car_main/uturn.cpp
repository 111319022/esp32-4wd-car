#include "uturn.h"

#include <Arduino.h>

#include "config.h"
#include "logger.h"

namespace {

UTurnPhase phase = UTurnPhase::IDLE;
unsigned long phaseStartMs = 0;
unsigned long startMs = 0;
int spinDir = 1;                   // 1 = 往右轉（左輪前進、右輪後退），-1 = 往左
bool brakeFirst = false;           // SETTLE 一開始要不要短路煞車
unsigned long settleMs = 0;
unsigned long backupMs = 0;
unsigned long spinMsThisTime = 0;  // 這次實際要轉多久（含電壓補償）
unsigned long spinMsSetting = UTURN_SPIN_MS;

void enter(UTurnPhase next) {
  phase = next;
  phaseStartMs = millis();
}

// 從 SETTLE 往後，跳過時間是 0 的階段
void advanceFrom(UTurnPhase done) {
  if (done == UTurnPhase::SETTLE) {
    if (backupMs > 0) {
      enter(UTurnPhase::BACKUP);
      return;
    }
    done = UTurnPhase::BACKUP;
  }
  if (done == UTurnPhase::BACKUP) {
    enter(UTurnPhase::SPIN);
    return;
  }
  if (done == UTurnPhase::SPIN) {
    enter(UTurnPhase::FINISH);
    return;
  }
  phase = UTurnPhase::IDLE;
  logEvent("uturn", "完成（共 %lu ms）", millis() - startMs);
}

}  // namespace

void uturnStart(int steerPct, int leftCm, int centerCm, int rightCm, float speedPct, bool brakeAllowed, float batteryV) {
  // 方向：搖桿有往左／右推就往那邊，否則往比較空的那邊（一樣空就往左）
  const char* why;
  if (steerPct > UTURN_STEER_PICK_PCT) {
    spinDir = 1;
    why = "搖桿往右";
  } else if (steerPct < -UTURN_STEER_PICK_PCT) {
    spinDir = -1;
    why = "搖桿往左";
  } else {
    spinDir = rightCm > leftCm ? 1 : -1;
    why = "比較空的那邊";
  }

  bool moving = speedPct >= UTURN_SETTLE_MIN_PCT;
  settleMs = moving ? UTURN_SETTLE_MS : 0;
  brakeFirst = moving && brakeAllowed;
  int nearest = min(leftCm, min(centerCm, rightCm));
  backupMs = nearest < UTURN_BACKUP_CM ? UTURN_BACKUP_MS : 0;

  // 電壓補償：馬達轉速大約和電壓成正比；沒接電池（只插 USB）就不補償
  float scale = 1.0f;
  if (FEATURE_BATTERY_MONITOR && batteryV >= BATTERY_ABSENT_V) {
    scale = constrain(UTURN_REF_V / batteryV, UTURN_V_SCALE_MIN, UTURN_V_SCALE_MAX);
  }
  spinMsThisTime = static_cast<unsigned long>(spinMsSetting * scale);

  startMs = millis();
  logEvent("uturn", "往%s掉頭（%s）：車速約 %d%%、左前／正前／右前 %d／%d／%d cm、%.2f V → 停 %lu ms%s、倒退 %lu ms、轉 %lu ms（%d%%）",
           spinDir > 0 ? "右" : "左", why, static_cast<int>(speedPct), leftCm, centerCm, rightCm, batteryV, settleMs,
           brakeFirst ? "（先煞車）" : "", backupMs, spinMsThisTime, UTURN_SPIN_PCT);

  if (settleMs > 0) {
    enter(UTurnPhase::SETTLE);
  } else {
    advanceFrom(UTurnPhase::SETTLE);
  }
}

bool uturnStep(int& leftPct, int& rightPct, bool& brake) {
  leftPct = rightPct = 0;
  brake = false;
  if (phase == UTurnPhase::IDLE) return false;

  unsigned long elapsed = millis() - phaseStartMs;
  // 時間到就進下一個階段（同一圈可能連跳，例如 BACKUP 時間是 0）
  for (int guard = 0; guard < 4 && phase != UTurnPhase::IDLE; guard++) {
    unsigned long dur = phase == UTurnPhase::SETTLE   ? settleMs
                        : phase == UTurnPhase::BACKUP ? backupMs
                        : phase == UTurnPhase::SPIN   ? spinMsThisTime
                                                      : UTURN_FINISH_MS;
    if (elapsed < dur) break;
    advanceFrom(phase);
    elapsed = 0;
  }

  switch (phase) {
    case UTurnPhase::SETTLE:
      brake = brakeFirst && elapsed < ASSIST_BRAKE_MS;
      break;
    case UTurnPhase::BACKUP:
      leftPct = rightPct = -UTURN_BACKUP_PCT;
      break;
    case UTurnPhase::SPIN:
      leftPct = spinDir * UTURN_SPIN_PCT;
      rightPct = -spinDir * UTURN_SPIN_PCT;
      break;
    case UTurnPhase::FINISH:
      break;
    case UTurnPhase::IDLE:
      return false;
  }
  return true;
}

bool uturnActive() {
  return phase != UTurnPhase::IDLE;
}

void uturnCancel(const char* reason) {
  if (phase == UTurnPhase::IDLE) return;
  logEvent("uturn", "取消（%s，在 %s 階段、開始後 %lu ms）", reason, uturnPhaseName(), millis() - startMs);
  phase = UTurnPhase::IDLE;
}

UTurnPhase uturnPhase() {
  return phase;
}

const char* uturnPhaseName() {
  switch (phase) {
    case UTurnPhase::SETTLE: return "SETTLE";
    case UTurnPhase::BACKUP: return "BACKUP";
    case UTurnPhase::SPIN: return "SPIN";
    case UTurnPhase::FINISH: return "FINISH";
    default: return "-";
  }
}

unsigned long uturnSpinMs() {
  return spinMsSetting;
}

void uturnSetSpinMs(unsigned long ms) {
  spinMsSetting = constrain(ms, UTURN_SPIN_MIN_MS, UTURN_SPIN_MAX_MS);
}
