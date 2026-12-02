# 蠻橫衝直撞無理四驅車

> 機電整合實務應用 2026 Fall｜組員：徐丞睿、王宸祐、鍾尚哲

一台用 **ESP32** 控制的四驅車：可以用 **Switch Joy-Con 或 Xbox／PS 手把**藍牙遙控，沒帶手把時也能用**手機瀏覽器**遙控，也能靠車頭三顆**超音波**自動避障。名字很蠻橫，其實很講理：手動駕駛快撞到東西時，車子會自己踩煞車，手把也會震動提醒。

## 功能

| 功能 | 說明 |
|---|---|
| 手動模式 | 一次只用一支手把：一支 Joy-Con 直握（同一支搖桿上下前進後退、左右轉向），或一支 Switch Pro／Xbox／PS 手把（左搖桿前進後退、右搖桿轉向）；平常速度上限 85%，按住 ZR／ZL／右扳機加速到 100% |
| 手機遙控 | 沒帶手把時，手機連車上的 WiFi 熱點 `manhengwuli-car`，瀏覽器開 `http://192.168.4.1` 當搖桿，同時看即時 LOG；和手把互斥，手機失聯 0.3 秒內停車 |
| 自動避障模式 | 依左前、正前、右前三個距離，自動直行、轉向或後退；記得最近的轉向，在同一區繞圈會自己脫困 |
| 模式切換 | 按手把的「＋」（左 Joy-Con 是「−」，Xbox／PS 是選單鍵） |
| 防撞輔助 | 手動時快撞到才煞車、禁止前進（停車距離依車速：慢慢開可貼近到約 12 cm），手把震動 |
| 斷線保護 | 手把斷線、手機失聯立刻停車 |
| 電池保護 | 低電量震動提醒，電壓過低自動停車 |
| 行車 LOG | 事件與每秒狀態存在 ESP32 的 Flash，事後插 USB 用監看網頁下載，方便抓錯；手機網頁也能即時看 |
| 選配 | 大燈 ×2（手動開關）、倒車燈（後退自動亮）、喇叭 |

## 系統架構

```
手把 ×1 ────藍牙──┐
手機（擇一）─WiFi──┤
                    ▼
HC-SR04 ×3 ──測距──▶ ESP32-WROOM-32 ──控制訊號──▶ L298N ──▶ TT 馬達 ×4
                    ▲                               │
電池電壓 ──分壓─────┘        ◀──── 5 V 供電 ────────┤
                                                    │
                              18650 ×2 串聯（7.4 V）─┘
```

## 目前進度（2026-12-01）

| 項目 | 狀態 |
|---|---|
| 規劃、材料清單、接線設計 | ✅ 完成（期中報告） |
| 韌體 `car_main` | ✅ 可編譯、可燒錄；2026-11-25 改成一次只用一支手把，並加入 Flash LOG |
| 手把：右 Joy-Con 按鍵對應、震動、搖桿歸零 | ✅ 已實測；左 Joy-Con、大手把待測 |
| 手把監看網頁 | ✅ 完成（可下載車上 LOG） |
| 手機遙控與即時 LOG | 2026-12-01 新增，編譯通過，待實測 |
| 馬達方向 | ✅ 已實測 |
| 超音波、電池 | 接線完成，校正待做 |
| 整合測試 | 待測 |

詳細測試結果見 [`docs/testing.md`](docs/testing.md)。

## 程式碼導覽

韌體是 Arduino sketch，每個功能一個模組，參數全部集中在 `config.h`。主迴圈不會長時間阻塞，需要計時的動作都用 `millis()` 寫成狀態機。

| 檔案 | 內容 |
|---|---|
| [`firmware/car_main/car_main.ino`](firmware/car_main/car_main.ino) | 主迴圈：讀手把 → 測距 → 讀電池 → 依模式算左右輪速度 → 輸出；手動混控、防撞輔助、斷線保護 |
| [`firmware/car_main/config.h`](firmware/car_main/config.h) | 腳位、功能開關、所有可調參數 |
| [`firmware/car_main/gamepad.cpp`](firmware/car_main/gamepad.cpp) | 一次只用一支手把、連上後停止搜尋、搖桿歸零、補送 Joy-Con 震動指令 |
| [`firmware/car_main/logger.cpp`](firmware/car_main/logger.cpp) | 事件與狀態 LOG 存在 Flash，序列埠指令下載 |
| [`firmware/car_main/phone.cpp`](firmware/car_main/phone.cpp) | 手機遙控（WiFi 模式）：WiFi 熱點、極簡 WebSocket、手機失聯停車、即時 LOG；網頁在 `phone_page.h` |
| [`firmware/car_main/radio.cpp`](firmware/car_main/radio.cpp) | 藍牙／WiFi 二選一：長按車上的按鈕切換（按鈕裝好前固定藍牙） |
| [`firmware/car_main/autopilot.cpp`](firmware/car_main/autopilot.cpp) | 自動避障狀態機（直行／後退／轉向）；電腦模擬調參見 [`tools/autopilot_sim`](tools/autopilot_sim/sim.cpp) |
| [`firmware/car_main/motors.cpp`](firmware/car_main/motors.cpp) | L298N 坦克式驅動、PWM |
| [`firmware/car_main/sonar.cpp`](firmware/car_main/sonar.cpp) | 三顆 HC-SR04 輪流測距 |
| [`firmware/car_main/battery.cpp`](firmware/car_main/battery.cpp) | 電池電壓監測、低電壓停車鎖定 |
| [`firmware/car_main/extras.cpp`](firmware/car_main/extras.cpp) | 選配車燈、喇叭 |
| [`firmware/tests/`](firmware/tests/) | 單項測試程式：馬達、手把、超音波、電池；`test_sonar_diag` 用來找超音波接線問題、`test_wifi` 用來找手機連不上熱點的原因 |
| [`tools/gamepad_monitor.html`](tools/gamepad_monitor.html) | 測試用網頁：用 Web Serial 讀 ESP32，即時顯示手把與判讀結果，下載車上 LOG |

控制邏輯與設計理由分別見 [`docs/software.md`](docs/software.md) 與 [`docs/decisions.md`](docs/decisions.md)。

## 快速開始

1. 照 [`docs/setup.md`](docs/setup.md) 安裝 Arduino IDE 和 Bluepad32 開發板套件。
2. 照 [`docs/hardware.md`](docs/hardware.md) 接線，**第一次通電前先做「通電檢查」**。
3. 依序跑 [`firmware/tests/`](firmware/tests/) 的單項測試（步驟見 [`docs/testing.md`](docs/testing.md)）。
4. 打開 `firmware/car_main/car_main.ino` 上傳主程式。用 Chrome 打開 [`tools/gamepad_monitor.html`](tools/gamepad_monitor.html) 可以即時看手把讀值與判讀結果。
5. 讓**一支**手把進入配對模式（連線時先不要碰搖桿），歸零完成、放開搖桿後就能開車。按鍵與事後抓錯的步驟見 [`docs/operation.md`](docs/operation.md)。

## 文件

| 文件 | 內容 |
|---|---|
| [`docs/operation.md`](docs/operation.md) | **操作說明**：開車步驟、各手把按鍵、手機遙控、事後下載 LOG 抓錯 |
| [`docs/BOM.md`](docs/BOM.md) | 材料清單與採購狀態 |
| [`docs/hardware.md`](docs/hardware.md) | 接線、腳位、電源、機構配置 |
| [`docs/software.md`](docs/software.md) | 韌體架構、控制邏輯、參數調整 |
| [`docs/setup.md`](docs/setup.md) | 開發環境安裝與燒錄 |
| [`docs/testing.md`](docs/testing.md) | 測試步驟、驗收標準、測試紀錄 |
| [`docs/decisions.md`](docs/decisions.md) | 設計決策紀錄 |

## 安全提醒

- 5 V 只能接 ESP32 的 **VIN**，不能接 3V3。
- HC-SR04 的 Echo 一定要分壓。
- 測試馬達前先把車架高。
- 插 USB 時，USB 和 L298N 的 5 V 不可以同時接到 ESP32：關電池開關，或拔掉 VIN 線（見 `docs/hardware.md`）。
- 18650 沒有保護板：**用完一定要關開關**，不要在電池上焊錫，不要讓電池碰到金屬短路。
