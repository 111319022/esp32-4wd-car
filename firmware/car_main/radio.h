// radio.h — 無線模式：藍牙（手把）或 WiFi（手機），一次只開一種（D30）
//
// 藍牙和 WiFi 同時開會搶天線（手把延遲、iPhone 無法加入），執行中關 WiFi 還會當機（D24），
// 所以改成：開機時決定用哪一種，另一種完全不用。
//   - 藍牙模式（預設）：WiFi 熱點不開，只接受手把
//   - WiFi 模式：開熱點給手機遙控、看即時 LOG，不接受手把
// 切換：長按車上的模式按鈕 RADIO_BUTTON_HOLD_MS → 存進 NVS → 停車、寫 LOG、重開機進另一個模式。
// 板載 LED（PIN_STATUS_LED）：亮 = WiFi 模式、滅 = 藍牙模式；按住按鈕時快閃。
// 按鈕還沒裝（RADIO_BUTTON_INSTALLED = false）：一律藍牙模式，WiFi 完全不開。
#pragma once

enum class RadioMode { BLUETOOTH, WIFI };

// 開機時呼叫（在 gamepadBegin()、phoneBegin() 之前）：讀出上次選的模式
void radioBegin();

// 只讀出這次開機會用的模式、不記 LOG（logBegin() 之前用來決定 LOG 暫存大小，D33）
RadioMode radioStoredMode();

RadioMode radioMode();
const char* radioModeName();  // "BT" 或 "WIFI"（給 LOG 用）

// 每次 loop 呼叫：讀按鈕、更新 LED。長按成立就切換模式並重開機（不會回來）
void radioUpdate();

// 序列埠「radio bt」／「radio wifi」：切換到指定模式並重開機（已經是那個模式就只印訊息）
void radioSwitchTo(RadioMode mode, const char* why);
