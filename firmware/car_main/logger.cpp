#include "logger.h"

#include <Arduino.h>
#include <esp_attr.h>
#include <esp_system.h>
#include <stdarg.h>

#include "config.h"
#include "phone.h"

#if FEATURE_FLASH_LOG
#include <LittleFS.h>
#include <Preferences.h>
#endif

namespace {

constexpr size_t MSG_MAX = 200;  // 單筆訊息最多幾個字元（超過會被截斷）

bool dumping = false;
unsigned long bootId = 0;
LogListener listener = nullptr;
CommandHandler commandHandler = nullptr;

void record(char kind, const char* text);  // 定義在下面：組成一行、通知手機、存進 RAM 暫存

char cmd[40];
size_t cmdLen = 0;

const char* resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON:
      return "POWERON（開電源、按 EN 鍵或燒錄後重開）";
    case ESP_RST_EXT:
      return "EXT（外部重置腳）";
    case ESP_RST_SW:
      return "SW（程式要求重開機）";
    case ESP_RST_PANIC:
      return "PANIC（程式當機）";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      return "WDT（看門狗：程式卡住太久）";
    case ESP_RST_DEEPSLEEP:
      return "DEEPSLEEP（睡眠喚醒）";
    case ESP_RST_BROWNOUT:
      return "BROWNOUT（電壓不足：電池快沒電、接觸不良，或馬達啟動時 5V 掉下去）";
    default:
      return "UNKNOWN";
  }
}

#if FEATURE_FLASH_LOG

const char* const LOG_PATH = "/log.txt";
const char* const OLD_PATH = "/log_old.txt";

// 重開機後補回 RAM 暫存（D24）：ESP32 重開機（PANIC、看門狗、程式重開機）不會清 RAM，
// 而且每次開機 malloc 的順序一樣，暫存會拿到同一個位址。所以把「位址、長度、檢查碼」記在
// 重開機不清除的 noinit 變數裡（32 KB 暫存本身太大，放不進 noinit），下次開機位址相同、檢查碼對得上，
// 就把上一次還沒寫的內容補寫進 Flash。BROWNOUT 不一定保得住；關電源一定會清掉
struct KeepHeader {
  uint32_t magic;
  uint32_t bootId;  // 這份暫存是第幾次開機記的
  uint32_t addr;    // 暫存的位址
  uint32_t cap;
  uint32_t len;     // 暫存裡有幾個 bytes（都是完整的行）
  uint32_t sum;     // 暫存內容每個 byte 相加
  uint32_t check;   // 上面幾個欄位混在一起：檢查標頭有沒有壞
};
constexpr uint32_t KEEP_MAGIC = 0x4C4F4732;  // "LOG2"
__NOINIT_ATTR KeepHeader keep;

bool fsReady = false;
char* ram = nullptr;  // RAM 暫存：還沒寫進 Flash 的內容（都是完整的行）
size_t ramCap = 0;
size_t ramLen = 0;
uint32_t ramSum = 0;  // ram[0..ramLen) 每個 byte 相加（給重開機後檢查）
size_t curSize = 0;  // /log.txt 目前大小
unsigned long droppedBytes = 0;
bool eventPending = false;  // 暫存裡有事件（不是只有快照）：停車後要盡快寫入
bool prevStopped = false;
bool flashAllowed = true;  // false = 手把連著：不寫 Flash（D22）
unsigned long stoppedSinceMs = 0;
unsigned long lastFlushMs = 0;
// 寫 Flash 花多久（D21 除錯用：寫 Flash 時整顆 ESP32 的快取會暫停，懷疑會讓手把資料停住）
bool anyWrite = false;
unsigned long lastWriteEndMs = 0;
unsigned long lastWriteDurMs = 0;
unsigned long maxWriteMsWindow = 0;

enum class DumpStage { WAIT_STOP, OLD_FILE, CUR_FILE };
DumpStage dumpStage = DumpStage::WAIT_STOP;
File dumpFile;
size_t dumpSent = 0;

uint32_t keepCheck(const KeepHeader& h) {
  uint32_t c = h.magic;
  c = (c << 5 | c >> 27) ^ h.bootId;
  c = (c << 5 | c >> 27) ^ h.addr;
  c = (c << 5 | c >> 27) ^ h.cap;
  c = (c << 5 | c >> 27) ^ h.len;
  c = (c << 5 | c >> 27) ^ h.sum;
  return c;
}

uint32_t byteSum(const char* p, size_t n) {
  uint32_t s = 0;
  for (size_t i = 0; i < n; i++) s += static_cast<uint8_t>(p[i]);
  return s;
}

// 暫存內容改完後呼叫：更新 noinit 標頭，重開機後才知道暫存裡有多少
void syncKeep() {
  keep.len = ramLen;
  keep.sum = ramSum;
  keep.check = keepCheck(keep);
}

// 改暫存內容（搬移）之前呼叫：中途當機的話，下次開機標頭對不上，就當作沒有暫存
void invalidateKeep() {
  keep.check = ~keepCheck(keep);
}

// 上一次開機留下的暫存能不能用：標頭吻合、位址一樣、長度合理、檢查碼對、最後是換行
bool keepValid() {
  if (keep.magic != KEEP_MAGIC || keep.check != keepCheck(keep)) return false;
  if (keep.addr != reinterpret_cast<uint32_t>(ram) || keep.cap != ramCap) return false;
  if (keep.len == 0 || keep.len > ramCap) return false;
  if (ram[keep.len - 1] != '\n') return false;
  return byteSum(ram, keep.len) == keep.sum;
}

// 把一行（含結尾換行）放進 RAM 暫存
void appendLine(const char* line, size_t n) {
  if (!ram) return;
  if (ramLen + n > ramCap) {
    if (n > ramCap) {
      droppedBytes += n;
      return;
    }
    // 暫存滿了（手把連著不寫 Flash、或一直沒停車）：丟掉最舊的幾行，留下最近的（出事前那幾秒最重要）
    size_t cut = ramLen + n - ramCap;
    while (cut < ramLen && ram[cut - 1] != '\n') cut++;
    invalidateKeep();
    ramSum -= byteSum(ram, cut);
    memmove(ram, ram + cut, ramLen - cut);
    ramLen -= cut;
    droppedBytes += cut;
  }
  memcpy(ram + ramLen, line, n);
  ramLen += n;
  ramSum += byteSum(line, n);
  syncKeep();
}

size_t fileSize(const char* path) {
  if (!LittleFS.exists(path)) return 0;
  File f = LittleFS.open(path, FILE_READ);
  size_t size = f ? f.size() : 0;
  f.close();
  return size;
}

// 把暫存最前面最多 maxBytes 寫進 Flash（只寫完整的行）。這裡會卡住數 ms～數十 ms
void flushChunk(size_t maxBytes) {
  if (!fsReady || ramLen == 0) return;
  size_t n = min(ramLen, maxBytes);
  if (n < ramLen) {
    while (n > 0 && ram[n - 1] != '\n') n--;
    if (n == 0) n = min(ramLen, maxBytes);
  }

  unsigned long startMs = millis();
  // 檔案太大就換新檔：舊的 /log_old.txt 刪掉，/log.txt 改名成 /log_old.txt
  if (curSize > 0 && curSize + n > LOG_FILE_MAX_BYTES) {
    LittleFS.remove(OLD_PATH);
    LittleFS.rename(LOG_PATH, OLD_PATH);
    curSize = 0;
  }

  File f = LittleFS.open(LOG_PATH, FILE_APPEND);
  if (!f) {
    if (!dumping) Serial.println("[log] 寫入 Flash 失敗：打不開 /log.txt");
    lastFlushMs = millis();
    return;
  }
  size_t written = f.write(reinterpret_cast<const uint8_t*>(ram), n);
  f.close();
  lastWriteEndMs = millis();
  lastWriteDurMs = lastWriteEndMs - startMs;
  if (lastWriteDurMs > maxWriteMsWindow) maxWriteMsWindow = lastWriteDurMs;
  anyWrite = true;
  if (written != n && !dumping) Serial.printf("[log] 寫入 Flash 不完整：%u／%u bytes\n", written, n);
  curSize += written;

  invalidateKeep();
  ramSum -= byteSum(ram, n);
  memmove(ram, ram + n, ramLen - n);
  ramLen -= n;
  syncKeep();
  lastFlushMs = millis();
  if (ramLen == 0) eventPending = false;

  if (droppedBytes > 0) {
    char note[80];
    snprintf(note, sizeof(note), "[log] RAM 暫存滿了，丟掉最舊的 %lu bytes（手把連太久）", droppedBytes);
    droppedBytes = 0;
    record('E', note);
    eventPending = true;
  }
}

void startDump() {
  if (dumping) return;
  if (!fsReady) {
    Serial.println("[log] Flash LOG 沒有掛載成功，沒有東西可以送");
    return;
  }
  // 先讓主程式停車（logDumping() 變成 true），等車子停住再把暫存寫進 Flash、開始送
  dumping = true;
  dumpStage = DumpStage::WAIT_STOP;
}

void finishDump() {
  dumpFile.close();
  dumpFile = File();
  Serial.printf("=== LOG DUMP END bytes=%u ===\n", dumpSent);
  dumping = false;
}

// 依序送出 /log_old.txt、/log.txt；一次最多送序列埠緩衝區放得下的量，不會卡住 loop
void pumpDump(bool vehicleStopped) {
  if (dumpStage == DumpStage::WAIT_STOP) {
    if (!vehicleStopped) return;
    flushChunk(ramCap);  // 暫存全部寫進 Flash（車子已經停了，卡一下沒關係）
    size_t total = fileSize(OLD_PATH) + curSize;
    Serial.printf("\n=== LOG DUMP BEGIN boot=%lu bytes=%u ===\n", bootId, total);
    dumpSent = 0;
    dumpStage = DumpStage::OLD_FILE;
    dumpFile = LittleFS.exists(OLD_PATH) ? LittleFS.open(OLD_PATH, FILE_READ) : File();
  }

  size_t budget = 2048;  // 每圈 loop 最多送這麼多
  while (budget > 0) {
    if (!dumpFile) {
      if (dumpStage == DumpStage::OLD_FILE) {
        dumpStage = DumpStage::CUR_FILE;
        dumpFile = LittleFS.exists(LOG_PATH) ? LittleFS.open(LOG_PATH, FILE_READ) : File();
        if (dumpFile) continue;
      }
      finishDump();
      return;
    }
    int room = Serial.availableForWrite();
    if (room < 64) return;  // 序列埠緩衝區滿了，下一圈再送
    uint8_t buf[256];
    size_t want = min(min((size_t)room, sizeof(buf)), budget);
    size_t got = dumpFile.read(buf, want);
    if (got == 0) {
      dumpFile.close();
      dumpFile = File();
      continue;
    }
    Serial.write(buf, got);
    dumpSent += got;
    budget -= got;
  }
}

void clearLog() {
  if (dumping) {
    Serial.println("[log] 正在送 LOG，不能清除");
    return;
  }
  if (fsReady) {
    LittleFS.remove(LOG_PATH);
    LittleFS.remove(OLD_PATH);
  }
  curSize = 0;
  ramLen = 0;
  ramSum = 0;
  syncKeep();
  droppedBytes = 0;
  eventPending = false;
  logEvent("log", "LOG 已清除");
}

void printInfo() {
  Serial.printf("[log] 開機 #%lu；Flash %s；log_old.txt %u B、log.txt %u B（每檔上限 %u B）；RAM 暫存 %u／%u B\n", bootId,
                fsReady ? "正常" : "沒有掛載", fsReady ? fileSize(OLD_PATH) : 0, curSize, LOG_FILE_MAX_BYTES, ramLen,
                ramCap);
}

#endif  // FEATURE_FLASH_LOG

// 組成「#開機次數 秒數 種類 內容」一行：通知手機網頁，並存進 RAM 暫存（之後寫 Flash）
void record(char kind, const char* text) {
  char line[MSG_MAX + 64];
  unsigned long ms = millis();
  int n = snprintf(line, sizeof(line), "#%lu %lu.%03lu %c %s", bootId, ms / 1000, ms % 1000, kind, text);
  if (n <= 0) return;
  if ((size_t)n > sizeof(line) - 2) n = sizeof(line) - 2;  // 太長就截斷，留位置給換行
  line[n] = '\0';
  if (listener) listener(line);
#if FEATURE_FLASH_LOG
  line[n] = '\n';
  appendLine(line, n + 1);
#endif
}

void handleCommand(char* line) {
  // 去掉前後空白、轉小寫
  while (*line == ' ') line++;
  size_t len = strlen(line);
  while (len > 0 && line[len - 1] == ' ') line[--len] = '\0';
  for (char* p = line; *p; p++) *p = tolower(*p);
  if (strncmp(line, "log", 3) != 0) {  // 不是給 LOG 的指令：交給主程式（例如 uturn）
    if (commandHandler) commandHandler(line);
    return;
  }

#if FEATURE_FLASH_LOG
  if (strcmp(line, "log dump") == 0) {
    startDump();
  } else if (strcmp(line, "log clear") == 0) {
    clearLog();
  } else if (strcmp(line, "log info") == 0) {
    printInfo();
  } else if (strcmp(line, "log reboot") == 0) {
    // 測試 D24：不寫 Flash 直接重開機，下次開機應該看到「補回第 #N 次開機…」
    logEvent("log", "log reboot：不寫 Flash 直接重開機（RAM 暫存 %u bytes）", ramLen);
    Serial.flush();
    phonePrepareRestart();  // D25：不關 WiFi 直接重開
    ESP.restart();
  } else {
    Serial.println("[log] 指令：log dump（送出 LOG）、log clear（清除）、log info（大小）、log reboot（測試：直接重開機）");
  }
#else
  Serial.println("[log] Flash LOG 沒有啟用（config.h 的 FEATURE_FLASH_LOG）");
#endif
}

void pollSerial() {
  while (Serial.available() > 0) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (cmdLen > 0) {
        cmd[cmdLen] = '\0';
        handleCommand(cmd);
        cmdLen = 0;
      }
    } else if (cmdLen < sizeof(cmd) - 1) {
      cmd[cmdLen++] = c;
    }
  }
}

}  // namespace

void logBegin(size_t ramBytes) {
#if FEATURE_FLASH_LOG
  // 一定要最先配置（每次開機同一個位址，D24；換無線模式時大小不同，那次重開機不補回，切換前已經寫進 Flash）
  ram = static_cast<char*>(malloc(ramBytes));
  ramCap = ram ? ramBytes : 0;

  // 上一次開機還沒寫進 Flash 的 LOG（D24）：不是開電源（RAM 內容是亂的）、而且檢查通過，才接著用
  esp_reset_reason_t reason = esp_reset_reason();
  size_t recovered = 0;
  unsigned long recoveredBoot = 0;
  if (ram && reason != ESP_RST_POWERON && keepValid()) {
    recovered = keep.len;
    recoveredBoot = keep.bootId;
    ramSum = keep.sum;
  }
  ramLen = recovered;

  Preferences prefs;
  if (prefs.begin("carlog", false)) {
    bootId = prefs.getULong("boot", 0) + 1;
    prefs.putULong("boot", bootId);
    prefs.end();
  }
  keep.magic = KEEP_MAGIC;
  keep.bootId = bootId;
  keep.addr = reinterpret_cast<uint32_t>(ram);
  keep.cap = ramCap;
  syncKeep();

  fsReady = LittleFS.begin(false);
  if (!fsReady) {
    Serial.println("[log] 第一次使用 Flash LOG（或內容壞掉），正在格式化，可能要等幾十秒...");
    fsReady = LittleFS.begin(true);
  }
  if (fsReady) curSize = fileSize(LOG_PATH);

  logEvent("log", "開機 #%lu，重開機原因：%s；Flash LOG %s，已用 %u KB；RAM 暫存 %u B；可用記憶體 %u B", bootId,
           resetReasonName(reason), fsReady ? "正常" : "掛載失敗（只印序列埠）",
           fsReady ? (fileSize(OLD_PATH) + curSize) / 1024 : 0, ramCap, ESP.getFreeHeap());
  if (recovered > 0) {
    logEvent("log", "補回第 #%lu 次開機重開前還沒寫進 Flash 的 LOG：%u bytes（在上面那行開機訊息之前）", recoveredBoot,
             recovered);
    // 開機時車子停著、手把還沒連，馬上寫進 Flash，免得又出事
    logFlushAll();
  } else if (reason != ESP_RST_POWERON) {
    logEvent("log", "上一次開機的 RAM 暫存沒有保住（或本來就是空的）");
  }
#else
  logEvent("log", "開機，重開機原因：%s（Flash LOG 未啟用）", resetReasonName(esp_reset_reason()));
#endif
}

void logEvent(const char* tag, const char* fmt, ...) {
  char msg[MSG_MAX];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  if (!dumping) Serial.printf("[%s] %s\n", tag, msg);
#if FEATURE_FLASH_LOG
  eventPending = true;
#endif
  char text[MSG_MAX + 24];
  snprintf(text, sizeof(text), "[%s] %s", tag, msg);
  record('E', text);
}

void logSnapshot(const char* fmt, ...) {
  char msg[MSG_MAX];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  record('S', msg);
}

void logSetListener(LogListener fn) {
  listener = fn;
}

void logSetCommandHandler(CommandHandler fn) {
  commandHandler = fn;
}

void logUpdate(bool vehicleStopped) {
  pollSerial();
#if FEATURE_FLASH_LOG
  if (dumping) {
    pumpDump(vehicleStopped);
    return;
  }

  unsigned long now = millis();
  // 手把連著時不寫 Flash（D22），手把斷線後也要再等 LOG_FLUSH_STOPPED_MS 才寫
  bool canWrite = vehicleStopped && flashAllowed;
  if (canWrite && !prevStopped) stoppedSinceMs = now;
  prevStopped = canWrite;
  if (ramLen == 0) return;

  bool stoppedLongEnough = canWrite && now - stoppedSinceMs >= LOG_FLUSH_STOPPED_MS;
  bool worthWriting = eventPending || ramLen >= LOG_FLUSH_MIN_BYTES || now - lastFlushMs >= LOG_FLUSH_MAX_WAIT_MS;
  // 強制寫入門檻不超過暫存的 3/4（WiFi 模式暫存只有 8 KB，D33）
  bool nearlyFull = ramLen >= min(LOG_FORCE_FLUSH_BYTES, ramCap * 3 / 4);
  if ((stoppedLongEnough && worthWriting) || (flashAllowed && nearlyFull)) {
    flushChunk(LOG_FLUSH_CHUNK_BYTES);
  }
#else
  (void)vehicleStopped;
#endif
}

bool logDumping() {
  return dumping;
}

void logSetFlashAllowed(bool allowed) {
#if FEATURE_FLASH_LOG
  flashAllowed = allowed;
#else
  (void)allowed;
#endif
}

void logFlushAll() {
#if FEATURE_FLASH_LOG
  if (dumping) return;
  while (fsReady && ramLen > 0) {
    size_t before = ramLen;
    flushChunk(LOG_FLUSH_CHUNK_BYTES * 4);
    if (ramLen >= before) break;  // 寫不進去：放棄，不要卡死
  }
#endif
}

bool logLastFlashWrite(unsigned long& agoMs, unsigned long& durationMs) {
#if FEATURE_FLASH_LOG
  if (!anyWrite) return false;
  agoMs = millis() - lastWriteEndMs;
  durationMs = lastWriteDurMs;
  return true;
#else
  (void)agoMs;
  (void)durationMs;
  return false;
#endif
}

unsigned long logTakeMaxFlashWriteMs() {
#if FEATURE_FLASH_LOG
  unsigned long v = maxWriteMsWindow;
  maxWriteMsWindow = 0;
  return v;
#else
  return 0;
#endif
}
