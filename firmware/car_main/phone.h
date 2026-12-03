// phone.h — 手機遙控：ESP32 開 WiFi 熱點，手機瀏覽器打開內建網頁當搖桿，並即時看 LOG（見 docs/decisions.md D18）
//
// 用法：手機連上 WiFi「manhengwuli-car」（密碼 170170170，在 config.h 改），瀏覽器開 http://192.168.4.1
//   - 網頁一打開就能看即時 LOG 和車子狀態；按「開始遙控」才會開車
//   - 單一浮動搖桿：在搖桿區任何位置按下就是中心，上下 = 油門、左右 = 轉向（和單支 Joy-Con 一樣，一根拇指操作）
//
// 安全設計：
//   - 和手把分開（D30）：只有 WiFi 模式（radio.h，長按車上的模式按鈕切換）才開熱點，這時不接受手把；
//     藍牙模式完全不開 WiFi。熱點開了就不關（D24：執行中關 WiFi 會當機），切換模式一律重開機
//   - 遙控中每 PHONE_CONTROL_INTERVAL_MS 送一次搖桿值，超過 PHONE_CONTROL_TIMEOUT_MS 沒收到就停車；
//     恢復後要先放開搖桿（回中）才能繼續開
//   - 熱點最多只讓一支手機連；重新載入網頁會先停車
//   - 送資料給手機一律不等待（排隊送不出去就丟掉），網路卡住也不會卡住 loop
#pragma once

#include "gamepad.h"  // 共用 GamepadState

void phoneBegin();

// 每次 loop 呼叫一次；沒呼叫過 phoneBegin()（藍牙模式）就什麼都不做
void phoneUpdate();

// 程式要求重開機（ESP.restart()）前一定要呼叫（D25）：跳過 esp_restart() 裡的關 WiFi
// （藍牙開著時關 WiFi 會當機）
void phonePrepareRestart();

// 手機正在遙控（按了「開始遙控」）
bool phoneControlling();

// 手機的搖桿狀態，格式和手把相同；connected = false 時主程式會停車
const GamepadState& phoneState();

// 給 LOG 用的狀態簡稱："off" WiFi 關、"wifi" 熱點開著但沒手機、"view" 手機只看、
// "wait" 遙控中等搖桿回中、"lost" 遙控中但失聯、"ok" 遙控中
const char* phoneStatusName();

// 從上次呼叫到現在，手機送來幾次搖桿值（給 LOG 算每秒更新次數）
unsigned long phoneTakeUpdateCount();

// 這段時間（上次呼叫以來）兩筆手機搖桿值之間最久隔幾 ms，呼叫後歸零（快照 pg=，D35；正常約 50～100）
unsigned long phoneTakeMaxGapMs();

// 手機在熱點上的訊號強度 dBm（0 = 沒有手機或藍牙模式）。快照 rs=（D38）：比較殼蓋著／打開、ESP32 擺放
int phoneRssi();

// 讓手機震動（Android 才會震；iPhone 只有畫面閃紅框）；內建冷卻時間 RUMBLE_COOLDOWN_MS
void phoneRumble(int durationMs);

// 該送狀態給手機了（有手機連著，且距離上次超過 PHONE_STATUS_MS）
bool phoneStatusDue();

// 送一筆車子狀態給手機（JSON 字串）
void phoneSendStatus(const char* json);
