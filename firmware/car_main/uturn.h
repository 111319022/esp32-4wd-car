// uturn.h — 快速掉頭（D27）：手動模式按 X（手機「掉頭」）原地轉 180 度
//
// 流程（用 millis() 計時的狀態機，不會卡住 loop）：
//   SETTLE 先停穩（車子有在跑才需要；快的話先短路煞車）
//   BACKUP 任一顆超音波太近：先倒退一點（原地轉車角會掃一圈）
//   SPIN   原地轉 UTURN_SPIN_MS（依電池電壓補償）
//   FINISH 停一下，然後接回搖桿
// 沒有陀螺儀，角度靠計時；之後加 MPU6050 只要把 SPIN 的結束條件改成「轉滿 180 度」。
// 安全：遙控斷線、送 LOG、切換模式、再按一次 X → 主程式呼叫 uturnCancel()；
//       電池過低照樣由主程式把輸出蓋成 0，供電保護（D26 軟啟動、壓 PWM、頂住限制）也照樣作用
#pragma once

enum class UTurnPhase { IDLE, SETTLE, BACKUP, SPIN, FINISH };

// 開始掉頭。steerPct：按下時的轉向（%，正 = 右）；speedPct：估計車速（%）；
// brakeAllowed：可以短路煞車（主程式依 ASSIST_BRAKE_REARM_MS 判斷，開始煞車時要自己記下時間）；batteryV：電池電壓
void uturnStart(int steerPct, int leftCm, int centerCm, int rightCm, float speedPct, bool brakeAllowed, float batteryV);

// 每圈呼叫一次（掉頭中才呼叫）：算出這圈的左右輪輸出（%）；brake = true 這圈要短路煞車
// 回傳 false = 掉頭已經結束，這圈改回一般手動控制
bool uturnStep(int& leftPct, int& rightPct, bool& brake);

bool uturnActive();
void uturnCancel(const char* reason);
UTurnPhase uturnPhase();
const char* uturnPhaseName();  // "-"、"SETTLE"、"BACKUP"、"SPIN"、"FINISH"（給 LOG、手機）

// 校正用：目前的 180 度轉動時間（ms，7.4 V 時），序列埠「uturn <ms>」可以改（重開機回到 config.h 的值）
unsigned long uturnSpinMs();
void uturnSetSpinMs(unsigned long ms);
