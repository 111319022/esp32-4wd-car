#include "phone.h"

#include <Arduino.h>

#include "config.h"
#include "logger.h"

#if FEATURE_PHONE

#include <WiFi.h>
#include <errno.h>
#include <esp_attr.h>
#include <esp_coexist.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>

#include "motors.h"
#include "phone_page.h"

// 網頁（80 埠）用自己寫的不等待 HTTP 傳送（D28：內建 WebServer 送網頁時手機沒在收，會卡住 loop 最多 10 秒）；即時資料用自己寫的極簡 WebSocket 伺服器（PHONE_WS_PORT），
// 不用另外安裝函式庫。WebSocket 只支援一個連線、單一訊框、每則訊息不超過 125 bytes（我們的訊息都很短）。
//
// 手機 → 車（文字訊息）：
//   c <油門> <轉向> <加速>   遙控中每 PHONE_CONTROL_INTERVAL_MS 一次，油門／轉向 -512～512，加速 0／1
//   m                        切換模式（手動／自動避障）
//   x                        停止遙控
//   p                        心跳（沒在遙控時每秒一次）
// 車 → 手機：
//   k <JSON>   連上時送一次設定（防撞距離、送指令間隔等）
//   l <一行>   LOG（事件 E 與狀態快照 S，格式和 Flash LOG 相同）
//   s <JSON>   車子狀態，每 PHONE_STATUS_MS 一次
//   v <ms>     震動
//   i <訊息>   提示訊息（例如「手機網路太慢，漏掉 LOG」）
//   a          收到搖桿值的回應（D35，網頁不用處理）：讓 TCP 的 ACK 立刻送回手機。
//              不回的話 ESP32 的 lwip 會把 ACK 延後最多 250 ms，iPhone（Nagle）在收到 ACK 前會把後面的
//              搖桿值憋著不送 → 指令一陣一陣到、常常超過失聯門檻

namespace {

enum class Conn { NONE, HANDSHAKE, OPEN };

char ssid[32];
bool wifiOn = false;  // 只有 WiFi 模式（D30）才會開；藍牙模式整個手機功能都不動

WiFiServer pageServer(80);
WiFiServer wsServer(PHONE_WS_PORT);
WiFiClient client;
Conn conn = Conn::NONE;
unsigned long connSinceMs = 0;
unsigned long lastRxMs = 0;

constexpr size_t RX_CAP = 1024;           // 夠放 WebSocket 握手的 HTTP 標頭
constexpr size_t MAX_PAYLOAD = 125;       // 手機送來的單則訊息上限
constexpr unsigned long HANDSHAKE_TIMEOUT_MS = 2000;
uint8_t rx[RX_CAP];
size_t rxLen = 0;
uint8_t tx[PHONE_TX_BUFFER_BYTES];
size_t txLen = 0;
unsigned long txDropped = 0;
char history[PHONE_LOG_HISTORY_BYTES];  // 最近的 LOG（每行以 '\n' 結尾），手機一連上就補送
size_t historyLen = 0;

// 遙控狀態
bool controlling = false;
bool waitNeutral = false;  // 開始遙控或失聯恢復後，要先收到搖桿回中才能開
bool stalled = false;      // 遙控中超過 PHONE_CONTROL_TIMEOUT_MS 沒收到搖桿值
unsigned long lastCtrlMs = 0;
unsigned long ctrlCount = 0;
unsigned long maxCtrlGapMs = 0;  // 這段時間兩筆搖桿值之間最久隔多久（快照 pg=，D35）
bool ackPending = false;          // 收到搖桿值，要回一個「a」讓 ACK 立刻送出（D35）
int cmdThrottle = 0;
int cmdSteer = 0;
bool cmdBoost = false;
bool cmdHorn = false;       // 手機「喇叭」鈕按住中（D31）
bool modePressed = false;
bool uTurnPressed = false;  // 網頁按了「掉頭」（D27）
bool lightPressed = false;  // 網頁按了「大燈」（D34）
GamepadState state;

unsigned long lastRumbleMs = 0;
unsigned long lastStatusMs = 0;
int stationCount = 0;  // 連在熱點上的手機數（每 STATION_POLL_MS 查一次）
unsigned long lastStationPollMs = 0;
constexpr unsigned long STATION_POLL_MS = 100;  // 手機一連上熱點就要盡快讓出天線（DHCP 要在幾秒內完成）

// ===== SHA-1 與 Base64：只用在 WebSocket 握手（RFC 6455），自己寫避免和開發板套件版本綁在一起 =====
uint32_t rol(uint32_t v, int n) {
  return (v << n) | (v >> (32 - n));
}

void sha1(const uint8_t* data, size_t len, uint8_t out[20]) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  uint64_t bitLen = (uint64_t)len * 8;
  size_t total = ((len + 8) / 64 + 1) * 64;  // 補位後的總長度：資料 + 0x80 + 0 + 8 bytes 長度
  for (size_t off = 0; off < total; off += 64) {
    uint8_t block[64];
    for (size_t i = 0; i < 64; i++) {
      size_t p = off + i;
      if (p < len) {
        block[i] = data[p];
      } else if (p == len) {
        block[i] = 0x80;
      } else if (p >= total - 8) {
        block[i] = (uint8_t)(bitLen >> (8 * (total - 1 - p)));
      } else {
        block[i] = 0;
      }
    }
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
      w[i] = (uint32_t)block[4 * i] << 24 | (uint32_t)block[4 * i + 1] << 16 | (uint32_t)block[4 * i + 2] << 8 |
             block[4 * i + 3];
    }
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) {
        f = (b & c) | (~b & d);
        k = 0x5A827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDC;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6;
      }
      uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = rol(b, 30);
      b = a;
      a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  }
  for (int i = 0; i < 5; i++) {
    out[4 * i] = h[i] >> 24;
    out[4 * i + 1] = h[i] >> 16;
    out[4 * i + 2] = h[i] >> 8;
    out[4 * i + 3] = h[i];
  }
}

void base64(const uint8_t* data, size_t len, char* out) {
  static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t o = 0;
  for (size_t i = 0; i < len; i += 3) {
    uint32_t v = (uint32_t)data[i] << 16;
    if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
    if (i + 2 < len) v |= data[i + 2];
    out[o++] = T[(v >> 18) & 63];
    out[o++] = T[(v >> 12) & 63];
    out[o++] = i + 1 < len ? T[(v >> 6) & 63] : '=';
    out[o++] = i + 2 < len ? T[v & 63] : '=';
  }
  out[o] = '\0';
}

// ===== 傳送：先排進 tx，再用不等待的 send() 慢慢送，網路卡住也不會卡住 loop =====
bool queueRaw(const void* data, size_t len) {
  if (txLen + len > sizeof(tx)) {
    txDropped += len;
    return false;
  }
  memcpy(tx + txLen, data, len);
  txLen += len;
  return true;
}

// 排一個文字訊框（伺服器送出的訊框不加遮罩）
bool queueText(const char* text, size_t len) {
  if (conn != Conn::OPEN) return false;
  uint8_t hdr[4];
  size_t hdrLen;
  hdr[0] = 0x81;  // FIN + 文字
  if (len <= 125) {
    hdr[1] = len;
    hdrLen = 2;
  } else {
    hdr[1] = 126;
    hdr[2] = len >> 8;
    hdr[3] = len & 0xFF;
    hdrLen = 4;
  }
  if (txLen + hdrLen + len > sizeof(tx)) {
    txDropped += hdrLen + len;
    return false;
  }
  queueRaw(hdr, hdrLen);
  queueRaw(text, len);
  return true;
}

bool queueText(const char* text) {
  return queueText(text, strlen(text));
}

// 送「<類型> <內容>」
bool queueMessage(char type, const char* body) {
  char buf[MAX_PAYLOAD + 300];
  int n = snprintf(buf, sizeof(buf), "%c %s", type, body);
  if (n <= 0) return false;
  return queueText(buf, min((size_t)n, sizeof(buf) - 1));
}

// ===== 遙控 =====
void releaseControl(const char* why) {
  if (!controlling) return;
  controlling = false;
  waitNeutral = false;
  stalled = false;
  cmdThrottle = cmdSteer = 0;
  cmdBoost = false;
  cmdHorn = false;
  logEvent("phone", "手機停止遙控（%s）", why);
}

void dropClient(const char* why) {
  if (conn == Conn::NONE) return;
  bool wasOpen = conn == Conn::OPEN;
  client.stop();
  conn = Conn::NONE;
  rxLen = 0;
  txLen = 0;
  releaseControl(why);
  if (wasOpen) {
    logEvent("phone", "手機斷線（%s）", why);
  } else {
    logEvent("phone", "WebSocket 沒連成（%s）", why);  // D33：以前握手失敗不記，看不出網頁有沒有載完、有沒有試著連
  }
}

void onControl(int throttle, int steer, bool boost, bool horn) {
  unsigned long now = millis();
  unsigned long gap = now - lastCtrlMs;
  if (controlling && gap > maxCtrlGapMs) maxCtrlGapMs = gap;
  ctrlCount++;
  lastCtrlMs = now;
  ackPending = true;
  cmdThrottle = constrain(throttle, -512, 512);
  cmdSteer = constrain(steer, -512, 512);
  cmdBoost = boost;
  cmdHorn = horn;
  if (!controlling) {
    controlling = true;
    waitNeutral = true;
    stalled = false;
    logEvent("phone", "手機開始遙控：搖桿放開（回中）後就能開車");
  }
  if (stalled) {
    stalled = false;
    if (gap < PHONE_RESUME_NO_CENTER_MS) {
      // D35：只是 WiFi 卡一下（手指還在搖桿上），直接接著開；以前一律要回中，每卡一次就要放開搖桿重來
      logEvent("phone", "手機恢復送指令（中斷 %lu ms），直接接著開", gap);
    } else {
      waitNeutral = true;
      logEvent("phone", "手機恢復送指令（中斷 %lu ms）；搖桿放開（回中）後才能繼續開", gap);
    }
  }
  if (waitNeutral && cmdThrottle == 0 && cmdSteer == 0) {
    waitNeutral = false;
    logEvent("phone", "手機搖桿已回中，可以開車");
  }
}

void onMessage(char* msg, size_t len) {
  msg[len] = '\0';
  lastRxMs = millis();
  switch (msg[0]) {
    case 'c': {
      // 「c 油門 轉向 加速 喇叭」；舊網頁沒有喇叭欄位也能用（當作沒按）
      int t = 0, s = 0, b = 0, h = 0;
      if (sscanf(msg + 1, "%d %d %d %d", &t, &s, &b, &h) >= 3) onControl(t, s, b != 0, h != 0);
      break;
    }
    case 'm':
      if (controlling && !stalled && !waitNeutral) modePressed = true;
      break;
    case 'u':
      if (controlling && !stalled && !waitNeutral) uTurnPressed = true;
      break;
    case 'l':
      if (controlling && !stalled && !waitNeutral) lightPressed = true;  // 大燈開／關（D34）
      break;
    case 'x':
      releaseControl("手機按了停止");
      break;
    default:  // 'p' 心跳：只更新 lastRxMs
      break;
  }
}

// ===== WebSocket 握手 =====
void sendHello() {
  char buf[200];
  snprintf(buf, sizeof(buf), "{\"stop\":%d,\"side\":%d,\"iv\":%lu,\"to\":%lu,\"ssid\":\"%s\"}", ASSIST_STOP_CM,
           ASSIST_WARN_SIDE_CM, PHONE_CONTROL_INTERVAL_MS, PHONE_CONTROL_TIMEOUT_MS, ssid);
  queueMessage('k', buf);
  // 補送最近的 LOG
  size_t start = 0;
  for (size_t i = 0; i < historyLen; i++) {
    if (history[i] != '\n') continue;
    char line[MAX_PAYLOAD + 300];
    size_t n = min(i - start, sizeof(line) - 1);
    memcpy(line, history + start, n);
    line[n] = '\0';
    queueMessage('l', line);
    start = i + 1;
  }
}

void handleHandshake() {
  rx[min(rxLen, RX_CAP - 1)] = '\0';
  char* end = strstr(reinterpret_cast<char*>(rx), "\r\n\r\n");
  if (!end) {
    if (rxLen >= RX_CAP - 1) dropClient("握手資料太長");
    return;
  }
  *end = '\0';
  char* key = nullptr;
  for (char* line = reinterpret_cast<char*>(rx); line && *line;) {
    char* next = strstr(line, "\r\n");
    if (next) *next = '\0';
    if (strncasecmp(line, "Sec-WebSocket-Key:", 18) == 0) {
      key = line + 18;
      while (*key == ' ') key++;
    }
    line = next ? next + 2 : nullptr;
  }
  if (!key || strlen(key) > 40) {
    dropClient("不是 WebSocket 連線");
    return;
  }
  char joined[80];
  snprintf(joined, sizeof(joined), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
  uint8_t digest[20];
  sha1(reinterpret_cast<const uint8_t*>(joined), strlen(joined), digest);
  char accept[32];
  base64(digest, sizeof(digest), accept);

  char resp[200];
  int n = snprintf(resp, sizeof(resp),
                   "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Accept: %s\r\n\r\n",
                   accept);
  rxLen = 0;
  txLen = 0;
  queueRaw(resp, n);
  conn = Conn::OPEN;
  lastRxMs = millis();
  logEvent("phone", "手機已連線（%s）：可以看即時 LOG；按「開始遙控」才會開車", client.remoteIP().toString().c_str());
  sendHello();
}

// ===== WebSocket 訊框（手機送來的一定有遮罩）=====
void parseFrames() {
  while (conn == Conn::OPEN && rxLen >= 2) {
    uint8_t opcode = rx[0] & 0x0F;
    bool masked = rx[1] & 0x80;
    size_t len = rx[1] & 0x7F;
    size_t hdr = 2;
    if (len == 126) {
      if (rxLen < 4) return;
      len = (size_t)rx[2] << 8 | rx[3];
      hdr = 4;
    } else if (len == 127) {
      dropClient("訊息太長");
      return;
    }
    if (!masked || len > MAX_PAYLOAD) {
      dropClient("訊息格式錯誤");
      return;
    }
    hdr += 4;
    if (rxLen < hdr + len) return;  // 還沒收完，下一圈再看
    uint8_t* mask = rx + hdr - 4;
    uint8_t* payload = rx + hdr;
    for (size_t i = 0; i < len; i++) payload[i] ^= mask[i & 3];

    if (opcode == 0x8) {
      dropClient("手機關閉連線");
      return;
    }
    if (opcode == 0x9) {  // ping → 回 pong
      uint8_t pong[2 + MAX_PAYLOAD] = {0x8A, (uint8_t)len};
      memcpy(pong + 2, payload, len);
      queueRaw(pong, 2 + len);
      lastRxMs = millis();
    } else if (opcode == 0x1 && len > 0) {
      char msg[MAX_PAYLOAD + 1];
      memcpy(msg, payload, len);
      onMessage(msg, len);
    }
    size_t used = hdr + len;
    memmove(rx, rx + used, rxLen - used);
    rxLen -= used;
  }
}

// ===== 收發 =====
void pollRx() {
  if (conn == Conn::NONE) return;
  if (rxLen >= RX_CAP - 1) return;
  int n = lwip_recv(client.fd(), rx + rxLen, RX_CAP - 1 - rxLen, MSG_DONTWAIT);
  if (n > 0) {
    rxLen += n;
  } else if (n == 0) {
    dropClient("手機關閉連線");
  } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
    dropClient("連線錯誤");
  }
}

void pumpTx() {
  if (conn == Conn::NONE || txLen == 0) return;
  int n = lwip_send(client.fd(), tx, txLen, MSG_DONTWAIT);
  if (n > 0) {
    memmove(tx, tx + n, txLen - n);
    txLen -= n;
  } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
    dropClient("連線錯誤");
  }
}

void acceptClient() {
  WiFiClient incoming = wsServer.available();
  if (!incoming) return;
  if (conn != Conn::NONE) dropClient("有新的連線取代");
  client = incoming;
  client.setNoDelay(true);
  conn = Conn::HANDSHAKE;
  logEvent("phone", "WebSocket 連線進來（%s）：網頁已經在手機上跑了", client.remoteIP().toString().c_str());
  connSinceMs = millis();
  rxLen = 0;
  txLen = 0;
}

// ===== 網頁（D28）=====
// 內建 WebServer 用 WiFiClient::write 送網頁：手機沒在收（Safari 預先開的連線、WiFi 忙）時，
// 會重試 10 次、每次等 1 秒 → loop 卡住最多 10 秒（2026-12-02 LOG lp=10099），手把開車時等於盲開。
// 改成和 WebSocket 一樣：收送一律 MSG_DONTWAIT，每圈送一點，送完就關；超過 PHONE_PAGE_TIMEOUT_MS 直接關掉
struct PageConn {
  bool used = false;
  bool sending = false;
  bool closing = false;  // 送完了：已關掉送出方向（shutdown），等手機關連線
  WiFiClient c;
  char req[512];         // 只需要第一行；後面的標頭照樣讀掉（不讀完就關，lwip 會送 RST，手機收不到網頁）
  size_t reqLen = 0;
  bool headerDone = false;
  bool requested = false;  // 已收到完整請求、開始回應（D33：關連線時才知道要不要記 LOG）
  char head[200];
  size_t headLen = 0;
  const char* body = nullptr;
  size_t bodyLen = 0;
  size_t sent = 0;  // 已送出的 bytes（標頭 + 內容一起算）
  unsigned long sinceMs = 0;
  unsigned long closingSinceMs = 0;
};
PageConn pages[PHONE_PAGE_SLOTS];

// why = nullptr：不記 LOG（Safari 預先開、沒送請求的空連線）
void closePage(PageConn& pc, const char* why) {
  if (why) {
    size_t total = pc.headLen + pc.bodyLen;
    logEvent("phone", "網頁連線關閉（%s）：已送 %u／%u bytes、%lu ms", why,
             static_cast<unsigned>(min(pc.sent, total)), static_cast<unsigned>(total), millis() - pc.sinceMs);
  }
  pc.c.stop();
  pc.used = false;
  pc.sending = false;
  pc.closing = false;
}

void acceptPage() {
  WiFiClient incoming = pageServer.available();
  if (!incoming) return;
  // 找空位；沒有就關掉最舊的（Safari 常一次開好幾條連線，只用其中一條）
  PageConn* slot = nullptr;
  for (PageConn& pc : pages) {
    if (!pc.used) {
      slot = &pc;
      break;
    }
  }
  if (!slot) {
    // 滿了：優先關掉「還沒送請求」的空連線裡最舊的；全都在送網頁才關最舊的那條（D33：以前直接關最舊的，
    // 最舊的往往就是正在送網頁的那條，網頁就載不完）
    for (PageConn& pc : pages) {
      if (!pc.requested && (!slot || pc.sinceMs < slot->sinceMs)) slot = &pc;
    }
    if (slot) {
      closePage(*slot, nullptr);
    } else {
      slot = &pages[0];
      for (PageConn& pc : pages) {
        if (pc.sinceMs < slot->sinceMs) slot = &pc;
      }
      closePage(*slot, "連線太多，關掉最舊的");
    }
  }
  slot->c = incoming;
  slot->c.setNoDelay(true);
  slot->used = true;
  slot->sending = false;
  slot->closing = false;
  slot->headerDone = false;
  slot->requested = false;
  slot->headLen = 0;
  slot->bodyLen = 0;
  slot->reqLen = 0;
  slot->sent = 0;
  slot->sinceMs = millis();
}

// 把手機送來的資料全部讀掉：前 sizeof(req)-1 bytes 留著解析，其餘丟掉。回傳 false = 連線已關或壞了
bool drainPage(PageConn& pc, int fd) {
  for (int i = 0; i < 4; i++) {  // 每圈最多讀 4 次，不會卡住
    char scratch[256];
    char* dst = scratch;
    size_t cap = sizeof(scratch);
    if (pc.reqLen < sizeof(pc.req) - 1) {
      dst = pc.req + pc.reqLen;
      cap = sizeof(pc.req) - 1 - pc.reqLen;
    }
    int n = lwip_recv(fd, dst, cap, MSG_DONTWAIT);
    if (n > 0) {
      if (dst != scratch) pc.reqLen += n;
      continue;
    }
    if (n == 0) return false;                                     // 手機關了連線
    return errno == EAGAIN || errno == EWOULDBLOCK;               // 暫時沒資料 = 正常
  }
  return true;
}

// 收齊請求標頭後決定回什麼：「/」回網頁，其他回 404
void startResponse(PageConn& pc) {
  pc.req[pc.reqLen] = '\0';
  char path[64] = "/";
  sscanf(pc.req, "%*s %63s", path);
  char* q = strchr(path, '?');
  if (q) *q = '\0';
  if (strcmp(path, "/") == 0) {
    int open = 0;
    for (const PageConn& other : pages) open += other.used ? 1 : 0;
    logEvent("phone", "收到網頁請求（%s，同時 %d 條連線），送出網頁 %u bytes", pc.c.remoteIP().toString().c_str(), open,
             static_cast<unsigned>(strlen(PHONE_PAGE_HTML)));
    // 重新載入網頁時，舊網頁的遙控就斷了，先停車
    if (controlling) {
      releaseControl("重新載入網頁");
      motorsStop();
    }
    pc.body = PHONE_PAGE_HTML;
    pc.bodyLen = strlen(PHONE_PAGE_HTML);
    pc.headLen = snprintf(pc.head, sizeof(pc.head),
                          "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %u\r\n"
                          "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                          static_cast<unsigned>(pc.bodyLen));
  } else {
    logEvent("phone", "收到不存在的網址 %s，回 404", path);
    static const char NOT_FOUND[] = "not found";
    pc.body = NOT_FOUND;
    pc.bodyLen = sizeof(NOT_FOUND) - 1;
    pc.headLen = snprintf(pc.head, sizeof(pc.head),
                          "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\nContent-Length: %u\r\n"
                          "Connection: close\r\n\r\n",
                          static_cast<unsigned>(pc.bodyLen));
  }
  pc.sending = true;
  pc.requested = true;
  pc.sent = 0;
}

void servePages() {
  acceptPage();
  unsigned long now = millis();
  // 一次只送一條（D33）：Safari 常同時開 3 條要同一頁，三條一起送時 heap 最低掉到 18 KB（每條佔一份 lwip 送出緩衝），
  // 記憶體不夠 WiFi 就送不出去。已經開始送的那條先送完，其他的排隊
  PageConn* sender = nullptr;
  for (PageConn& pc : pages) {
    if (pc.used && pc.sending && pc.sent > 0) {
      sender = &pc;
      break;
    }
  }
  for (PageConn& pc : pages) {
    if (!pc.used) continue;
    int fd = pc.c.fd();
    bool alive = drainPage(pc, fd);
    if (pc.closing) {
      // 送完後等手機先關（手機關了 recv 會回 0），最多 PHONE_PAGE_CLOSE_WAIT_MS；這樣網頁一定完整送到
      if (!alive) {
        closePage(pc, "送完了，手機收完關閉");
      } else if (now - pc.closingSinceMs > PHONE_PAGE_CLOSE_WAIT_MS) {
        closePage(pc, "送完了，手機沒關連線");
      }
      continue;
    }
    if (!alive || now - pc.sinceMs > PHONE_PAGE_TIMEOUT_MS) {
      // 手機關了、一直沒送完請求、或一直不收：放棄，下次重新載入就好
      if (pc.requested) {
        closePage(pc, alive ? "逾時沒送完" : "手機中途關掉");
      } else {
        closePage(pc, nullptr);
      }
      continue;
    }
    if (!pc.sending) {
      pc.req[pc.reqLen] = '\0';
      // 收到空行（標頭結束），或緩衝滿了（只需要第一行）就回應
      if (strstr(pc.req, "\r\n\r\n") || pc.reqLen >= sizeof(pc.req) - 1) startResponse(pc);
    }
    if (pc.sending && (!sender || sender == &pc)) {
      sender = &pc;
      size_t total = pc.headLen + pc.bodyLen;
      while (pc.sent < total) {
        const char* src = pc.sent < pc.headLen ? pc.head + pc.sent : pc.body + (pc.sent - pc.headLen);
        size_t len = pc.sent < pc.headLen ? pc.headLen - pc.sent : total - pc.sent;
        int n = lwip_send(fd, src, len, MSG_DONTWAIT);
        if (n > 0) {
          pc.sent += n;
        } else {
          if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            closePage(pc, "連線錯誤");  // 連線壞了
            break;
          }
          break;  // 送不進去：下一圈再送
        }
      }
      if (!pc.used) {
        // 上面已經因為連線錯誤關掉
      } else if (pc.sent == total) {
        lwip_shutdown(fd, SHUT_WR);  // 只關送出方向：lwip 會把緩衝裡剩下的送完再送 FIN
        pc.sending = false;
        pc.closing = true;
        pc.closingSinceMs = now;
      }
    }
  }
}

void wifiStart() {
  if (wifiOn) return;
  WiFi.mode(WIFI_AP);
  // 最後一個參數：最多只讓一支手機連上熱點
  bool ok = WiFi.softAP(ssid, PHONE_WIFI_PASSWORD, PHONE_WIFI_CHANNEL, 0, 1);
  pageServer.begin();
  pageServer.setNoDelay(true);
  wsServer.begin();
  wsServer.setNoDelay(true);
  wifiOn = true;
  // WiFi 模式不用手把（D30）：天線一律 WiFi 優先（藍牙還是會由開發板套件初始化，但不搜尋、不連線）
  esp_coex_preference_set(ESP_COEX_PREFER_WIFI);
  // D33：熱點固定用 20 MHz 頻寬。和藍牙共用天線時 40 MHz 比較容易出錯（樂鑫的共存建議），iPhone 也一定支援 20 MHz
  esp_err_t bwErr = esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
  if (bwErr != ESP_OK) logEvent("phone", "熱點設定 20 MHz 頻寬失敗（錯誤 %d）", bwErr);
  if (ok) {
    logEvent("phone", "WiFi 熱點已開啟：%s（密碼 %s），手機連上後開 http://%s", ssid, PHONE_WIFI_PASSWORD,
             WiFi.softAPIP().toString().c_str());
  } else {
    logEvent("phone", "WiFi 熱點開啟失敗");
  }
}

// 注意：執行中不要關 WiFi（D24）。2026-12-02 core dump：Joy-Con 連上時呼叫 WiFi.softAPdisconnect(true)／
// esp_wifi_stop()，系統工作 sys_evt 堆疊爆掉 → PANIC。Arduino 套件編好的系統改不到這個堆疊大小，
// 所以熱點開機後就一直開著，手把在線時只是讓手機變成只能看 LOG

// logger 每記一行就呼叫這裡：存進 history，有手機就順便送出
void onLogLine(const char* line) {
  size_t n = strlen(line);
  if (n + 1 > sizeof(history)) return;
  if (historyLen + n + 1 > sizeof(history)) {
    // 丟掉最舊的幾行，騰出空間
    size_t need = historyLen + n + 1 - sizeof(history);
    size_t cut = need;
    while (cut < historyLen && history[cut - 1] != '\n') cut++;
    memmove(history, history + cut, historyLen - cut);
    historyLen -= cut;
  }
  memcpy(history + historyLen, line, n);
  history[historyLen + n] = '\n';
  historyLen += n + 1;
  if (conn == Conn::OPEN) queueMessage('l', line);
}

}  // namespace

void phoneBegin() {
  snprintf(ssid, sizeof(ssid), "%s", PHONE_WIFI_SSID);
  logSetListener(&onLogLine);
  wifiStart();
}

void phonePrepareRestart() {
  // esp_restart() 會先跑關機處理，其中 esp_wifi_stop() 在藍牙開著時會當機
  // （2026-12-02 core dump：D21 自動重開機變成 PANIC）。拿掉它直接重開，硬體重設本來就會重設 WiFi
  if (wifiOn) esp_unregister_shutdown_handler((shutdown_handler_t)esp_wifi_stop);
}

void phoneUpdate() {
  if (wifiOn) {
    servePages();
    acceptClient();
    pollRx();
    if (conn == Conn::HANDSHAKE) handleHandshake();
    if (conn == Conn::OPEN) parseFrames();

    unsigned long now = millis();
    if (conn == Conn::HANDSHAKE && now - connSinceMs > HANDSHAKE_TIMEOUT_MS) dropClient("握手逾時");
    if (conn == Conn::OPEN && now - lastRxMs > PHONE_CLIENT_TIMEOUT_MS) dropClient("超過 5 秒沒有回應");
    // 失聯保護：遙控中超過 PHONE_CONTROL_TIMEOUT_MS 沒收到搖桿值就停車
    if (controlling && !stalled && now - lastCtrlMs > PHONE_CONTROL_TIMEOUT_MS) {
      stalled = true;
      logEvent("phone", "超過 %lu ms 沒收到手機指令，當作失聯、停車", PHONE_CONTROL_TIMEOUT_MS);
    }
    // 手機連上／離開熱點（只是連 WiFi，還沒開網頁）
    if (now - lastStationPollMs >= STATION_POLL_MS) {
      lastStationPollMs = now;
      int n = WiFi.softAPgetStationNum();
      if (n != stationCount) {
        bool joined = n > stationCount;
        stationCount = n;
        if (joined) {
          // D33：D29 以前是手機連上時才設 WiFi 優先（實測網頁打得開），現在開機設一次之外，連上時再設一次
          esp_coex_preference_set(ESP_COEX_PREFER_WIFI);
          // 記手機訊號強度：太弱（< -75 dBm）的話網頁會載不完，是距離／天線問題不是程式問題
          wifi_sta_list_t list;
          int rssi = 0;
          if (esp_wifi_ap_get_sta_list(&list) == ESP_OK && list.num > 0) rssi = list.sta[list.num - 1].rssi;
          logEvent("phone", "手機連上 WiFi 熱點（%d 支，訊號 %d dBm）", n, rssi);
        } else {
          logEvent("phone", "手機離開 WiFi 熱點（剩 %d 支）", n);
        }
      }
    }
    if (txDropped > 0 && conn == Conn::OPEN && txLen < sizeof(tx) / 2) {
      char note[80];
      snprintf(note, sizeof(note), "(手機網路太慢，漏掉 %lu bytes 的 LOG／狀態)", txDropped);
      txDropped = 0;
      queueMessage('i', note);
    }
    // D35：收到搖桿值就回一個最小的訊框，ACK 跟著它立刻送出（見檔案開頭的「a」）。
    // tx 裡已經有東西要送的話，那些資料本身就會帶 ACK，不用再加
    if (ackPending && conn == Conn::OPEN && txLen == 0) {
      static const uint8_t ACK_FRAME[] = {0x81, 0x01, 'a'};
      queueRaw(ACK_FRAME, sizeof(ACK_FRAME));
    }
    ackPending = false;
    pumpTx();
  }

  GamepadState next;
  bool ready = wifiOn && conn == Conn::OPEN && controlling && !stalled;
  if (ready) {
    next.throttle = cmdThrottle;
    next.steer = cmdSteer;
    next.boost = cmdBoost;
  }
  next.connected = ready && !waitNeutral;
  if (next.connected) {
    next.modeTogglePressed = modePressed;
    next.uTurnPressed = uTurnPressed;
    next.lightTogglePressed = lightPressed;
    next.hornHeld = cmdHorn;  // 只有能開車時才響：失聯、還沒回中都不響
  }
  modePressed = false;
  uTurnPressed = false;
  lightPressed = false;
  state = next;
}

bool phoneControlling() {
  return controlling;
}

const GamepadState& phoneState() {
  return state;
}

const char* phoneStatusName() {
  if (!wifiOn) return "off";
  if (conn != Conn::OPEN) return "wifi";
  if (!controlling) return "view";
  if (stalled) return "lost";
  if (waitNeutral) return "wait";
  return "ok";
}

unsigned long phoneTakeUpdateCount() {
  unsigned long n = ctrlCount;
  ctrlCount = 0;
  return n;
}

int phoneRssi() {
  if (!wifiOn || stationCount == 0) return 0;
  wifi_sta_list_t list;
  if (esp_wifi_ap_get_sta_list(&list) != ESP_OK || list.num == 0) return 0;
  return list.sta[list.num - 1].rssi;
}

unsigned long phoneTakeMaxGapMs() {
  unsigned long g = maxCtrlGapMs;
  // 失聯中（還沒收到下一筆）也要算進去
  if (controlling && stalled) g = max(g, millis() - lastCtrlMs);
  maxCtrlGapMs = 0;
  return g;
}

void phoneRumble(int durationMs) {
  if (conn != Conn::OPEN || !controlling) return;
  unsigned long now = millis();
  if (now - lastRumbleMs < RUMBLE_COOLDOWN_MS) return;
  lastRumbleMs = now;
  char buf[12];
  snprintf(buf, sizeof(buf), "%d", durationMs);
  queueMessage('v', buf);
}

bool phoneStatusDue() {
  if (conn != Conn::OPEN) return false;
  unsigned long now = millis();
  if (now - lastStatusMs < PHONE_STATUS_MS) return false;
  lastStatusMs = now;
  return true;
}

void phoneSendStatus(const char* json) {
  queueMessage('s', json);
}

#else  // FEATURE_PHONE 關閉：全部變成空函式

namespace {
GamepadState emptyState;
}

void phoneBegin() {}
void phonePrepareRestart() {}
void phoneUpdate() {}
bool phoneControlling() {
  return false;
}
const GamepadState& phoneState() {
  return emptyState;
}
const char* phoneStatusName() {
  return "off";
}
unsigned long phoneTakeUpdateCount() {
  return 0;
}
unsigned long phoneTakeMaxGapMs() {
  return 0;
}
int phoneRssi() {
  return 0;
}
void phoneRumble(int) {}
bool phoneStatusDue() {
  return false;
}
void phoneSendStatus(const char*) {}

#endif  // FEATURE_PHONE
