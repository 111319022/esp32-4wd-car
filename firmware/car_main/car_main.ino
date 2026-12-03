// 蠻橫衝直撞無理四驅車 — 主程式
// 機電整合實務應用 2026 Fall
//
// 開發環境：Arduino IDE + esp32_bluepad32 開發板套件，開發板選 esp32_bluepad32 底下的「ESP32 Dev Module」
// 安裝方式見 docs/setup.md；腳位與參數都在 config.h
//
// 每圈 loop 依序做：讀手把／手機 → 量一顆超音波 → 讀電池 → 依模式算左右輪速度 → 輸出到 L298N → 記 LOG
// 遙控來源：手把（Bluepad32，藍牙模式）或手機（WiFi 熱點網頁，phone.*，WiFi 模式），開機時二選一（D30，radio.*）

#include "autopilot.h"
#include "battery.h"
#include "config.h"
#include "extras.h"
#include "gamepad.h"
#include "logger.h"
#include "motors.h"
#include "phone.h"
#include "radio.h"
#include "sonar.h"
#include "uturn.h"

enum class DriveMode { MANUAL, AUTO };

DriveMode mode = DriveMode::MANUAL;
unsigned long lastDebugMs = 0;
unsigned long lastStreamMs = 0;

// LOG 用：狀態快照計時、loop 最長耗時、事件的前一次狀態（只在變化時記一筆）
unsigned long lastSnapshotMs = 0;
unsigned long maxLoopUs = 0;
bool prevAssistBlock = false;
unsigned long assistBlockStartMs = 0;
int assistStopCm = ASSIST_STOP_CM;  // 開始擋的那一刻的停車距離（擋住期間沿用，避免車速估計下降後又放行、走走停停）
int assistSideStopCm = ASSIST_SIDE_STOP_CM;
unsigned long lastBrakeMs = 0;
bool lastBrakeValid = false;

// 估計車速（%，正 = 前進）：馬達輸出改變後，車子要一點時間才跟上（加速、滑行）
float estSpeedPct = 0;
unsigned long lastSpeedMs = 0;

void updateSpeedEstimate(int leftPct, int rightPct, bool brake) {
  unsigned long now = millis();
  float dt = static_cast<float>(now - lastSpeedMs);
  lastSpeedMs = now;
  float target = brake ? 0.0f : (leftPct + rightPct) / 2.0f;
  float tau = brake ? ASSIST_SPEED_TAU_MS / 3.0f : static_cast<float>(ASSIST_SPEED_TAU_MS);
  estSpeedPct += (target - estSpeedPct) * min(1.0f, dt / tau);
}
AutoState prevAutoState = AutoState::CRUISE;
enum class BatteryNotice { NONE, ABSENT, CRITICAL, LOW_V, OK };
BatteryNotice lastBatteryNotice = BatteryNotice::NONE;
unsigned long lastBatteryNoticeMs = 0;
bool batteryStopLogged = false;  // 電池保護正在擋住駕駛的指令（只在開始擋的時候記一筆）
bool sonarSilentLogged = false;
unsigned long lastSagEpisodes = 0;

// 軟啟動（D26）：馬達輸出每秒最多增加 MOTOR_RAMP_UP_PCT_PER_S %，減速、停車立刻生效；
// 反轉時先停 MOTOR_REVERSE_PAUSE_MS。全速起步、全速反轉的瞬間電流最大，容易讓 ESP32 BROWNOUT
struct Ramp {
  float out = 0;
  int lastDir = 0;                 // 最近一次在轉的方向（1 前進、-1 後退）
  unsigned long lastMovingMs = 0;  // 最近一次在轉的時間

  // （寫成成員函式：Arduino 自動產生的函式宣告會排在 struct 前面，參數用到 Ramp 會編譯失敗）
  int step(int target, float dtMs, unsigned long now) {
    if (target == 0) {
      out = 0;
      return 0;
    }
    int dir = target > 0 ? 1 : -1;
    if (out != 0 && (out > 0 ? 1 : -1) != dir) out = 0;  // 反轉：先降到 0
    if (out == 0 && dir == -lastDir && now - lastMovingMs < MOTOR_REVERSE_PAUSE_MS) return 0;
    if (abs(target) <= fabsf(out)) {
      out = target;  // 減速：立刻
    } else {
      out += dir * (MOTOR_RAMP_UP_PCT_PER_S * dtMs / 1000.0f);
      if (fabsf(out) > abs(target)) out = target;
    }
    if (out != 0) {
      lastDir = dir;
      lastMovingMs = now;
    }
    return static_cast<int>(out);
  }
};
Ramp rampL, rampR;
unsigned long lastRampMs = 0;

void rampOutput(int& leftPct, int& rightPct) {
  unsigned long now = millis();
  float dtMs = min(static_cast<float>(now - lastRampMs), 50.0f);  // loop 偶爾卡很久時不要一次跳太多
  lastRampMs = now;
  leftPct = rampL.step(leftPct, dtMs, now);
  rightPct = rampR.step(rightPct, dtMs, now);
}

void rampReset() {
  rampL.out = rampR.out = 0;
  lastRampMs = millis();
}

void setup() {
  Serial.setTxBufferSize(4096);  // 加大傳送緩衝：印東西時不會卡住 loop，也讓 LOG 能分段送出
  Serial.begin(115200);
  Serial.println();
  Serial.println("=== 蠻橫衝直撞無理四驅車 ===");

  motorsBegin();  // 最先初始化，確保馬達一開機就是停止狀態
  // 第一次使用要格式化 Flash，可能要等幾十秒（馬達已經停住）。WiFi 模式 LOG 暫存用小的，留記憶體給 WiFi（D33）
  logBegin(radioStoredMode() == RadioMode::WIFI ? LOG_RAM_BUFFER_BYTES_WIFI : LOG_RAM_BUFFER_BYTES);
  sonarBegin();
  batteryBegin();
  extrasBegin();
  radioBegin();  // 決定這次開機用藍牙（手把）還是 WiFi（手機），D30
  gamepadBegin();
  if (radioMode() == RadioMode::WIFI) {
    gamepadSetAccepting(false);  // WiFi 模式：不搜尋、不接受手把
    gamepadBluetoothOff();       // D39：再把藍牙控制器整個關掉，天線全給 WiFi
    phoneBegin();                // 開 WiFi 熱點
  }
  logSetCommandHandler(&handleCommand);  // 序列埠「uturn <ms>」「radio bt|wifi」

  if (radioMode() == RadioMode::WIFI) {
    Serial.println("WiFi 模式：手機連 WiFi「" PHONE_WIFI_SSID "」（密碼 " PHONE_WIFI_PASSWORD "），瀏覽器開 http://192.168.4.1");
  } else {
    Serial.println("藍牙模式：等待手把連線（一次只用一支）：Joy-Con 按住側邊同步鍵，或一支 Switch Pro／Xbox／PS 手把進入配對...");
  }
}

// 序列埠指令（logger 收到不是「log」開頭的行就交給這裡）
//   uturn        顯示目前的 180 度轉動時間
//   uturn <ms>   改轉動時間（重開機回到 config.h 的 UTURN_SPIN_MS；試準了要寫回 config.h）
//   radio bt／radio wifi   切換無線模式並重開機（D30；按鈕還沒裝時不切換）
//   horn／horn stop        試播喇叭旋律（不用連手把、不會動馬達）／停止
//   horn vol <1～100>       暫時改音量；horn pitch <半音>  暫時改音高（負數 = 降低）；改完會從頭試播
void handleCommand(const char* line) {
  if (strcmp(line, "heap") == 0) {
    logEvent("heap", "可用 %u B、開機後最低 %u B、最大連續 %u B；內部 DRAM 可用 %u B、最大連續 %u B", ESP.getFreeHeap(),
             ESP.getMinFreeHeap(), ESP.getMaxAllocHeap(), heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    return;
  }
  if (strncmp(line, "horn", 4) == 0) {
    int n = 0;
    if (strcmp(line, "horn stop") == 0) {
      extrasHornTest(false);
      logEvent("horn", "停止試播");
      return;
    }
    if (sscanf(line + 4, " vol %d", &n) == 1) {
      extrasHornSetVolume(n);
    } else if (sscanf(line + 4, " pitch %d", &n) == 1) {
      extrasHornSetPitch(n);
    }
    extrasHornTest(true);
    logEvent("horn", "試播 %lu 秒：音量 %d、音高 %+d 半音（重開機回到 config.h 的 %d／%+d；聽好了請寫回 BUZZER_VOLUME_PCT／BUZZER_PITCH_SHIFT）",
             BUZZER_TEST_MS / 1000, extrasHornVolume(), extrasHornPitch(), BUZZER_VOLUME_PCT, BUZZER_PITCH_SHIFT);
    return;
  }
  if (strcmp(line, "radio bt") == 0) {
    radioSwitchTo(RadioMode::BLUETOOTH, "序列埠指令");
    return;
  }
  if (strcmp(line, "radio wifi") == 0) {
    radioSwitchTo(RadioMode::WIFI, "序列埠指令");
    return;
  }
  if (strncmp(line, "uturn", 5) == 0) {
    long ms = 0;
    if (sscanf(line + 5, "%ld", &ms) == 1 && ms > 0) {
      uturnSetSpinMs(static_cast<unsigned long>(ms));
      logEvent("uturn", "掉頭轉動時間改成 %lu ms（%.1f V 時；重開機回到 %lu ms，試準了請寫回 config.h 的 UTURN_SPIN_MS）",
               uturnSpinMs(), UTURN_REF_V, UTURN_SPIN_MS);
    } else {
      logEvent("uturn", "掉頭轉動時間 %lu ms（%.1f V 時）；改成 650 ms：送「uturn 650」", uturnSpinMs(), UTURN_REF_V);
    }
    return;
  }
  Serial.println("指令：log dump／log info／log clear／log reboot、uturn（顯示）／uturn <ms>（改掉頭轉動時間）、radio bt／radio wifi、horn／horn stop／horn vol <n>／horn pitch <n>（試播、調喇叭）");
}

// 按下掉頭鍵（D27）：只在手動模式；掉頭中再按一次就取消
void onUTurnPressed(const GamepadState& gp, int leftCm, int centerCm, int rightCm) {
  if (uturnActive()) {
    uturnCancel("再按一次掉頭鍵");
    return;
  }
  if (mode != DriveMode::MANUAL) {
    logEvent("uturn", "自動模式不理會掉頭鍵（自動模式會自己轉向）");
    return;
  }
  float speed = constrain(estSpeedPct, 0.0f, 100.0f);
  // 開很快時先短路煞車；和防撞輔助共用「每秒最多煞一次」的限制（連續急煞曾造成 BROWNOUT）
  unsigned long now = millis();
  bool brake = speed >= UTURN_SETTLE_MIN_PCT && speed >= ASSIST_BRAKE_MIN_PCT &&
               (!lastBrakeValid || now - lastBrakeMs >= ASSIST_BRAKE_REARM_MS);
  if (brake) {
    lastBrakeMs = now;
    lastBrakeValid = true;
  }
  prevAssistBlock = false;
  uturnStart(gp.steer * 100 / 512, leftCm, centerCm, rightCm, speed, brake, batteryVolts());
}

// 目前的遙控來源：藍牙模式用手把、WiFi 模式用手機（D30）
const GamepadState& currentInput() {
  return radioMode() == RadioMode::WIFI ? phoneState() : gamepadState();
}

// 遙控來源簡稱（給 LOG 用）："JL"、"JR"、"STD"、"PH"（手機），都沒有是 "-"
const char* inputName() {
  if (gamepadPresent()) return gamepadShortName();
  return phoneControlling() ? "PH" : "-";
}

// 震動提醒：手把和手機都通知（各自有冷卻時間；沒在用的那邊會自己忽略）
void rumble(int durationMs) {
  gamepadRumble(durationMs);
  phoneRumble(durationMs);
}

// 手動模式：搖桿 → 左右輪速度（%），含防撞輔助（見 decisions.md D19、D20）
// 回傳 true = 這一圈要短路煞車（剛開始禁止前進的 ASSIST_BRAKE_MS 內、車子有在跑、離上次煞車超過 ASSIST_BRAKE_REARM_MS）
bool manualDrive(const GamepadState& gp, int leftCm, int centerCm, int rightCm, int& leftPct, int& rightPct) {
  int limit = gp.boost ? SPEED_LIMIT_BOOST_PCT : SPEED_LIMIT_NORMAL_PCT;
  int throttle = gp.throttle * 100 / 512;
  int steer = gp.steer * 100 / 512;
  bool forward = throttle > 0;

  // 停車距離依車速：正前幾乎停著 ASSIST_STOP_MIN_CM（12 cm）、全速 ASSIST_STOP_CM（30 cm）；
  // 側邊 ASSIST_SIDE_STOP_CM（10 cm）～ASSIST_SIDE_STOP_MAX_CM → 慢慢開可以貼近，「真的快撞到才停」
  float speed = constrain(estSpeedPct, 0.0f, 100.0f);
  int stopCm = ASSIST_STOP_MIN_CM + static_cast<int>((ASSIST_STOP_CM - ASSIST_STOP_MIN_CM) * speed / 100.0f);
  int sideStopCm = ASSIST_SIDE_STOP_CM + static_cast<int>((ASSIST_SIDE_STOP_MAX_CM - ASSIST_SIDE_STOP_CM) * speed / 100.0f);
  if (prevAssistBlock) {
    // 已經擋住：沿用當時的距離再多 3 cm，避免車速估計下降後又放行、在幾 ms 內擋／放來回跳
    stopCm = assistStopCm + 3;
    sideStopCm = assistSideStopCm + 3;
  }

  // 禁止前進（可以後退、原地轉）：
  //   正前太近；或左前／右前太近、又沒有往另一邊轉（直直開車角會撞到柱子）
  bool frontBlock = centerCm < stopCm;
  bool leftBlock = leftCm < sideStopCm && steer < ASSIST_SIDE_AWAY_PCT;     // 左前近：要往右轉才能前進
  bool rightBlock = rightCm < sideStopCm && steer > -ASSIST_SIDE_AWAY_PCT;  // 右前近：要往左轉才能前進
  bool assistBlock = forward && (frontBlock || leftBlock || rightBlock);
  unsigned long now = millis();
  bool brake = false;
  if (assistBlock && !prevAssistBlock) {
    assistBlockStartMs = now;
    assistStopCm = stopCm;
    assistSideStopCm = sideStopCm;
    // 短路煞車：車子有在跑，而且離上次煞車超過 ASSIST_BRAKE_REARM_MS（避免連續急煞造成 BROWNOUT）
    if (speed >= ASSIST_BRAKE_MIN_PCT && (!lastBrakeValid || now - lastBrakeMs >= ASSIST_BRAKE_REARM_MS)) {
      lastBrakeMs = now;
      lastBrakeValid = true;
    }
    logEvent("assist", "左前／正前／右前 %d／%d／%d cm，車速約 %d%%，禁止前進", leftCm, centerCm, rightCm,
             static_cast<int>(speed));
  }
  if (assistBlock && lastBrakeValid && lastBrakeMs == assistBlockStartMs && now - assistBlockStartMs < ASSIST_BRAKE_MS) {
    brake = true;
  }
  prevAssistBlock = assistBlock;

  if (assistBlock) {
    throttle = 0;
    rumble(RUMBLE_WARN_MS);
  } else {
    // 減速區：正前越近，前進油門上限越低（只有開很快時才會被限制）
    if (forward && centerCm < ASSIST_SLOW_CM) {
      int cap = map(constrain(centerCm, ASSIST_STOP_MIN_CM, ASSIST_SLOW_CM), ASSIST_STOP_MIN_CM, ASSIST_SLOW_CM,
                    ASSIST_SLOW_MIN_PCT, 100);
      throttle = min(throttle, cap);
    }
    // 側邊有還沒確認的近距離讀值：先減速，確認了下一圈就會擋
    int pendL = sonarPendingCm(SONAR_LEFT), pendR = sonarPendingCm(SONAR_RIGHT);
    bool pendingNear = (pendL >= 0 && pendL < sideStopCm && steer < ASSIST_SIDE_AWAY_PCT) ||
                       (pendR >= 0 && pendR < sideStopCm && steer > -ASSIST_SIDE_AWAY_PCT);
    if (forward && pendingNear) throttle = min(throttle, ASSIST_PENDING_CAP_PCT);
    if (min(leftCm, rightCm) < ASSIST_WARN_SIDE_CM) rumble(RUMBLE_WARN_MS);  // 側邊很近：提醒
  }

  // 坦克式混控：左輪 = T + S，右輪 = T − S
  leftPct = constrain(throttle + steer, -100, 100) * limit / 100;
  rightPct = constrain(throttle - steer, -100, 100) * limit / 100;

  // 頂住障礙物（D26）：原地轉、後退時輪子容易卡住，電流暴增 → BROWNOUT，所以限制輸出
  if (min(centerCm, min(leftCm, rightCm)) < ASSIST_NEAR_CM) {
    leftPct = constrain(leftPct, -ASSIST_NEAR_CAP_PCT, ASSIST_NEAR_CAP_PCT);
    rightPct = constrain(rightPct, -ASSIST_NEAR_CAP_PCT, ASSIST_NEAR_CAP_PCT);
  }

  if (brake) leftPct = rightPct = 0;
  return brake;
}

// 電池狀態改變時記一筆（D29：以前只記開機那一次，開到一半讀不到電池、被強制停車都看不出來）。
// 低電量／正常在門檻附近會一直跳，所以這兩種之間的切換最多 30 秒記一次；讀得到 ↔ 讀不到一定記
void logBatteryNotice() {
  if (!FEATURE_BATTERY_MONITOR) return;
  unsigned long now = millis();
  if (now < 1000) return;  // 平滑值剛開始還不準
  float v = batteryVolts();
  BatteryNotice n = v < BATTERY_ABSENT_V ? BatteryNotice::ABSENT
                    : batteryCritical()  ? BatteryNotice::CRITICAL
                    : batteryLow()       ? BatteryNotice::LOW_V
                                         : BatteryNotice::OK;
  if (n == lastBatteryNotice) return;
  bool important = n == BatteryNotice::ABSENT || n == BatteryNotice::CRITICAL ||
                   lastBatteryNotice == BatteryNotice::ABSENT || lastBatteryNotice == BatteryNotice::NONE;
  if (!important && now - lastBatteryNoticeMs < 30000) return;
  lastBatteryNotice = n;
  lastBatteryNoticeMs = now;
  switch (n) {
    case BatteryNotice::ABSENT:
      logEvent("battery", "電壓 %.2f V：讀不到馬達電池 → 馬達不會轉（只插 USB、電池開關沒開屬正常；開著的話檢查分壓線和 GND 共地）", v);
      break;
    case BatteryNotice::CRITICAL:
      logEvent("battery", "電壓 %.2f V 低於 %.1f V：停車保護電池", v, BATTERY_CRITICAL_V);
      break;
    case BatteryNotice::LOW_V:
      logEvent("battery", "電壓 %.2f V 低於 %.1f V：低電量提醒", v, BATTERY_LOW_V);
      break;
    default:
      logEvent("battery", "電壓 %.2f V：正常", v);
      break;
  }
}

// 三顆超音波都很久沒收到回音（D29）：防撞輔助、自動避障都等於沒作用，記 LOG 提醒
void logSonarSilence() {
  bool silent = sonarAllSilentMs() > SONAR_SILENT_WARN_MS;
  if (silent && !sonarSilentLogged) {
    logEvent("sonar", "三顆超音波 %lu 秒都沒收到回音：防撞沒作用！檢查超音波 5V（吃 L298N 的 5V，電池開關要開）和 GND 共地",
             sonarAllSilentMs() / 1000);
  } else if (!silent && sonarSilentLogged) {
    logEvent("sonar", "超音波恢復收到回音");
  }
  sonarSilentLogged = silent;
}

void logSnapshotIfDue(const GamepadState& gp, int leftCm, int centerCm, int rightCm, int leftPct, int rightPct) {
  unsigned long now = millis();
  unsigned long interval = gp.connected ? LOG_SNAPSHOT_DRIVE_MS : LOG_SNAPSHOT_IDLE_MS;
  unsigned long elapsed = now - lastSnapshotMs;
  if (elapsed < interval) return;
  lastSnapshotMs = now;
  // hz = 遙控每秒送來幾次新資料（手把太低代表藍牙不穩；手機約 20 次）；lp = 這段時間內 loop 最久跑了幾 ms
  // ph = 手機狀態（off／wifi／view／wait／lost／ok，見 phone.h）
  // ne = 左前／正前／右前 這段時間各有幾次沒收到回波（正前約 16 次／秒、左右前約 8 次／秒；很高 = 回音常彈開或模組不良）
  // esc = 開機以來自動模式因為在同一區打轉而脫困幾次（D20 行為記憶）
  // gh = 各顆被擋掉的假回音次數（突然變近、下一次沒證實；很高 = 超音波歪了照到輪子／地板，或互相干擾）
  // rb = 這段時間送了幾次震動給手把；fw = 這段時間單次寫 Flash 最久幾 ms（D21：找手把資料停住的原因）
  // ut = 快速掉頭的階段（-／SETTLE／BACKUP／SPIN／FINISH，D27）
  // jb = 手把電量 %（-1 = 沒手把或不知道，D28）
  // pg = 這段時間手機兩筆搖桿值之間最久隔幾 ms（D35；正常 50～100，> PHONE_CONTROL_TIMEOUT_MS 就會失聯停車；只在手機遙控時有意義）
  // rs = 手機在熱點上的訊號 dBm（D38；WiFi 模式才有，0 = 沒手機）：> -50 很好、-50～-65 普通、< -70 容易斷
  // vmin = 這段時間電池最低瞬間電壓（每 2 ms 量一次；0 = 沒接電池）；pw = 馬達 PWM 最低被壓到幾 %（D26 供電保護）
  BatteryPowerStats power = batteryTakePowerStats();
  if (power.sagEpisodes != lastSagEpisodes) {
    logEvent("power", "電池瞬間掉到 %.2f V（門檻 %.1f V）：馬達 PWM 暫時壓到 %d%%（開機以來第 %lu 次）", power.minVolts,
             POWER_SAG_V, power.minScalePct, power.sagEpisodes);
    lastSagEpisodes = power.sagEpisodes;
  }
  unsigned long padCount = gamepadTakeUpdateCount();
  unsigned long phoneCount = phoneTakeUpdateCount();
  unsigned long hz = (gamepadPresent() ? padCount : phoneCount) * 1000 / max(elapsed, 1UL);
  logSnapshot("pad=%d c=%s m=%s a=%s T=%d S=%d zr=%d o=%d/%d d=%d/%d/%d b=%.2f hz=%lu lp=%lu ph=%s ne=%lu/%lu/%lu gh=%lu/%lu/%lu esc=%lu rb=%lu fw=%lu vmin=%.2f pw=%d ut=%s jb=%d hl=%d pg=%lu rs=%d",
              gp.connected,
              inputName(), mode == DriveMode::AUTO ? "AUTO" : "MAN", autopilotStateName(), gp.throttle, gp.steer,
              gp.boost, leftPct, rightPct, leftCm, centerCm, rightCm, batteryVolts(), hz, maxLoopUs / 1000,
              phoneStatusName(), sonarTakeDropouts(SONAR_LEFT), sonarTakeDropouts(SONAR_CENTER),
              sonarTakeDropouts(SONAR_RIGHT), sonarTakeGhosts(SONAR_LEFT), sonarTakeGhosts(SONAR_CENTER),
              sonarTakeGhosts(SONAR_RIGHT), autopilotEscapeCount(), gamepadTakeRumbleCount(), logTakeMaxFlashWriteMs(),
              power.minVolts, power.minScalePct, uturnPhaseName(), gamepadBatteryPct(), extrasHeadlightOn(),
              phoneTakeMaxGapMs(), phoneRssi());
  maxLoopUs = 0;
}

// 每 PHONE_STATUS_MS 送一次車子狀態給手機網頁（JSON）
void sendPhoneStatus(const GamepadState& gp, int leftCm, int centerCm, int rightCm, int cmdLeftPct, int cmdRightPct,
                     int leftPct, int rightPct) {
  if (!phoneStatusDue()) return;
  char json[400];
  snprintf(json, sizeof(json),
           "{\"src\":\"%s\",\"pad\":%d,\"ph\":\"%s\",\"go\":%d,\"mode\":\"%s\",\"auto\":\"%s\",\"T\":%d,\"S\":%d,"
           "\"bo\":%d,\"dl\":%d,\"dc\":%d,\"dr\":%d,\"cl\":%d,\"cr\":%d,\"ol\":%d,\"or\":%d,\"bat\":%.2f,"
           "\"low\":%d,\"crit\":%d,\"as\":%d,\"ut\":\"%s\",\"hl\":%d,\"rl\":%d}",
           inputName(), gamepadPresent(), phoneStatusName(), gp.connected, mode == DriveMode::AUTO ? "AUTO" : "MAN",
           autopilotStateName(), gp.throttle, gp.steer, gp.boost, leftCm, centerCm, rightCm, cmdLeftPct, cmdRightPct,
           leftPct, rightPct, batteryVolts(), batteryLow(), batteryCritical(), prevAssistBlock, uturnPhaseName(),
           extrasHeadlightOn(), extrasReverseLightOn());
  phoneSendStatus(json);
}

void loop() {
  unsigned long loopStartUs = micros();
  gamepadUpdate();
  if (gamepadNeedsRestart()) {
    // 手把資料停住、斷開也沒回應（藍牙卡住，D21）：停車、把 LOG 寫進 Flash，再重開機恢復
    motorsStop();
    logFlushAll();
    Serial.flush();
    phonePrepareRestart();  // D25：不關 WiFi 直接重開（關 WiFi 會當機）
    ESP.restart();
  }
  radioUpdate();  // 長按模式按鈕 → 切換藍牙／WiFi 並重開機（D30）
  // 手把連著時不寫 Flash LOG（D22）：寫 Flash 會讓藍牙收資料出問題（Joy-Con 卡住、當機）。
  // 手機遙控中也不寫（D35）：寫一次卡 70～260 ms，期間 WiFi 也收不到手機的指令 → 失聯停車；
  // 手機遙控時即時 LOG 本來就在手機網頁上，可以從網頁下載
  logSetFlashAllowed(!gamepadPresent() && !phoneControlling());
  phoneUpdate();  // 藍牙模式沒開 WiFi，什麼都不做
  sonarUpdate();
  batteryUpdate();

  const GamepadState& gp = currentInput();
  int leftCm = sonarCm(SONAR_LEFT);
  int centerCm = sonarCm(SONAR_CENTER);
  int rightCm = sonarCm(SONAR_RIGHT);
  int leftPct = 0;
  int rightPct = 0;
  int cmdLeftPct = 0;   // 電池保護覆寫之前的速度指令（除錯用：只插 USB 時看得到車子「本來要怎麼走」）
  int cmdRightPct = 0;

  if (!gp.connected || logDumping()) {
    // 斷線保護：手把、手機都不能開（斷線、失聯、還沒回中）就一律停車，回到手動模式
    // （把 LOG 送到電腦的期間也停車）
    if (mode == DriveMode::AUTO) logEvent("mode", "手動（遙控斷線或正在送 LOG）");
    uturnCancel(logDumping() ? "正在送 LOG" : "遙控斷線");
    mode = DriveMode::MANUAL;
    prevAssistBlock = false;
    motorsStop();
    rampReset();
    extrasOff();
    updateSpeedEstimate(0, 0, false);
  } else {
    if (gp.modeTogglePressed) {
      uturnCancel("切換模式");
      mode = (mode == DriveMode::MANUAL) ? DriveMode::AUTO : DriveMode::MANUAL;
      autopilotReset();
      prevAutoState = autopilotState();
      logEvent("mode", "%s", mode == DriveMode::AUTO ? "自動避障" : "手動");
    }

    if (gp.uTurnPressed) onUTurnPressed(gp, leftCm, centerCm, rightCm);

    bool brake = false;
    if (mode == DriveMode::MANUAL) {
      // 掉頭中由 uturn 控制輪子（搖桿暫時不理會）；掉頭結束的那一圈就接回搖桿（不用回中）
      bool turning = uturnActive() && uturnStep(leftPct, rightPct, brake);
      if (turning) {
        prevAssistBlock = false;  // 原地轉不會往前衝，不套用「禁止前進」
        // 頂住障礙物時一樣限制輸出（D26）：倒退後還是很近，原地轉輪子容易卡住 → 電流暴增
        if (min(centerCm, min(leftCm, rightCm)) < ASSIST_NEAR_CM) {
          leftPct = constrain(leftPct, -ASSIST_NEAR_CAP_PCT, ASSIST_NEAR_CAP_PCT);
          rightPct = constrain(rightPct, -ASSIST_NEAR_CAP_PCT, ASSIST_NEAR_CAP_PCT);
        }
      } else {
        brake = manualDrive(gp, leftCm, centerCm, rightCm, leftPct, rightPct);
      }
    } else {
      autopilotStep(leftCm, centerCm, rightCm, leftPct, rightPct);
      if (autopilotState() != prevAutoState) {
        prevAutoState = autopilotState();
        logEvent("auto", "%s（左前／正前／右前 %d／%d／%d cm）", autopilotStateName(), leftCm, centerCm, rightCm);
      }
    }

    cmdLeftPct = leftPct;
    cmdRightPct = rightPct;

    if (batteryCritical()) {
      // LG MJ1 沒有保護板，電壓太低一定要停車，避免電池過度放電。
      // 讀不到電池（< BATTERY_ABSENT_V）也一樣不能開：量不到電壓就保護不了電池
      bool overriding = leftPct != 0 || rightPct != 0;
      if (overriding && !batteryStopLogged) {
        logEvent("battery", "電池保護擋住駕駛：讀值 %.2f V（%s），馬達輸出強制 0", batteryVolts(),
                 batteryVolts() < BATTERY_ABSENT_V ? "讀不到電池：電池開關、分壓線、GND 共地" : "電池太低，請充電");
      }
      batteryStopLogged = batteryStopLogged || overriding;
      leftPct = rightPct = 0;
      rumble(RUMBLE_WARN_MS);
    } else {
      batteryStopLogged = false;
      if (batteryLow()) rumble(RUMBLE_WARN_MS);
    }

    if (brake) {
      motorsBrake();  // 防撞輔助剛擋下前進：短路煞車，比滑行停得快
      rampReset();
    } else {
      rampOutput(leftPct, rightPct);  // 軟啟動、反轉先停一下（D26）
      motorsSetPercent(leftPct, rightPct);
    }
    updateSpeedEstimate(leftPct, rightPct, brake);
    extrasUpdate(gp.lightTogglePressed, gp.hornHeld, leftPct, rightPct);  // 大燈切換、倒車燈自動（D34）
  }

  logBatteryNotice();
  logSonarSilence();
  logSnapshotIfDue(gp, leftCm, centerCm, rightCm, leftPct, rightPct);
  sendPhoneStatus(gp, leftCm, centerCm, rightCm, cmdLeftPct, cmdRightPct, leftPct, rightPct);

  unsigned long now = millis();
  bool quiet = logDumping();  // 送 LOG 的期間不印其他東西，不然會混進下載的 LOG
#if DEBUG_SERIAL
  if (!quiet && now - lastDebugMs >= DEBUG_SERIAL_MS) {
    lastDebugMs = now;
    // T／S 是歸零、死區之後的搖桿值（-512～512），只插 USB 時電池保護會讓 out 一直是 0，看 T／S 就好
    Serial.printf("pad=%d(%s) mode=%s auto=%s | T=%4d S=%4d%s | L=%3d C=%3d R=%3d cm | out L=%4d R=%4d %% | bat=%.2fV\n",
                  gp.connected, inputName(), mode == DriveMode::AUTO ? "AUTO" : "MAN", autopilotStateName(), gp.throttle,
                  gp.steer, gp.boost ? " ZR" : "", leftCm, centerCm, rightCm, leftPct, rightPct, batteryVolts());
  }
#endif

#if DEBUG_STREAM
  // 給 tools/gamepad_monitor.html 讀的機器格式：「GP」開頭、空白分隔的 key=value，欄位說明見 docs/software.md
  if (!quiet && now - lastStreamMs >= DEBUG_STREAM_MS) {
    lastStreamMs = now;
    Serial.printf("GP pad=%d jl=%d jr=%d pro=%d mode=%s auto=%s T=%d S=%d zr=%d a=%d b=%d plus=%d x=%d ut=%s "
                  "cl=%d cr=%d ol=%d or=%d dl=%d dc=%d dr=%d bat=%.2f low=%d crit=%d ph=%s\n",
                  gp.connected, gamepadSlotStatus(PAD_SLOT_LEFT), gamepadSlotStatus(PAD_SLOT_RIGHT),
                  gamepadSlotStatus(PAD_SLOT_PRO), mode == DriveMode::AUTO ? "AUTO" : "MAN", autopilotStateName(),
                  gp.throttle, gp.steer, gp.boost, gp.hornHeld, gp.lightHeld, gp.plusHeld, gp.uTurnHeld, uturnPhaseName(), cmdLeftPct, cmdRightPct,
                  leftPct, rightPct, leftCm, centerCm, rightCm, batteryVolts(), batteryLow(), batteryCritical(),
                  phoneStatusName());
  }
#endif

  logUpdate(leftPct == 0 && rightPct == 0);

  unsigned long loopUs = micros() - loopStartUs;
  if (loopUs > maxLoopUs) maxLoopUs = loopUs;
  delay(1);  // 讓出 CPU 給 Bluepad32 和系統任務，避免看門狗重開機
}
