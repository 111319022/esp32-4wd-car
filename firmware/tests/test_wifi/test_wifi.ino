// test_wifi — 測 WiFi 熱點與網頁，以及藍牙（Bluepad32）對 WiFi 的影響（D18 除錯用）
//
// 用途：分辨「手機連不上熱點／打不開網頁」是 WiFi 本身的問題，還是和藍牙同時運作造成的。
//   - 用 Espressif 官方 esp32 套件的「ESP32 Dev Module」編譯：完全沒有藍牙
//   - 用 esp32_bluepad32 的「ESP32 Dev Module」編譯：藍牙開著，開機先「停止搜尋手把」；
//     在序列埠輸入 scan on／scan off 切換搜尋（結尾要換行）
// 手機連 WiFi「manhengwuli-car」（密碼 170170170），瀏覽器開 http://192.168.4.1；序列埠（115200）會印出
// 手機連上／拿到 IP／網頁請求。
// 2026-12-01 實測：官方套件（沒有藍牙）iPhone 連得上、網頁打得開；car_main（藍牙一直在搜尋）iPhone 顯示「無法加入」
#include <WebServer.h>
#include <WiFi.h>

#if __has_include(<Bluepad32.h>)
#include <Bluepad32.h>
#include <esp_coexist.h>
#define HAS_BT 1
void onPadConnected(ControllerPtr ctl) {
  Serial.println("[bt] 有手把連上（測試程式不使用，直接斷開）");
  ctl->disconnect();
}
void onPadDisconnected(ControllerPtr) {}
bool scanning = false;
String cmd;
#else
#define HAS_BT 0
#endif

const char* SSID = "manhengwuli-car";  // 和 car_main 的 config.h 一致
const char* PASSWORD = "170170170";

WebServer http(80);
unsigned long hits = 0;

void onWifiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  // 事件在 WiFi 的執行緒呼叫，只做簡單的列印
  switch (event) {
    case ARDUINO_EVENT_WIFI_AP_STACONNECTED:
      Serial.println("[wifi] 手機連上熱點");
      break;
    case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED:
      Serial.printf("[wifi] 發給手機 IP：%s\n", IPAddress(info.wifi_ap_staipassigned.ip.addr).toString().c_str());
      break;
    case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED:
      Serial.println("[wifi] 手機離開熱點");
      break;
    default:
      break;
  }
}

void setup() {
  Serial.begin(115200);
#if HAS_BT
  Serial.println("\n=== test_wifi（esp32_bluepad32）：藍牙開著但不搜尋；輸入 scan on／scan off 切換 ===");
  BP32.setup(&onPadConnected, &onPadDisconnected);
  BP32.enableVirtualDevice(false);
  BP32.enableNewBluetoothConnections(false);
  // 天線優先給 WiFi（預設是平衡）
  esp_err_t err = esp_coex_preference_set(ESP_COEX_PREFER_WIFI);
  Serial.printf("[bt] 天線優先給 WiFi：%s\n", err == ESP_OK ? "OK" : esp_err_to_name(err));
#else
  Serial.println("\n=== test_wifi（官方套件）：只開 WiFi 熱點，沒有藍牙 ===");
#endif
  WiFi.onEvent(onWifiEvent);
  WiFi.mode(WIFI_AP);
  bool ok = WiFi.softAP(SSID, PASSWORD, 1, 0, 1);
  Serial.printf("[wifi] 熱點 %s：%s，IP %s\n", SSID, ok ? "已開啟" : "開啟失敗", WiFi.softAPIP().toString().c_str());
  http.on("/", []() {
    hits++;
    Serial.printf("[http] 收到網頁請求 #%lu（%s）\n", hits, http.client().remoteIP().toString().c_str());
    http.send(200, "text/html; charset=utf-8",
              "<meta name=viewport content='width=device-width'><h1>WiFi 測試成功</h1>"
              "<p>手機打得開這頁，代表 ESP32 的熱點和網頁伺服器沒問題。</p>");
  });
  http.onNotFound([]() {
    Serial.printf("[http] 不存在的網址 %s\n", http.uri().c_str());
    http.send(404, "text/plain", "not found");
  });
  http.begin();
}

void loop() {
  http.handleClient();
#if HAS_BT
  BP32.update();
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      cmd.trim();
      if (cmd == "scan on" || cmd == "scan off") {
        scanning = cmd == "scan on";
        BP32.enableNewBluetoothConnections(scanning);
        Serial.printf("[bt] 搜尋手把：%s\n", scanning ? "開" : "關");
      }
      cmd = "";
    } else {
      cmd += c;
    }
  }
#endif
  delay(2);
}
