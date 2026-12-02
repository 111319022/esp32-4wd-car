// phone.h — 手機遙控：ESP32 開 WiFi 熱點，手機瀏覽器打開內建網頁當搖桿，並即時看 LOG（見 docs/decisions.md D18）
//
// 用法：手機連上 WiFi「manhengwuli-car」（密碼 170170170，在 config.h 改），瀏覽器開 http://192.168.4.1
//   - 網頁一打開就能看即時 LOG 和車子狀態；按「開始遙控」才會開車
//   - 單一浮動搖桿：在搖桿區任何位置按下就是中心，上下 = 油門、左右 = 轉向（和單支 Joy-Con 一樣，一根拇指操作）
//
// 安全設計：
//   - 和手把互斥（延續 D15「一次只用一支」）：手把在線時手機只能看 LOG，天線改成藍牙優先；
//     WiFi 熱點開機後一直開著，執行中不關（D24：關 WiFi 曾讓系統當機）；手機遙控中不接受手把連線
//   - 遙控中每 PHONE_CONTROL_INTERVAL_MS 送一次搖桿值，超過 PHONE_CONTROL_TIMEOUT_MS 沒收到就停車；
//     恢復後要先放開搖桿（回中）才能繼續開
//   - 熱點最多只讓一支手機連；重新載入網頁會先停車
//   - 送資料給手機一律不等待（排隊送不出去就丟掉），網路卡住也不會卡住 loop
#pragma once

#include "gamepad.h"  // 共用 GamepadState

void phoneBegin();

// 每次 loop 呼叫一次（在 gamepadUpdate() 之後）
void phoneUpdate();

// 主程式每圈告知手把在不在線：在線就讓手機只能看 LOG、天線藍牙優先；離線就恢復
void phoneSetGamepadPresent(bool present);

// 程式要求重開機（ESP.restart()）前一定要呼叫（D25）：跳過 esp_restart() 裡的關 WiFi
// （藍牙開著時關 WiFi 會當機）。keepGamepad = true：重開機後手機自動連回熱點也照樣接受手把重連
void phonePrepareRestart(bool keepGamepad);

// 手機正在遙控（按了「開始遙控」）：這段期間不接受手把連線
bool phoneControlling();

// 主程式要暫停搜尋手把：手機正在遙控，或有手機連在 WiFi 熱點上（不一定開了網頁）——
// 不然藍牙會佔用天線，iPhone 拿不到 IP、顯示「無法加入」（2026-12-01 實測，見 decisions.md D18）。
// 例外：這支手機連著的期間手把曾經連上過（手機在旁邊看 LOG），手把斷線後仍要能重新連（D24）
bool phoneBlocksGamepad();

// 手機的搖桿狀態，格式和手把相同；connected = false 時主程式會停車
const GamepadState& phoneState();

// 給 LOG 用的狀態簡稱："off" WiFi 關、"wifi" 熱點開著但沒手機、"view" 手機只看、
// "wait" 遙控中等搖桿回中、"lost" 遙控中但失聯、"ok" 遙控中
const char* phoneStatusName();

// 從上次呼叫到現在，手機送來幾次搖桿值（給 LOG 算每秒更新次數）
unsigned long phoneTakeUpdateCount();

// 讓手機震動（Android 才會震；iPhone 只有畫面閃紅框）；內建冷卻時間 RUMBLE_COOLDOWN_MS
void phoneRumble(int durationMs);

// 該送狀態給手機了（有手機連著，且距離上次超過 PHONE_STATUS_MS）
bool phoneStatusDue();

// 送一筆車子狀態給手機（JSON 字串）
void phoneSendStatus(const char* json);
