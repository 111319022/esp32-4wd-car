# 韌體架構與控制邏輯

> 狀態（2026-12-01）：`car_main` 已用 esp32_bluepad32 4.1.0 編譯。2026-11-25 改成一次只用一支手把（D15）並加入 Flash LOG（D16）；2026-12-01 加入手機遙控與手機即時 LOG（D18），只有編譯通過、還沒燒錄實測。手把的右 Joy-Con 按鍵、震動、搖桿歸零在 2026-11-04 實測通過；馬達方向 2026-11-20 實測通過。

## 模組

| 檔案 | 負責 | 對外函式 |
|---|---|---|
| `car_main.ino` | setup／loop、模式切換、手動混控、防撞輔助、電池保護、除錯輸出、序列埠 `uturn`／`radio`／`horn` 指令 | — |
| `config.h` | 腳位、功能開關、所有可調參數 | — |
| `motors.*` | L298N 坦克式驅動 | `motorsBegin`、`motorsSet`、`motorsSetPercent`、`motorsStop` |
| `sonar.*` | 三顆 HC-SR04 輪流測距 | `sonarBegin`、`sonarUpdate`、`sonarCm` |
| `gamepad.*` | Bluepad32 手把：一次只用一支（一支 Joy-Con 或一支大手把）、連上後停止搜尋新手把、搖桿歸零、補送 Joy-Con 震動指令 | `gamepadBegin`、`gamepadUpdate`、`gamepadState`、`gamepadRumble`、`gamepadSlotStatus`、`gamepadShortName`、`gamepadTakeUpdateCount`、`gamepadPresent`、`gamepadSetAccepting` |
| `uturn.*` | 快速掉頭（D27）：手動模式按 X 原地轉 180 度（計時） | `uturnStart`、`uturnStep`、`uturnActive`、`uturnCancel`、`uturnPhaseName`、`uturnSetSpinMs` |
| `autopilot.*` | 自動避障狀態機（電腦模擬：`tools/autopilot_sim`） | `autopilotReset`、`autopilotStep`、`autopilotStateName` |
| `battery.*` | 電池電壓監測 | `batteryBegin`、`batteryUpdate`、`batteryVolts`、`batteryLow`、`batteryCritical` |
| `extras.*` | 車燈（大燈手動開關、倒車燈後退自動亮，D34）、喇叭（喇叭純手動：只有按住喇叭鍵才響，D31；無源蜂鳴器按住播〈給愛麗絲〉，D32） | `extrasBegin`、`extrasUpdate`、`extrasOff` |
| `logger.*` | 事件與狀態快照 LOG：存在 Flash（LittleFS），序列埠指令 `log dump`／`log clear`／`log info`；每記一行就通知手機網頁 | `logBegin`、`logEvent`、`logSnapshot`、`logUpdate`、`logDumping`、`logSetListener`、`logSetCommandHandler`（其他序列埠指令交給主程式，例如 `uturn`） |
| `phone.*`、`phone_page.h` | 手機遙控（D18，只在 WiFi 模式）：WiFi 熱點、內建網頁、極簡 WebSocket、手機失聯停車、轉送即時 LOG | `phoneBegin`、`phoneUpdate`、`phoneState`、`phoneControlling`、`phonePrepareRestart`、`phoneRumble`、`phoneStatusDue`、`phoneSendStatus`、`phoneStatusName`、`phoneTakeUpdateCount` |
| `radio.*` | 藍牙／WiFi 二選一（D30）：開機讀 NVS 決定模式、長按按鈕（GPIO 23）切換並重開機、板載 LED 顯示模式 | `radioBegin`、`radioUpdate`、`radioMode`、`radioModeName`、`radioSwitchTo` |

## 主迴圈

每圈 loop 依序：

1. `gamepadUpdate()`：讀手把；`radioUpdate()`：長按模式按鈕就切換藍牙／WiFi 並重開機（D30）；`phoneUpdate()`：WiFi 模式才處理手機網頁與 WebSocket。藍牙模式用手把的搖桿值、WiFi 模式用手機的（D30）
2. `sonarUpdate()`：距離上次量測滿 30 ms 才量下一顆（左 → 中 → 右），每顆約每 90 ms 更新一次
3. `batteryUpdate()`：每 100 ms 取樣、平滑
4. 依模式算出左右輪速度（%）
5. 電池保護覆寫速度
6. `motorsSetPercent()` 輸出到 L298N
7. 記 LOG：第一次出現的電池警告、狀態快照（可以開車時每 1 秒、沒手把時每 10 秒）
8. 每 `PHONE_STATUS_MS`（200 ms）送一次車子狀態給手機網頁（有手機連著時）
9. 每 200 ms 在序列埠印出給人看的狀態（`DEBUG_SERIAL`），每 100 ms 印一行給監看網頁讀的 `GP ...`（`DEBUG_STREAM`），見下方「除錯輸出」；正在送 LOG 時不印
10. `logUpdate()`：處理序列埠指令；車子停住 1 秒後把 LOG 暫存寫進 Flash；分段送出 LOG

**不可長時間阻塞**：超音波的 `pulseIn` 最多阻塞約 20 ms，這已經是上限。需要計時的動作（例如後退 0.5 秒）一律用 `millis()` 寫成狀態機。

## 手把對應

**一次只用一支手把**（見 decisions.md D15）：一支 Joy-Con（左或右都可以，直握），或一支**大手把**（Switch Pro、Xbox、PS4／PS5 等雙搖桿手把，程式裡沿用 `pro`／`PAD_SLOT_PRO` 這個名字）。

- 已經有一支手把時，第二支一律斷開（LOG 會記「拒絕 …一次只能用一支手把」）。
- 連上後呼叫 `BP32.enableNewBluetoothConnections(false)`，停止搜尋新手把，藍牙連線比較穩、延遲比較小；那支斷線後再打開搜尋。
- 要換手把：先關掉目前這支，再讓新的進入配對模式。
- 連上後先**自動歸零**（見下方），再等**搖桿回到中間**（T、S 都是 0）才能開車，避免連線瞬間搖桿剛好被推著就暴衝。
- 斷線就立刻停車並回到手動。

### Joy-Con（一支，直握）

同一支搖桿上下是油門、左右是轉向。Bluepad32 把單支 Joy-Con 當成「橫握」的小手把，軸向和按鍵都轉了 90 度，所以程式讀的軸和直覺不同：

| 功能 | 右 Joy-Con | 左 Joy-Con |
|---|---|---|
| 油門 T（往上推前進） | `axisX()`（推算，待實測） | `-axisX()`（2026-11-04 實測） |
| 轉向 S（往右推右轉） | `axisY()`（2026-11-04 實測） | `-axisY()`（推算，待實測） |
| 加速（按住，85% → 100%） | ZR：`r2()`（實測） | ZL：`r2()` 或 L：`l2()`（2026-11-25 實測） |
| 切換手動／自動 | 「＋」：`miscStart()`（實測） | 「−」：`miscSelect()`（待實測） |
| 喇叭（選配） | A：`a()`（實測） | ←：`a()`（推算，待實測） |
| 大燈開關 | B：`x()`（實測） | ↓：`b()`（推算，待實測） |
| 快速掉頭（D27） | X：`b()`（推算，待實測） | ↑：`x()`（推算，待實測） |

方向相反就改 `config.h` 的 `JOYCON_LEFT_THROTTLE_INVERTED`、`JOYCON_LEFT_STEER_INVERTED`、`JOYCON_RIGHT_THROTTLE_INVERTED`、`JOYCON_RIGHT_STEER_INVERTED`。「推算」的兩個方向是依 Bluepad32 把 Joy-Con 轉 90 度的關係推出來的。

**Joy-Con 震動**：Joy-Con 要先收到子指令 `0x48`（開啟震動）才會震，esp32_bluepad32 4.1.0 初始化時沒有送（Bluepad32 5.0 才補上）。`gamepad.cpp` 的 `enableJoyConVibration()` 會在 Joy-Con 連上時補送一次：

- 用 Bluepad32 內部的 `uni_hid_device_get_instance_for_address()` 找到裝置，`uni_hid_device_send_intr_report()` 送出。
- 藍牙函式只能在 BTstack 執行緒呼叫，所以透過 `btstack_run_loop_execute_on_main_thread()` 轉交。
- 只能在手把初始化完成後送（4.1.0 初始化期間收到任何子指令回覆都會跳到下一步）；`onConnected()` 是在初始化完成後才呼叫，所以時機是安全的。
- 序列埠可能會出現 Bluepad32 的「unexpected subcmd_id=0x48」訊息，這是它不認得這個回覆，無害。
- 換成 Bluepad32 5.0 以上的開發板套件後可以拿掉這段。

2026-11-04 實測：補送後 Joy-Con 會震。

### 大手把（Switch Pro、Xbox、PS4／PS5）

| 功能 | Switch Pro | Xbox | PS4／PS5 | 程式 |
|---|---|---|---|---|
| 油門 T | 左搖桿上下 | 左搖桿上下 | 左搖桿上下 | `-axisY()`（往上推是負值，所以取負號） |
| 轉向 S | 右搖桿左右 | 右搖桿左右 | 右搖桿左右 | `axisRX()` |
| 加速（按住，85% → 100%） | ZR | RT | R2 | `r2()` 或 `throttle() > 512` |
| 切換手動／自動 | ＋ | ≡ 選單鍵 | OPTIONS | `miscStart()` |
| 喇叭（選配） | 位置在下方的鍵（印 B） | A | ✕ | `a()` |
| 大燈開關 | 位置在右方的鍵（印 A） | B | ○ | `b()` |
| 快速掉頭（D27） | X（位置在上方） | X | □ | Switch Pro `y()`，其他 `x()` |

Bluepad32 依 Xbox 的「按鍵位置」對應，所以 Xbox 手把的 A/B 就是 `a()`/`b()`；其他手把以位置為準。以上對應都還沒實測，請用 `test_gamepad` 確認後更新本表。新款 Xbox 手把（Series X|S、Elite 2、韌體更新過的 One S）用 BLE 連線，esp32_bluepad32 4.1.0 預設有開啟 BLE。

### 連線時自動歸零

實測右 Joy-Con 放開搖桿時轉向讀值停在約 +60，超過死區，車子會自己偏（4.1.0 讀右 Joy-Con 校正資料有誤，4.2.0 才修正）。所以手把連上後，`gamepad.cpp` 先取 `STICK_CENTER_SAMPLE_MS`（500 ms）的平均當中心點：

- 歸零完成前不能開車（`connected = false`）。
- 取樣期間變化超過 `STICK_CENTER_MAX_SPREAD`，或中心偏超過 `STICK_CENTER_MAX_OFFSET`，判定有人在推搖桿，序列埠印「歸零失敗：請放開搖桿」並重新取樣。
- 之後的讀值扣掉中心點；離中心小於死區 `STICK_DEADZONE`（60）當作 0；超過死區後，在「死區～推到底」之間線性放大到 ±512。「推到底」是 `STICK_FULL_TRAVEL_JOYCON`（340）或 `STICK_FULL_TRAVEL_STANDARD`（480）：實測 Joy-Con 推到底離中心只有約 ±380，以前假設 ±512，所以永遠推不到全速（往前 90%、往後 64%）。

### 失聯保護（D17）

Joy-Con、Switch Pro 連線時大約每秒送 60 次資料。超過 `PAD_DATA_TIMEOUT_MS`（500 ms）沒收到新資料，就當作失聯、停車（`connected = false`），LOG 記「超過 500 ms 沒有送資料」；恢復送資料後要等搖桿回中才能再開。實測遇過手把資料停了 70 秒、Bluepad32 卻沒有回報斷線，這時讀到的是最後一筆搖桿值，不停車的話車子會照最後的指令一直跑。Xbox、PS 手把可能只在按鍵變化時才送資料，所以不套用。

**手把震動（D23）**：`GAMEPAD_RUMBLE_ENABLED` 預設 false：送震動給右 Joy-Con 後 ESP32 藍牙會卡死，所以連線時不送 0x48、`gamepadRumble()` 直接返回。手機的 `phoneRumble()` 不受影響。

**自動恢復（D21）**：2026-12-02 實測資料停住後不會自己恢復、Bluepad32 也一直回報已連線。所以資料停了 `PAD_STALL_DISCONNECT_MS`（1.5 秒）就主動 `disconnect()`，斷線後重新搜尋，按一下手把上的鍵就能重連；斷開後 `PAD_DISCONNECT_WAIT_MS`（3 秒）還是沒收到斷線通知（藍牙卡住），`gamepadNeedsRestart()` 變 true，主程式停車、`logFlushAll()` 把 LOG 寫進 Flash，然後 `ESP.restart()`（下次開機原因 SW）。實測兩次斷開都沒反應，所以 `PAD_DISCONNECT_WAIT_MS` 縮短為 1 秒。失聯事件會附上「上次震動、上次寫 Flash 是多久以前」，用來找原因。
- **連線時不要碰搖桿。** 大手把也一樣會歸零。

## 模式

```
         按切換鍵（＋／−／選單鍵）
  手動模式 ◀────────▶ 自動避障模式
     ▲                    │
     └── 手把斷線 ◀────────┘（任何模式下斷線：立刻停車並回到手動）
```

### 手動模式：坦克式混控

```
左輪 = T + S
右輪 = T − S
```

T、S 是歸零、死區之後的搖桿值（−512～512），先換算成 −100～100%，混控結果限制在 −100～100%，再乘上速度上限（平常 `SPEED_LIMIT_NORMAL_PCT` 85%，按住加速鍵 100%）。連線時的自動歸零加上死區 `STICK_DEADZONE`，避免放開搖桿時車子緩慢飄移。

### 快速掉頭（`uturn.*`，D27）

手動模式按 X（手機「掉頭」）→ 原地轉 180 度。沒有陀螺儀，角度靠計時：

```
SETTLE（車速 ≥ 10% 才有：停 250 ms，快的話前 150 ms 短路煞車）
  → BACKUP（任一顆 < UTURN_BACKUP_CM 10 cm 才有：倒退 50% 300 ms）
  → SPIN（一側 +70%、另一側 −70%，UTURN_SPIN_MS × 7.4 V ÷ 電壓）
  → FINISH（停 150 ms）→ 接回搖桿（不用回中）
```

- 方向：搖桿往左／右推超過 `UTURN_STEER_PICK_PCT` 就往那邊，否則往左前／右前比較空的那邊。
- 掉頭中搖桿不理會；再按一次 X、切換模式、遙控斷線、送 LOG 都會取消。輸出照樣經過電池保護、軟啟動、供電保護；任一顆 < `ASSIST_NEAR_CM` 時輸出最多 `ASSIST_NEAR_CAP_PCT`。
- 自動模式按 X 不理會。
- 校正：序列埠送 `uturn 650` 改轉動時間（重開機回到 config.h）、`uturn` 顯示目前值。之後加 MPU6050 只要改 SPIN 的結束條件。

### 超音波（`sonar.*`）

- 三顆輪流觸發，每 `SONAR_INTERVAL_MS`（30 ms）量一顆，順序「正前、左前、正前、右前」：正前每 60 ms、左前／右前每 120 ms 更新一次。
- **漏回音保持**（D19）：斜面、圓柱常把聲波彈開，收不到回波。這時如果這顆在 `SONAR_DROPOUT_HOLD_MS`（0.4 秒）內量到過小於 `SONAR_HOLD_MAX_CM`（150 cm）的東西，就沿用那個距離，不會突然變成 300 cm「前面很空」。
- **假回音確認**（D20，**只用在左前、右前**）：讀值比目前距離突然近超過 `SONAR_JUMP_CM`（25 cm），先不採用；`SONAR_CONFIRM_WINDOW_MS`（0.4 秒）內同一顆再量到差不多的距離（±`SONAR_CONFIRM_TOL_CM` 15 cm）才算數，中間漏回音沒關係。超音波歪掉照到輪子、地板，或收到別顆的殘響時，常常單獨冒出一次 9～13 cm，以前會讓車子路中間急停、自動模式一直後退。
  - **正前不做確認**：D20 第一版正前也要確認，但正前漏回音很多，真的障礙物是 300、40、300、35… 斷斷續續出現，確認不了，車子到 7～13 cm 才擋 → 撞上（第三次 LOG）。
  - 還在等確認的讀值用 `sonarPendingCm()` 拿得到，防撞輔助會先減速。
- LOG 快照的 `ne=左/正/右` 是這一秒各顆漏回音的次數（正前約 16 次量測／秒、左右前約 8 次）；`gh=左/正/右` 是被擋掉的假回音次數（某一顆特別多 → 那顆歪了或固定不牢）。

### 防撞輔助（手動模式，D19、D20）

「真的快撞到才停」：停車距離依**估計車速**決定。車速用最近的馬達輸出估計（`ASSIST_SPEED_TAU_MS` 300 ms 跟上），慢慢開可以貼得很近，全速才提早停。

| | 幾乎停著 | 全速（100%） |
|---|---|---|
| 正前停車距離 | `ASSIST_STOP_MIN_CM` 12 cm | `ASSIST_STOP_CM` 30 cm |
| 左前／右前停車距離 | `ASSIST_SIDE_STOP_CM` 10 cm | `ASSIST_SIDE_STOP_MAX_CM` 20 cm |

- **禁止前進**（可以後退、原地轉），手把震動：正前小於停車距離；或左前（右前）小於側邊停車距離，而且沒有往右（左）轉至少 `ASSIST_SIDE_AWAY_PCT`（20%）。擋住之後正前、側邊都沿用當時的距離再加 3 cm 才放行，避免擋／放在幾 ms 內來回跳。
- **減速區**：正前 < `ASSIST_SLOW_CM`（60 cm）時限制前進油門，越近越慢，到 12 cm 剩 `ASSIST_SLOW_MIN_PCT`（30%）；慢慢開時不受影響。
- **側邊待確認先減速**：左前／右前有還沒確認的近距離讀值（`sonarPendingCm()`），前進油門先限制在 `ASSIST_PENDING_CAP_PCT`（40%）；確認了才擋。假回音只會讓車子頓一下。
- **短路煞車**：剛禁止前進的 `ASSIST_BRAKE_MS`（150 ms）內，估計車速 ≥ `ASSIST_BRAKE_MIN_PCT`（40%），而且離上次煞車超過 `ASSIST_BRAKE_REARM_MS`（1 秒）時，L298N 兩支方向腳同為 HIGH（`motorsBrake()`）。第三次 LOG 擋／放來回跳、每次都重新煞車，之後 BROWNOUT 重開機，所以限制頻率。
- 左前或右前 < `ASSIST_WARN_SIDE_CM`（10 cm）：震動提醒。
- 震動有冷卻時間 `RUMBLE_COOLDOWN_MS`，不會一直震。

### 自動避障：狀態機（D19、D20）

```
            任一顆 < 12 cm／卡住
CRUISE ─────────────────────────▶ BACKUP（後退 0.45 秒）
  ▲  │                               │
  │  │ 正前 < 35 cm                  │ 時間到
  │  ▼                               ▼
  │ TURN（原地轉）◀───────────────────┘
  │  │  至少轉 0.2 秒（卡住時 0.9 秒）
  └──┘  正前 > 50 cm、左前右前 > 20 cm，持續 0.15 秒
        轉超過 2 秒仍未脫困 → BACKUP
```

CRUISE 每一圈：

1. 任一顆 < `AUTO_EMERGENCY_CM`（12 cm）→ BACKUP
2. 正前 < `AUTO_FRONT_CM`（35 cm）→ TURN
3. 卡住偵測：有量到 150 cm 內的東西，三個距離卻 `AUTO_NO_PROGRESS_MS`（1.5 秒）都沒變超過 4 cm → 車子沒在動（車角卡在超音波看不到的角度）→ BACKUP，之後至少轉 `AUTO_STUCK_TURN_MS`（0.9 秒）
4. 速度：正前 < `AUTO_SLOW_CM`（90 cm）時從 `AUTO_CRUISE_PCT`（45%）降到 `AUTO_CRUISE_MIN_PCT`（35%）
5. 轉向：左前、右前比 `AUTO_SIDE_CM`（35 cm）近多少，就往另一邊轉多少（每 cm 2.5%，最多 50%）；兩邊都近就看哪邊比較近

轉向方向：往左前、右前比較空的一邊；`AUTO_TURN_MEMORY_MS`（2.5 秒）內剛轉過就沿用上次方向，避免在角落左右來回。`AUTO_STUCK_WINDOW_MS`（6 秒）內後退 3 次也算卡住。

**行為記憶（D20）**：每次開始轉向都記下時間和方向（最近 `AUTO_MEMORY_SIZE` 16 次）。`AUTO_LOOP_WINDOW_MS`（12 秒）內轉了 `AUTO_LOOP_TURNS`（5）次以上 = 在同一區打轉 → 進入 **ESCAPE**：往最近比較少轉的那一邊轉約 `AUTO_ESCAPE_TURN_MS`（1 秒，隨機 0.7～1.3 倍，打破固定路線），轉開後回到直行並清掉記憶。ESCAPE 的離開條件、逾時和 TURN 一樣。LOG 快照的 `esc=` 是開機以來脫困幾次。

車子沒有陀螺儀和輪速編碼器，不知道自己在哪、朝哪，所以記的是「最近做過什麼」，不是「去過哪裡」。之後加 MPU6050 陀螺儀，就能記「哪些方向剛被擋住過」，優先往沒去過的方向（見 decisions.md D20）。

### 模擬器（`tools/autopilot_sim`）

在電腦上編譯車上同一份 `autopilot.cpp`、`config.h`，放進隨機擺柱子、紙箱的 4 m × 3 m 場地跑，統計碰撞次數和走過的面積（越高 = 越少在同一區打轉）；`--manual` 測手動防撞三件事：全速直衝牆／柱子會不會撞、空曠處直線開會不會被誤擋、慢慢開向牆停在多遠。超音波模型含漏回音（`--dropout`）、假回音（左右前 `--ghost` 預設 4%、正前 `--ghost-center` 預設 0.5%，照實車 LOG 假回音幾乎都在左右前）。改 `AUTO_*`／`ASSIST_*` 參數後先跑模擬比較，再上實車。用法寫在 `sim.cpp` 開頭。車速、慣性、回音都是估計值（`--specular` 可改「多斜還收得到回音」），只能比較好壞，最後以實車 LOG 為準。手動防撞在模擬器裡是 `manualDrive()` 的簡化複本，改那邊要一起改。

### 安全保護（優先於所有模式）

| 情況 | 行為 |
|---|---|
| 手把斷線、還在歸零，或剛連上搖桿還沒回中 | 立刻停車、關閉車燈喇叭、回到手動模式 |
| 正在把 LOG 送到電腦（`log dump`） | 停車、回到手動，送完才恢復 |
| 電池 < `BATTERY_LOW_V`（7.0 V） | 手把震動提醒 |
| 電池 < `BATTERY_CRITICAL_V`（6.6 V） | 強制停車並震動 |
| 電池連續 < 6.6 V 達 `BATTERY_CRITICAL_HOLD_MS`（3 秒） | **鎖定停車**，重開機才解除 |

電池電壓有平滑處理，馬達起步時的瞬間壓降不會被誤判成沒電。

**供電保護（D26）**：撞到、頂住、全速起步／反轉時馬達電流暴增，電池被拉低會讓 L298N 的 5V 掉下去、ESP32 BROWNOUT。`battery.cpp` 的取樣工作（核心 1、優先權 5）每 `POWER_SAMPLE_MS`（2 ms）量一次瞬間電壓：低於 `POWER_SAG_V`（6.8 V）就呼叫 `motorsSetPowerScale()` 把 PWM 比例每次減 `POWER_SAG_STEP`（最低 `POWER_SAG_MIN_SCALE` 25%），回到 `POWER_SAG_RELEASE_V`（7.0 V）以上每秒放開 `POWER_SAG_RECOVER_PER_S`。沒接電池時不作用。ADC 只在取樣工作裡讀，`batteryUpdate()` 用它的最新值做平滑。另外主程式送出馬達指令前經過軟啟動（`Ramp`：每秒最多加 `MOTOR_RAMP_UP_PCT_PER_S` %、減速立刻、反轉先停 `MOTOR_REVERSE_PAUSE_MS`），手動模式任一顆超音波 < `ASSIST_NEAR_CM` 時輸出最多 `ASSIST_NEAR_CAP_PCT` %。LOG 快照 `vmin=` 最低瞬間電壓、`pw=` PWM 最低比例；開始壓 PWM 時記 `[power]` 事件。`POWER_SAG_GUARD_ENABLED = false` 時不開取樣工作（D28：比對是否影響藍牙），回到每 100 ms 讀一次、不壓 PWM。

為什麼要鎖定：停車後電池不再出力，電壓會回升到 6.6 V 以上；不鎖定的話車子會「跑 → 壓降 → 停 → 回升 → 又跑」反覆循環，持續過度放電。鎖定後序列埠會印出 `[battery] ... 停車鎖定`。
電壓低於 `BATTERY_ABSENT_V`（5.0 V）視為沒接電池（例如燒錄時只插 USB、電池開關關著），這時不會開車但也不鎖定，打開電池開關就能正常使用。

## 除錯輸出與手把監看網頁

`tools/gamepad_monitor.html` 是測試用的網頁：用電腦版 **Chrome 或 Edge** 直接打開檔案，按「連接 ESP32」選序列埠，就會即時顯示手把的狀態、搖桿值、按鍵、判讀結果（向前、原地右轉……）、左右輪速度、超音波距離與電池，並可下載 LOG。沒有 ESP32 時可以按「示範模式」看畫面。Safari、Firefox 不支援 Web Serial。使用網頁時，Arduino IDE 的序列埠監控視窗要關掉（同一個序列埠只能被一個程式打開）。

`car_main` 每 `DEBUG_STREAM_MS`（100 ms）印一行，空白分隔的 `key=value`：

```
GP pad=1 jl=2 jr=2 pro=0 mode=MAN auto=CRUISE T=0 S=0 zr=0 a=0 b=0 plus=0 cl=0 cr=0 ol=0 or=0 dl=300 dc=300 dr=300 bat=0.43 low=1 crit=1
```

| 欄位 | 意義 |
|---|---|
| `pad` | 1 = 可以開車（手把就緒，且連上後搖桿已回中） |
| `jl`／`jr`／`pro` | 左 Joy-Con／右 Joy-Con／大手把（Switch Pro、Xbox、PS）：0 未連線、1 歸零中、2 就緒；同一時間最多只有一個不是 0 |
| `mode`／`auto` | `MAN` 手動／`AUTO` 自動；自動避障狀態機目前狀態 |
| `T`／`S` | 歸零、死區之後的油門／轉向（−512～512） |
| `zr`／`a`／`b`／`plus` | 加速鍵、喇叭鍵、車燈鍵、切換鍵是否按住（欄位名稱沿用右 Joy-Con 的按鍵） |
| `cl`／`cr` | 左右輪速度指令（%），電池保護覆寫**之前** |
| `ol`／`or` | 實際輸出到 L298N 的速度（%） |
| `dl`／`dc`／`dr` | 左前／正前／右前距離（cm），300 = 沒有回波 |
| `bat`／`low`／`crit` | 電池電壓；是否低於 `BATTERY_LOW_V`；是否觸發停車保護 |
| `ph` | 手機狀態：`off` WiFi 關、`wifi` 熱點開著沒手機、`view` 手機只看、`wait` 遙控中等搖桿回中、`lost` 遙控中但失聯、`ok` 遙控中 |

只插 USB 沒接電池時 `crit=1`，`ol`／`or` 會一直是 0，看 `cl`／`cr` 就知道車子本來要怎麼走。要改欄位時，`car_main.ino` 和網頁的 `parseGp()` 要一起改。

## Flash LOG（`logger.*`，見 decisions.md D16）

車子用電池跑的時候沒接電腦，所以 `car_main` 把事件和狀態快照存在 ESP32 的 Flash（LittleFS），斷電也不會消失，事後插 USB 下載。操作步驟見 `docs/operation.md`。

每行格式：`#開機次數 開機後秒數 種類 內容`，種類 `E` = 事件、`S` = 狀態快照。

```
#12 0.418 E [log] 開機 #12，重開機原因：BROWNOUT（電壓不足：…）；Flash LOG 正常，已用 37 KB；…
#12 6.902 E [gamepad] 右 Joy-Con 已連線：Switch JoyCon Right（model=40）；停止搜尋其他手把。連線時先不要碰搖桿
#12 7.410 E [gamepad] 右 Joy-Con 搖桿歸零完成：油門中心 3、轉向中心 55
#12 9.001 S pad=1 c=JR m=MAN a=CRUISE T=312 S=0 zr=0 o=36/36 d=120/85/300 b=7.62 hz=66 lp=21
#12 12.733 E [assist] 正前 14 cm，禁止前進
```

| 事件標籤 | 什麼時候記 |
|---|---|
| `[log]` | 開機（含**重開機原因**：POWERON 開電源／EN、BROWNOUT 電壓不足、PANIC 當機、WDT 卡住）、LOG 清除、RAM 暫存滿了丟掉多少 |
| `[gamepad]` | 手把連線／斷線／被拒絕、歸零完成或失敗、搖桿回中可以開車、超過 500 ms 沒送資料（附上次震動／寫 Flash 時間）、主動斷開、藍牙沒回應自動重開機（D21） |
| `[mode]` | 手動／自動切換 |
| `[assist]` | 防撞輔助開始禁止前進（含左前／正前／右前距離） |
| `[auto]` | 自動避障狀態變化（CRUISE／BACKUP／TURN，含三個距離） |
| `[battery]` | 開機後第一次出現的電池狀態（沒接電池／低電量／停車保護），以及停車鎖定 |
| `[phone]` | WiFi 熱點開／關、手機連上／離開熱點、收到網頁請求、手機（WebSocket）連線／斷線、開始／停止遙控、搖桿回中、超過 500 ms 沒收到指令（失聯停車）與恢復（附中斷多久，D35） |

快照欄位：`pad` 可以開車、`c` 遙控來源（`JL`／`JR`／`STD` 手把、`PH` 手機，`-` = 沒有）、`m` 模式、`a` 避障狀態、`T`／`S` 搖桿、`zr` 加速、`o` 左／右輪實際輸出 %、`d` 左前／正前／右前 cm、`b` 電池 V、**`hz` 遙控每秒送來幾次新資料**（手把明顯變低 = 藍牙不穩、延遲；手機正常約 20）、**`lp` 這段時間 loop 最久跑了幾 ms**（大於 30 代表有東西卡住，寫 Flash 的那一秒會比較高）、`ph` 手機狀態（同上方 `GP` 行的 `ph`）、`ne` 左前／正前／右前這段時間各漏了幾次回音、`gh` 被擋掉的假回音次數、`esc` 脫困次數、`rb` 這段時間送了幾次震動給手把、`fw` 這段時間單次寫 Flash 最久幾 ms（D21）、`pg` 這段時間手機兩筆搖桿值最久隔幾 ms（D35，正常 50～100，接近 500 就會失聯）。

寫入規則（參數在 `config.h` 的「Flash LOG」）：

- **手把連著時完全不寫 Flash（D22）**：主程式每圈呼叫 `logSetFlashAllowed(!gamepadPresent())`。寫 Flash 時整顆 ESP32 的快取會暫停，實測和藍牙收手把資料同時發生會讓 Joy-Con 資料停住、甚至當機。這段期間 LOG 只留在 RAM，滿了丟最舊的；手把斷線後才照下面的規則寫入。`log dump` 不受影響（會先把暫存寫進 Flash）。
- 先存在 RAM 暫存（`LOG_RAM_BUFFER_BYTES` 32 KB）。車子停住 `LOG_FLUSH_STOPPED_MS`（1 秒）後，有事件、或暫存超過 512 B、或距上次寫入超過 5 秒，就分段寫進 Flash（每圈最多 `LOG_FLUSH_CHUNK_BYTES` 1 KB）。
- 行駛中不寫（寫 Flash 會卡住數 ms～數十 ms）；沒有手把（手機遙控）時暫存超過 `LOG_FORCE_FLUSH_BYTES`（30 KB）才強制寫。滿了就丟掉**最舊**的幾行（留下出事前最近的紀錄），寫入時記一筆丟了多少。
- `/log.txt` 超過 `LOG_FILE_MAX_BYTES`（128 KB）就改名成 `/log_old.txt`，舊的刪掉；最多約 256 KB，可以開車時約 1 小時。
- **重開機補回（D24）**：暫存每次開機都在同一個位址，標頭（位址、長度、內容檢查碼）放在重開機不清除的 noinit 變數。PANIC、看門狗、程式重開機後，下次開機檢查通過就先把上一次還沒寫的內容補寫進 Flash（在新的「開機 #N」那行之前），並記「補回第 #N 次開機…」。BROWNOUT 不一定保得住。
- 還沒寫進 Flash 的會在**斷電**時不見，所以**先關手把、等 2 秒再關電源**。當機（PANIC）的位置另外存在 Flash 的 core dump 分割區（0x3F0000），可以用 esptool `read_flash` 讀出來，再用 `esp-coredump` 和燒錄時的 `car_main.ino.elf` 解讀。

序列埠指令（115200，Arduino IDE 序列埠監控視窗也能打，結尾要換行）：

| 指令 | 作用 |
|---|---|
| `log dump` | 先停車、把暫存寫進 Flash，再送出 `=== LOG DUMP BEGIN boot=… bytes=… ===`、整份 LOG、`=== LOG DUMP END … ===`。送的期間車子強制停車、其他輸出暫停；分段送，不會卡住 loop |
| `log info` | 顯示開機次數、兩個檔案大小、RAM 暫存用量 |
| `log clear` | 刪除兩個檔案與暫存 |
| `log reboot` | 測試用：不寫 Flash 直接重開機，下次開機應出現「補回第 #N 次開機…」（D24） |
| `uturn`／`uturn <ms>` | 顯示／暫時改快速掉頭的轉動時間（D27） |
| `radio bt`／`radio wifi` | 切換無線模式並重開機（D30） |
| `horn`／`horn stop` | 從頭試播喇叭旋律 13 秒（不用連手把、不會動馬達）／停止（D32） |
| `horn vol <1～100>`／`horn pitch <半音>` | 暫時改喇叭音量／音高（負數 = 降低）並試播；重開機回到 `BUZZER_VOLUME_PCT`／`BUZZER_PITCH_SHIFT`。音量調低會變尖 |

監看網頁的「下載車上 LOG」就是送 `log dump`，收完存成 `car_flash_log_<時間>.txt`。

## 手機遙控（`phone.*`，見 decisions.md D18）

沒帶手把時用手機開車，也可以只拿手機看即時 LOG。操作步驟見 `docs/operation.md`。

- ESP32 開 WiFi 熱點 `PHONE_WIFI_SSID`（`manhengwuli-car`）、密碼 `PHONE_WIFI_PASSWORD`（`170170170`），最多 1 支手機連線。網頁在 `http://192.168.4.1`（80 埠，`phone.cpp` 自己用 `MSG_DONTWAIT` 分段送，不會卡 loop；最多 `PHONE_PAGE_SLOTS` 條連線、`PHONE_PAGE_TIMEOUT_MS` 沒送完就關，D28。以前的內建 `WebServer` 手機不收時會卡 loop 最多 10 秒），即時資料走 WebSocket（`PHONE_WS_PORT` 81 埠，`phone.cpp` 自己實作，只支援單一連線與 125 bytes 以內的短訊息）。
- **藍牙／WiFi 二選一（D30，`radio.*`）**：開機時 `radioBegin()` 從 NVS 讀出模式。
  - 藍牙模式（預設）：不呼叫 `phoneBegin()`，WiFi 完全不開，`phoneUpdate()` 什麼都不做。
  - WiFi 模式：開熱點、天線固定 WiFi 優先，`gamepadSetAccepting(false)` 不搜尋、不接受手把。
  - 長按 `PIN_RADIO_BUTTON`（GPIO 23，接 GND）`RADIO_BUTTON_HOLD_MS` 1 秒 → `radioSwitchTo()`：停車、存 NVS、`logFlushAll()`、`phonePrepareRestart()`、重開機。序列埠 `radio bt`／`radio wifi` 也可以切換。
  - `RADIO_BUTTON_INSTALLED = false`（按鈕還沒裝）：一律藍牙模式，不讀按鈕、不接受切換指令。
  - 開機後要先讀到按鈕「放開」才開始算長按：按鈕接錯（四腳按鈕接到內部常通的兩腳）時 GPIO 一直是 LOW，不擋的話每次開機 1 秒就切換、重開機；一直按著超過 3 秒會記 LOG「接線可能接錯」。按下、放開都記 `[radio]` LOG，方便確認接線。
  - 為什麼要重開機：執行中關 WiFi 會讓系統當機（D24），所以 WiFi 開了就不關；所有 `ESP.restart()` 前都要先呼叫 `phonePrepareRestart()`，拿掉 `esp_restart()` 裡的 `esp_wifi_stop`。
  - D18／D24／D29 的手機、手把互斥邏輯（只看 LOG、暫停搜尋手把、天線優先權切換）都拿掉了。
- 手機的搖桿狀態也用 `GamepadState`，主程式的混控、防撞、自動避障、電池保護完全共用。
- 送資料給手機先排進 `PHONE_TX_BUFFER_BYTES`（8 KB）的佇列，再用 `send(MSG_DONTWAIT)` 送出；佇列滿了就丟掉新的 LOG／狀態，網頁會顯示漏掉多少。手機一連上先補送最近 `PHONE_LOG_HISTORY_BYTES`（3 KB）的 LOG。
- 改網頁直接改 `phone_page.h`（HTML／CSS／JS 都在裡面）。

通訊格式（文字訊息，第一個字元是類型）：

| 方向 | 訊息 | 意義 |
|---|---|---|
| 手機 → 車 | `c <油門> <轉向> <加速> <喇叭>` | 遙控中每 `PHONE_CONTROL_INTERVAL_MS`（50 ms）一次；油門／轉向 −512～512，加速、喇叭 0／1（喇叭按住時是 1，D31；少了喇叭欄位當作 0） |
| 手機 → 車 | `l` | 大燈開／關（D34；遙控中才有效）。狀態 JSON 多了 `hl`（大燈）、`rl`（倒車燈） |
| 手機 → 車 | `m`／`u`／`x`／`p` | 切換模式／掉頭（D27）／停止遙控／心跳（沒在遙控時每秒一次） |
| 車 → 手機 | `k <JSON>` | 連上時送一次：防撞距離、送指令間隔、熱點名稱 |
| 車 → 手機 | `l <一行 LOG>` | 事件與狀態快照，格式和 Flash LOG 相同 |
| 車 → 手機 | `s <JSON>` | 每 200 ms 的車子狀態：`src` 遙控來源、`pad` 手把在線、`ph` 手機狀態、`mode`／`auto`、`T`／`S`、`dl`／`dc`／`dr`、`cl`／`cr`、`ol`／`or`、`bat`／`low`／`crit`、`as` 防撞禁止前進中、`ut` 掉頭階段 |
| 車 → 手機 | `v <ms>`／`i <訊息>` | 震動／提示訊息 |
| 車 → 手機 | `a` | 收到搖桿值的回應（D35），讓 TCP ACK 立刻送回手機；網頁不用處理 |

安全規則：

| 情況 | 車子的反應 |
|---|---|
| 按「開始遙控」、或失聯超過 1.5 秒（`PHONE_RESUME_NO_CENTER_MS`）後恢復 | 先收到搖桿回中（油門、轉向都是 0）才能開；1.5 秒內恢復直接接著開（D35） |
| 遙控中超過 `PHONE_CONTROL_TIMEOUT_MS`（500 ms，D35）沒收到 `c` | 停車、回到手動，LOG 記「沒收到手機指令，當作失聯」 |
| 網頁切到背景、鎖螢幕、關閉 | 網頁送 `x` 停止遙控；就算沒送出，500 ms 後也會停車 |
| 重新載入網頁 | 先停止遙控、停車，再送網頁 |
| 手機超過 `PHONE_CLIENT_TIMEOUT_MS`（5 秒）沒送任何訊息 | 斷開連線，重新接受手把 |

## 參數調整指南

所有參數都在 `config.h`。調整後請把結果記到 `docs/testing.md`。

| 現象 | 調整 |
|---|---|
| 某一側前後相反 | `LEFT_MOTOR_INVERTED`／`RIGHT_MOTOR_INVERTED` 改 true |
| 車子走不直 | 較快那側的 `*_TRIM` 調小（例如 0.95） |
| 低速時馬達只嗡嗡叫不轉 | `MOTOR_MIN_PWM` 調大 |
| 放開搖桿車子還會動 | 先確認連線時沒碰搖桿（看監看網頁或序列埠的歸零中心）；仍會動再把 `STICK_DEADZONE` 調大 |
| 一直「歸零失敗」 | 手把放桌上別碰；仍失敗就把 `STICK_CENTER_MAX_SPREAD` 調大 |
| 防撞煞車太晚撞到牆 | 先看 LOG 的 `ne`（漏回音很多 → 檢查超音波角度、換模組）；再把 `ASSIST_STOP_CM`／`ASSIST_SLOW_CM` 調大 |
| 靠牆邊開時一直被擋住不能前進 | `ASSIST_SIDE_STOP_CM`／`ASSIST_SIDE_STOP_MAX_CM` 調小 |
| 路中間沒東西也會停 | 下載 LOG 看 `[assist]` 的三個距離和快照的 `gh`：某一顆常常單獨很近 → 那顆歪了，先固定好；仍會發生再把 `SONAR_JUMP_CM` 調小 |
| 手動直直衝還是撞上 | 看 LOG 快照正前的 `ne`：接近每秒 16 次 = 正前幾乎都收不到回音（多半是沒固定、角度歪），程式救不了，先固定；再把 `ASSIST_STOP_CM`／`ASSIST_SLOW_CM` 調大 |
| 開機原因常出現 BROWNOUT | 檢查電源線、杜邦線有沒有鬆（撞擊會鬆）、470µF 電容；短路煞車可把 `ASSIST_BRAKE_MIN_PCT` 調高或 `ASSIST_BRAKE_MS` 調短 |
| 慢慢開還是離很遠就停 | `ASSIST_STOP_MIN_CM` 調小 |
| 自動模式在同一區繞來繞去 | 看快照 `esc` 有沒有增加；`AUTO_LOOP_TURNS` 調小、`AUTO_ESCAPE_TURN_MS` 調大 |
| 搖桿推到底還不是全速（監看網頁的 T／S 到不了 ±512） | `STICK_FULL_TRAVEL_JOYCON`／`STICK_FULL_TRAVEL_STANDARD` 調小 |
| 車子整體太慢 | 先看電池（低於 7.4 V 就充電；L298N 本身會吃掉約 2 V），再把 `SPEED_LIMIT_NORMAL_PCT` 調高 |
| 自動模式太早轉彎、在空曠處也一直轉 | `AUTO_FRONT_CM` 調小 |
| 自動模式撞到柱子、紙箱角 | `AUTO_SIDE_CM` 調大、`AUTO_CRUISE_PCT` 調小；先用 `tools/autopilot_sim` 比較 |
| 自動模式沒卡住也一直倒車轉半圈 | 卡住偵測誤判（貼牆平行開）：`AUTO_NO_PROGRESS_MS` 調長 |
| 轉開之後要等一下才直行 | `SONAR_DROPOUT_HOLD_MS` 調短 |
| 自動模式原地轉不動 | `AUTO_TURN_PCT` 調大 |
| 快速掉頭轉不到／轉過頭 | 序列埠送 `uturn <ms>` 試（轉不到就加大），試準了寫回 `UTURN_SPIN_MS`；看 LOG `[uturn]` 的電壓與實際轉動 ms、快照 `pw`（被壓 PWM 會轉不夠） |
| 快速掉頭時車角刮到牆 | `UTURN_BACKUP_CM` 調大或 `UTURN_BACKUP_MS` 調長 |
| 超音波讀值亂跳 | 確認接線與分壓；看 LOG 的 `ne` 哪一顆漏最多，和其他顆互換找出壞模組 |
| 手把操作有延遲 | 下載 Flash LOG 看快照的 `hz`（手把更新次數）和 `lp`（loop 最長耗時）：`hz` 低是藍牙問題（距離、干擾、電量），`lp` 高是程式卡住 |
| 手機遙控常常「失聯，已停車」 | 看快照的 `pg`（兩筆搖桿值最久隔多久）和 `fw`、`lp`：`fw`／`lp` 大是車子自己卡住；都小但 `pg` 大是 WiFi（先靠近、關掉手機的行動數據）。D35 已經改成 500 ms、車子會立刻回 ACK、遙控中不寫 Flash |
| 手機網頁顯示「漏掉 … bytes 的 LOG」 | 手機網路太慢：`PHONE_TX_BUFFER_BYTES` 調大，或 `PHONE_STATUS_MS` 調長 |
| LOG 一直出現「RAM 暫存滿了」 | 自動模式跑很久沒停車：`LOG_RAM_BUFFER_BYTES` 調大，或 `LOG_SNAPSHOT_DRIVE_MS` 調長 |

## 待辦

- [x] 第一次編譯 `car_main`（2026-11-04，無錯誤）
- [x] 用 `test_gamepad` 確認雙 Joy-Con 的 A/B、ZR、「＋」、搖桿方向與震動（2026-11-04）
- [ ] 燒錄 D15／D16 版 `car_main`：單支 Joy-Con 與大手把能開、第二支被拒絕、延遲有沒有改善；Flash LOG 能下載
- [ ] 用 `test_gamepad` 確認左 Joy-Con、大手把（Xbox、PS、Switch Pro）的搖桿方向與按鍵對應
- [ ] 燒錄 D18 版 `car_main`：手機能連、能開、看得到即時 LOG；鎖螢幕 1 秒內停車；手把連上時手機被斷開、手把斷線後熱點重新出現
- [x] 超音波漏回音處理（D19 改用「漏回音保持」，不用中位數濾波）
- [ ] 燒錄 D19／D20 版 `car_main`：實車跑自動模式、手動直衝牆／柱子、空曠處直線開，下載 LOG 看 `ne`、`gh`、`esc`、`[assist]`、`[auto]`
- [ ] （D20 第二步）加 MPU6050 陀螺儀，自動模式改記「哪些方向被擋住過」
- [ ] 自動模式加「手動接管」：自動模式中推搖桿就暫時改為手動
- [ ] （選配）喇叭：`FEATURE_BUZZER` 已開（D31），裝好蜂鳴器後實測
- [ ] 車燈（D34，`FEATURE_LIGHTS` 已開）：大燈手把／手機開關、倒車燈後退自動亮，實測
