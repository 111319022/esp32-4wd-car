// logger.h — 事件與狀態 LOG：存在 ESP32 的 Flash（LittleFS），事後插 USB 下載（見 docs/decisions.md D16）
//
// - 每一行開頭是「#開機次數 開機後秒數」，例如「#12 83.415 E [gamepad] 右 Joy-Con 斷線，停車」
//   E = 事件（也會印到序列埠）、S = 狀態快照（只存 LOG，不印）
// - 寫 Flash 會讓程式卡住數 ms～數十 ms，所以先存在 RAM，等車子停住 LOG_FLUSH_STOPPED_MS 才寫入；
//   行駛中暫存快滿（LOG_FORCE_FLUSH_BYTES）才分段寫入。斷電前還沒寫入的那幾秒會不見。
// - 手把連著時完全不寫 Flash（D22，logSetFlashAllowed）：要保留這次的 LOG，先關手把（斷線）再關電源。
// - RAM 暫存放在重開機不清除的記憶體（D24）：PANIC、看門狗、程式重開機後，下次開機會先把上一次還沒寫的部分
//   補寫進 Flash（排在新的「開機」那行之前）。BROWNOUT 不一定保得住；直接關電源一定會不見。
// - 兩個檔案輪流用：/log.txt 超過 LOG_FILE_MAX_BYTES 就改名成 /log_old.txt（舊的刪掉），再開新檔
//
// 序列埠指令（115200，結尾換行；tools/gamepad_monitor.html 的按鈕就是送這些）：
//   log dump   把整份 LOG 送到電腦（送的期間車子強制停車）
//   log clear  清除 LOG
//   log info   顯示 LOG 大小
//   log reboot 測試用：不寫 Flash 直接重開機，確認下次開機會補回 RAM 暫存（D24）
#pragma once

#include <stddef.h>

// 在 setup() 裡、Serial.begin() 與 motorsBegin() 之後呼叫：掛載 Flash、記下開機原因。
// ramBytes = RAM 暫存大小（藍牙模式 LOG_RAM_BUFFER_BYTES、WiFi 模式 LOG_RAM_BUFFER_BYTES_WIFI，D33）
void logBegin(size_t ramBytes);

// 記一筆事件：印到序列埠（「[tag] 訊息」，和以前的 Serial.printf 一樣），同時存進 LOG
void logEvent(const char* tag, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

// 記一行狀態快照：只存進 LOG，不印到序列埠
void logSnapshot(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// 每次 loop 呼叫一次：處理序列埠指令、停車時寫入 Flash、分段把 LOG 送到電腦
// vehicleStopped：左右輪輸出都是 0
void logUpdate(bool vehicleStopped);

// 正在把 LOG 送到電腦：主程式要停車，並暫停其他序列埠輸出（不然會混進 LOG 裡）
bool logDumping();

// 可不可以寫 Flash（D22）：手把連著時設成 false。寫 Flash 時整顆 ESP32 的快取會暫停，
// 實測和藍牙收手把資料同時發生會讓 Joy-Con 資料停住，甚至當機（PANIC）。不能寫時 LOG 留在 RAM，
// 滿了就丟最舊的；手把斷線、車子停住 LOG_FLUSH_STOPPED_MS 後才寫進 Flash。log dump 不受影響
void logSetFlashAllowed(bool allowed);

// 把 RAM 暫存全部寫進 Flash（會卡住數十～數百 ms）：只在重開機前、車子已經停住時用
void logFlushAll();

// 上一次寫 Flash 是多久以前、花了多久（ms）；還沒寫過回傳 false（給失聯 LOG 對照用，D21）
bool logLastFlashWrite(unsigned long& agoMs, unsigned long& durationMs);

// 從上次呼叫到現在，單次寫 Flash 最久花了幾 ms（給快照的 fw= 欄位）
unsigned long logTakeMaxFlashWriteMs();

// 每記一行（事件或快照）就呼叫一次，給手機網頁即時顯示（phone.cpp 註冊）
// line 的格式和 Flash LOG 相同，不含換行；不論 FEATURE_FLASH_LOG 有沒有開都會通知
typedef void (*LogListener)(const char* line);
void logSetListener(LogListener fn);

// 不是「log」開頭的序列埠指令交給這個函式處理（已去掉前後空白、轉小寫）；例如主程式的「uturn 650」（D27）
typedef void (*CommandHandler)(const char* line);
void logSetCommandHandler(CommandHandler fn);
