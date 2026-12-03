// config.h — 全車設定的唯一來源：腳位、功能開關、可調參數
//
// 修改腳位時，請同步更新：
//   1. docs/hardware.md 的腳位表
//   2. firmware/tests/ 底下各測試程式開頭的腳位常數
#pragma once

// ===== 功能開關（1 = 啟用，0 = 停用）=====
#define FEATURE_BATTERY_MONITOR 1  // 電池電壓監測（GPIO 39，需 20kΩ + 10kΩ 分壓）
#define FEATURE_LIGHTS 1           // 選配：大燈（手動開關）、倒車燈（後退自動亮），D34
#define FEATURE_BUZZER 1           // 選配：蜂鳴器喇叭（GPIO 22；純手動，按住喇叭鍵才響，D31）
#define DEBUG_SERIAL 1             // 每 200 ms 在序列埠印出狀態（給人看）
#define DEBUG_STREAM 1             // 每 DEBUG_STREAM_MS 印一行「GP ...」給 tools/gamepad_monitor.html 讀
#define FEATURE_FLASH_LOG 1        // 把事件與狀態快照存到 ESP32 的 Flash，事後插 USB 用監看網頁下載（見 logger.h）
#define FEATURE_PHONE 1            // 手機遙控：開 WiFi 熱點，手機瀏覽器當搖桿並即時看 LOG（見 phone.h、decisions.md D18）

// ===== 腳位：L298N 馬達驅動 =====
// 左側兩顆馬達並聯接 A 通道（OUT1/OUT2），右側兩顆並聯接 B 通道（OUT3/OUT4）
constexpr int PIN_ENA = 25;  // 左側速度（PWM），需拔掉 ENA 跳線帽
constexpr int PIN_IN1 = 26;  // 左側方向
constexpr int PIN_IN2 = 27;
constexpr int PIN_ENB = 33;  // 右側速度（PWM），需拔掉 ENB 跳線帽
constexpr int PIN_IN3 = 32;  // 右側方向
constexpr int PIN_IN4 = 13;

// ===== 腳位：HC-SR04 超音波 ×3 =====
// Echo 輸出 5 V，必須經 1kΩ + 2kΩ 分壓後才能接 ESP32
// Echo 用 GPIO 34～36：只能輸入的腳位，剛好拿來讀訊號
constexpr int PIN_TRIG_LEFT = 16;
constexpr int PIN_ECHO_LEFT = 34;
constexpr int PIN_TRIG_CENTER = 17;
constexpr int PIN_ECHO_CENTER = 35;
constexpr int PIN_TRIG_RIGHT = 18;
constexpr int PIN_ECHO_RIGHT = 36;

// ===== 腳位：電池電壓 =====
// 電池正極 → 20kΩ → GPIO 39 → 10kΩ → GND（電壓除以 3，8.4 V → 2.8 V）
constexpr int PIN_BATTERY = 39;  // ADC1，只能輸入

// ===== 腳位：選配 =====
constexpr int PIN_HEADLIGHT = 19;     // 車頭大燈：8 mm 黃光 LED ×2，各串 220Ω，經 S8050 從 5 V 供電（D34）
constexpr int PIN_REVERSELIGHT = 21;  // 車尾倒車燈：8 mm 黃光 LED ×1，串 150Ω 直接接 GPIO（D34）
constexpr int PIN_BUZZER = 22;      // 5 V 蜂鳴器，經 S8050 驅動（D31）

// ===== 車燈（FEATURE_LIGHTS，D34）=====
// 大燈：按車燈鍵（右 Joy-Con B、左 Joy-Con ↓、大手把 B）或手機「大燈」切換開關；遙控斷線也維持原狀
// 倒車燈：車子往後走（兩側都 ≤ 0 且合計 < 0）就自動亮；原地轉不亮。放開後保留一下，避免來回切換時閃爍
constexpr unsigned long REVERSE_LIGHT_HOLD_MS = 300;

// ===== 喇叭（FEATURE_BUZZER，D31／D32）=====
// false = 有源蜂鳴器（背面封膠）：按住只會單音嗶，音量只能靠硬體調
// true  = 無源蜂鳴器（背面看得到電路板）：按住播台灣垃圾車的〈給愛麗絲〉，音量可用 BUZZER_VOLUME_PCT 調
// 裝錯種類：有源設成 true 會變成沙沙聲；無源設成 false 只會「喀」一聲
constexpr bool BUZZER_PASSIVE = true;           // 2026-12-02 換成無源（原本的有源播不出旋律）
// 音量（只對無源有效）：1～100，用 PWM 占空比調，100 = 占空比 50%。
// 注意：調小不只變小聲，聲音也會變尖、變薄（細方波的高頻泛音多）。2026-12-02 用 30 聽起來太尖 → 改 100。
// 還是太大聲，建議在蜂鳴器 ＋ 串一顆 47～100Ω（音色不變），或用序列埠「horn vol <n>」邊聽邊試
constexpr int BUZZER_VOLUME_PCT = 100;
// 音高偏移（半音）：負數 = 整首降低，例如 -5 = 再降純四度。序列埠「horn pitch <n>」可以邊聽邊試
constexpr int BUZZER_PITCH_SHIFT = 0;
constexpr unsigned long BUZZER_TEST_MS = 13000;  // 序列埠「horn」試播多久（約兩遍），不用連手把
constexpr unsigned long BUZZER_MELODY_UNIT_MS = 130;  // 一個十六分音符幾 ms：越小越快
constexpr unsigned long BUZZER_NOTE_GAP_MS = 20;      // 每個音尾巴的空白，讓連續的音分得開
constexpr int BUZZER_LEDC_CHANNEL = 4;  // arduino-esp32 2.x 用：馬達用 LEDC 0、1（計時器 0），蜂鳴器用 4（計時器 2），頻率互不影響

// ===== 無線模式按鈕（D30）=====
// 藍牙（手把）和 WiFi（手機）一次只開一種；長按車上的按鈕切換（會重開機）。見 radio.h
// false = 按鈕還沒裝：一律藍牙模式，WiFi 完全不開
constexpr bool RADIO_BUTTON_INSTALLED = true;   // 2026-12-02 按鈕已裝（GPIO 23 ↔ GND，四腳按鈕接對角）
constexpr int PIN_RADIO_BUTTON = 23;  // 按鈕一腳接 GPIO 23、一腳接 GND（用內建上拉，不用電阻）
constexpr int PIN_STATUS_LED = 2;     // 板載藍色 LED：亮 = WiFi 模式、滅 = 藍牙模式、按住按鈕時快閃
constexpr unsigned long RADIO_BUTTON_HOLD_MS = 1000;  // 要按住這麼久才切換（避免撞到東西誤觸）

// ===== 馬達 =====
constexpr int PWM_FREQ_HZ = 1000;
constexpr int PWM_RESOLUTION_BITS = 8;
constexpr int PWM_MAX = 255;
// 低於這個 PWM，TT 馬達通常轉不動（待實測調整）
constexpr int MOTOR_MIN_PWM = 80;
// 接線後若某一側前後相反，改成 true 即可，不用重新接線
constexpr bool LEFT_MOTOR_INVERTED = false;
constexpr bool RIGHT_MOTOR_INVERTED = false;
// 走不直時微調：較快的那一側調小，例如 0.95
constexpr float LEFT_TRIM = 1.0f;
constexpr float RIGHT_TRIM = 1.0f;

// ===== 手動模式 =====
constexpr int SPEED_LIMIT_NORMAL_PCT = 85;  // 平常的速度上限（2026-11-25 由 60 調高：實測太慢）
constexpr int SPEED_LIMIT_BOOST_PCT = 100;  // 按住加速鍵時的速度上限
// 搖桿死區：歸零後離中心小於這個值當作 0（原始讀值單位，滿刻度約 ±512）。
// 2026-11-25 實測左 Joy-Con 放開後每次回到的位置差 ±35，偶爾到 50，40 不夠 → 車子會自己慢慢轉
constexpr int STICK_DEADZONE = 60;
// 搖桿推到底時離中心多遠就算 100%（原始讀值單位）。超過死區後在「死區～這個值」之間線性放大到 ±512
// 2026-11-25 實測左 Joy-Con 離中心只有約 ±380（上 −469、下 +294、中心約 −88），以前假設 ±512，
// 所以往前最多只到 90%、往後只到 64%。取 340 留一點餘裕，斜推也推得到 100%
constexpr int STICK_FULL_TRAVEL_JOYCON = 340;
constexpr int STICK_FULL_TRAVEL_STANDARD = 480;  // 大手把（Switch Pro、Xbox、PS），待實測
// Switch 手把（Joy-Con、Switch Pro）連線時會持續送資料（約 60 次／秒）。超過這麼久沒收到新資料，
// 就當作手把失聯、停車（2026-11-25 實測：手把資料停了 70 秒，Bluepad32 卻沒有回報斷線）
constexpr unsigned long PAD_DATA_TIMEOUT_MS = 500;
// 失聯後自動恢復（D21）：2026-12-02 實測右 Joy-Con 停車時資料突然停住、之後再也沒恢復，Bluepad32 也一直
// 回報已連線 → 整台不能控制，只能關電。資料停了這麼久還沒恢復，就主動斷開手把，讓它可以重新連線
constexpr unsigned long PAD_STALL_DISCONNECT_MS = 1500;
// 要求斷開後過了這麼久，Bluepad32 還是回報已連線（藍牙沒有回應）→ 把 LOG 寫進 Flash 後自動重開機（車子本來就停著）
constexpr unsigned long PAD_DISCONNECT_WAIT_MS = 1000;  // 實測兩次都斷不開，縮短讓車子早點重開機恢復
// WiFi 模式（D33）：每隔這麼久確認一次藍牙沒在搜尋手把（搜尋會搶天線，手機連不上熱點、網頁載不完）
constexpr unsigned long GAMEPAD_SCAN_CHECK_MS = 2000;
// D39：WiFi 模式把藍牙控制器整個關掉（BTstack hci_power_control(OFF) → esp_bt_controller_disable）。
// 只是「不搜尋」的話藍牙控制器還開著，和 WiFi 共用天線輪流用（共存），2026-12-03 #171 手機訊號 -45 dBm
// 指令還是常常晚 1～4.6 秒到。開機後等藍牙初始化完成（最多等 GAMEPAD_BT_OFF_DELAY_MS 之後）再關。
// 改回 false：WiFi 模式藍牙維持開著（D33 以前的做法）
constexpr bool WIFI_MODE_BLUETOOTH_OFF = true;
constexpr unsigned long GAMEPAD_BT_OFF_DELAY_MS = 2000;
// 連線時自動歸零：手把連上後取這段時間的平均當中心點，歸零完成前車子不會動
constexpr unsigned long STICK_CENTER_SAMPLE_MS = 500;
constexpr int STICK_CENTER_MAX_SPREAD = 40;   // 取樣期間變化超過這個值 → 判定搖桿在動，重新取樣
constexpr int STICK_CENTER_MAX_OFFSET = 150;  // 中心偏超過這個值 → 判定有人推著搖桿，重新取樣（實測右 Joy-Con 約 +60）
// 單支 Joy-Con 直握：同一支搖桿上下 = 油門、左右 = 轉向（見 docs/decisions.md D15）
// 方向相反就改成 true。標註「實測」的是 2026-11-04 用 test_gamepad 確認過的，「推算」的還沒實測
constexpr bool JOYCON_LEFT_THROTTLE_INVERTED = false;   // 左 Joy-Con 往上推應該前進（實測）
constexpr bool JOYCON_LEFT_STEER_INVERTED = false;      // 左 Joy-Con 往右推應該右轉（推算）
constexpr bool JOYCON_RIGHT_THROTTLE_INVERTED = false;  // 右 Joy-Con 往上推應該前進（推算）
constexpr bool JOYCON_RIGHT_STEER_INVERTED = false;     // 右 Joy-Con 往右推應該右轉（實測）

// ===== 防撞輔助（手動模式）=====
// 2026-12-01 改版（見 decisions.md D19）：以前只在正前 < 25 cm 時把油門歸零（馬達滑行），
// 實測車子還是撞上去——主因是超音波常漏回音（見下方 SONAR_DROPOUT_HOLD_MS），其次是全速滑行停不住
// 2026-12-01 第二版（使用者：「要真的快撞到才停」，路中間常誤停）：停車距離依車速，側邊門檻降到 10 cm
constexpr int ASSIST_STOP_CM = 30;       // 全速（100%）時，正前方小於此距離就禁止前進（D20 第一版 25 太晚，第三次 LOG 撞上 → 30）
constexpr int ASSIST_STOP_MIN_CM = 12;   // 幾乎停著時的停車距離；中間依估計車速線性內插
constexpr int ASSIST_SLOW_CM = 60;       // 正前方小於此距離：限制前進速度，越近越慢（只影響開很快的時候；D20 第一版 45 → 60）
constexpr int ASSIST_SLOW_MIN_PCT = 30;  // 到 ASSIST_STOP_MIN_CM 時前進油門最多剩這麼多 %（太低 TT 馬達會轉不動）
constexpr unsigned long ASSIST_SPEED_TAU_MS = 300;  // 估計車速：輸出改變後，車速大約這麼久跟上（TT 馬達加速＋滑行）
constexpr int ASSIST_SIDE_STOP_CM = 10;  // 幾乎停著時，左前／右前小於此距離：除非往另一邊轉，否則禁止前進（超音波要連續兩次量到，見 SONAR_JUMP_CM）
constexpr int ASSIST_SIDE_STOP_MAX_CM = 20;  // 全速時的側邊距離（中間依估計車速內插；全速只看 10 cm 車角會先撞到）
constexpr int ASSIST_SIDE_AWAY_PCT = 20; // 「往另一邊轉」：轉向量至少要這麼多 %
// 左前／右前有「還在等確認」的近距離讀值（可能是假回音、也可能是剛出現的柱子）：先把前進油門限制在這個 %，
// 確認了才擋。假回音只會讓車子頓一下，不會停；真的柱子則是減速後才撞到門檻
constexpr int ASSIST_PENDING_CAP_PCT = 40;
constexpr int ASSIST_WARN_SIDE_CM = 10;  // 左前／右前小於此距離：震動提醒
constexpr unsigned long ASSIST_BRAKE_MS = 150;  // 開始禁止前進時，先短路煞車這麼久（L298N 兩腳同為 HIGH），比滑行停得快
constexpr int ASSIST_BRAKE_MIN_PCT = 40;  // 估計車速低於這個 % 就不煞車（慢慢靠近時不用急煞）
// 兩次短路煞車至少間隔這麼久（第三次 LOG：擋住／放行在幾 ms 內來回跳，每次都重新煞車，之後 BROWNOUT 重開機）
constexpr unsigned long ASSIST_BRAKE_REARM_MS = 1000;
constexpr int RUMBLE_WARN_MS = 200;
constexpr int RUMBLE_COOLDOWN_MS = 600;  // 兩次震動之間至少間隔
// 手把震動開關（D23）：2026-12-02 LOG 顯示送震動指令給右 Joy-Con 後，ESP32 藍牙會卡死（資料停住、斷不開，
// 甚至當機），而且使用者回報 Joy-Con 從來沒震過 → 先關掉。false = 連線時不送「開啟震動」(0x48)，
// 防撞、低電量也不送震動給手把（手機網頁的震動照常）。確認原因後要再試，改成 true
constexpr bool GAMEPAD_RUMBLE_ENABLED = false;

// ===== 快速掉頭（D27，手動模式按 X／手機「掉頭」；流程見 uturn.cpp）=====
// 沒有陀螺儀，用「原地轉固定時間」當作 180 度：UTURN_SPIN_MS 一定要在實際場地的地上校正
// （序列埠送「uturn 650」可以不重新燒錄就改，試準了再寫回這裡）。之後加 MPU6050 再改成量角度
constexpr int UTURN_SPIN_PCT = 70;               // 原地轉的速度（左右輪一前一後）
// 2026-12-02 實測：650 ms（7.7 V 時實轉約 620 ms）只轉了約 50 度。扣掉軟啟動 0.23 秒加速，推算 180 度約 2000 ms
// 2026-12-02 實測：2000 ms 轉了約 360 度 → 扣掉軟啟動約 0.12 秒的損失，180 度約 1050 ms
constexpr unsigned long UTURN_SPIN_MS = 1050;    // 轉 180 度要多久（依 2000 ms ≈ 360 度推算，再實測微調）
constexpr unsigned long UTURN_SPIN_MIN_MS = 150; // 序列埠調整的範圍
constexpr unsigned long UTURN_SPIN_MAX_MS = 3000;
constexpr float UTURN_REF_V = 7.4f;              // UTURN_SPIN_MS 是在這個電池電壓下量的；電壓越低轉越久
constexpr float UTURN_V_SCALE_MIN = 0.8f;        // 電壓補償倍率的範圍（只插 USB、讀值怪時不會轉太久）
constexpr float UTURN_V_SCALE_MAX = 1.3f;
// 先停穩：車速估計 ≥ UTURN_SETTLE_MIN_PCT 才需要；從全速直接單邊倒轉電流很大（曾 BROWNOUT）。
// 車速 ≥ ASSIST_BRAKE_MIN_PCT 時先短路煞車 ASSIST_BRAKE_MS（和防撞共用 ASSIST_BRAKE_REARM_MS 限頻）
constexpr int UTURN_SETTLE_MIN_PCT = 10;
constexpr unsigned long UTURN_SETTLE_MS = 250;
// 任一顆超音波小於此距離：先倒退一點再轉（原地轉時車角會掃一圈，貼著牆會刮到）
constexpr int UTURN_BACKUP_CM = 10;
constexpr int UTURN_BACKUP_PCT = 50;
constexpr unsigned long UTURN_BACKUP_MS = 300;
constexpr unsigned long UTURN_FINISH_MS = 150;   // 轉完停一下再接回搖桿（不用回中，搖桿推著就直接往新方向開）
constexpr int UTURN_STEER_PICK_PCT = 20;         // 按下時搖桿往左／右推超過這個 % 就往那邊轉，否則往比較空的那邊

// ===== 超音波 =====
constexpr int SONAR_INTERVAL_MS = 30;               // 輪流觸發的間隔，避免互相干擾（正前每 60 ms、左右前每 120 ms 更新一次）
constexpr unsigned long SONAR_TIMEOUT_US = 20000;   // 約 3.4 m，超過視為沒有障礙物
constexpr int SONAR_MAX_CM = 300;                   // 沒收到回波時回報的距離
// D36：HC-SR04 最近只量得到 2 cm（回波 116 µs）。比這更短的回波是雜訊（2026-12-03 LOG：右前在空地上讀到 0 cm、
// 防撞「禁止前進」17 次裡 10 次是右前 0 cm，車子開一開就被擋），當作沒收到回波（會套用漏回音保持）、算進 gh
constexpr int SONAR_MIN_VALID_CM = 2;
// 漏回音保持：2026-12-01 LOG 顯示車子斜著靠近牆、柱子時常常收不到回音（例如 正前 300 → 半秒後 17 cm），
// 以前當作「前面很空」照衝。現在沒收到回波時，若這顆在 SONAR_DROPOUT_HOLD_MS 內量到過小於 SONAR_HOLD_MAX_CM 的東西，
// 就沿用那個距離。調太長 → 轉開之後要多等一下才會恢復直行
constexpr unsigned long SONAR_DROPOUT_HOLD_MS = 400;
constexpr int SONAR_HOLD_MAX_CM = 150;
// 三顆超音波都這麼久沒收到任何回音 → 記 LOG 提醒（超音波沒電／GND 沒接，D29）。室內幾乎不可能三顆都量不到
constexpr unsigned long SONAR_SILENT_WARN_MS = 3000;
// 假回音確認（只用在左前、右前）：讀值比目前距離突然近超過 SONAR_JUMP_CM，要 SONAR_CONFIRM_WINDOW_MS 內同一顆
// 再量到（差 SONAR_CONFIRM_TOL_CM 以內）才採用，中間漏回音沒關係。
// 2026-12-01 第二次 LOG：沒固定好的超音波常單獨讀到 9～13 cm（照到輪子、地板或別顆的殘響）→ 路中誤停、自動一直後退。
// 正前不做確認：第三次 LOG 正前漏回音很多，要確認反而讓真的障礙物到 7～13 cm 才擋（D20 第一版的錯誤）
constexpr int SONAR_JUMP_CM = 25;
constexpr int SONAR_CONFIRM_TOL_CM = 15;
constexpr unsigned long SONAR_CONFIRM_WINDOW_MS = 400;

// ===== 自動避障（距離單位 cm、速度單位 %；邏輯見 autopilot.cpp、decisions.md D19）=====
// 2026-12-01 改版：用 tools/autopilot_sim 模擬調過，實車還要再調
constexpr int AUTO_EMERGENCY_CM = 12;  // 任一顆小於此距離：後退再轉
constexpr int AUTO_FRONT_CM = 35;      // 正前方小於此距離：原地轉向
constexpr int AUTO_CLEAR_MARGIN_CM = 15;  // 轉向時，正前方要比 AUTO_FRONT_CM 再多這些才算轉開
constexpr int AUTO_SIDE_CM = 35;       // 左前或右前小於此距離：往另一邊修正，越近修越多
constexpr int AUTO_SIDE_CLEAR_CM = 20; // 轉向時，左前、右前也要大於此距離才算轉開（車角才不會掃到柱子）
constexpr int AUTO_STEER_GAIN_X10 = 25;  // 側邊每近 1 cm，轉向多 2.5 %
constexpr int AUTO_STEER_MAX_PCT = 50;
constexpr int AUTO_SLOW_CM = 90;       // 正前方小於此距離開始減速（減速才來得及量到、停得住）
constexpr int AUTO_CRUISE_PCT = 45;    // 前方淨空時的速度（模擬比較 45／55／65，45 碰撞最少）
constexpr int AUTO_CRUISE_MIN_PCT = 35;  // 接近 AUTO_FRONT_CM 時的速度
constexpr int AUTO_TURN_PCT = 60;
constexpr int AUTO_BACKUP_PCT = 50;
constexpr unsigned long AUTO_BACKUP_MS = 450;
constexpr unsigned long AUTO_TURN_MIN_MS = 200;       // 至少轉這麼久才檢查有沒有轉開（以前一進 TURN 3 ms 就又直行，一直撞同一根柱子）
constexpr unsigned long AUTO_TURN_EXTRA_MS = 150;     // 轉開之後再多轉這麼久，讓車角離開障礙物
constexpr unsigned long AUTO_TURN_TIMEOUT_MS = 2000;  // 轉太久還沒脫困就再後退一次
constexpr unsigned long AUTO_TURN_MEMORY_MS = 2500;   // 上次轉完這麼久之內再遇到障礙，沿用同一個轉向（避免在角落左右來回）
constexpr unsigned long AUTO_STUCK_WINDOW_MS = 6000;  // 這段時間內後退 AUTO_STUCK_BACKUPS 次 → 判定卡住
constexpr int AUTO_STUCK_BACKUPS = 3;
constexpr unsigned long AUTO_STUCK_TURN_MS = 900;     // 卡住時至少轉這麼久（約半圈，實車要校正）
// 沒在前進：直行時有量到東西（< AUTO_NO_PROGRESS_MAX_CM），三個距離卻 AUTO_NO_PROGRESS_MS 都沒變超過 AUTO_NO_PROGRESS_CM
// → 車角卡在柱子、紙箱角或牆上（那個角度超音波收不到回音）→ 當作卡住，後退轉半圈
// 貼著牆平行直走時側邊距離也可能不變而誤判（只會多倒車轉一次）；太常誤判就把 MS 調長
constexpr unsigned long AUTO_NO_PROGRESS_MS = 1500;
constexpr int AUTO_NO_PROGRESS_CM = 4;
constexpr int AUTO_NO_PROGRESS_MAX_CM = 150;
// 行為記憶（D20，2026-12-01）：記住最近幾次轉向，AUTO_LOOP_WINDOW_MS 內轉了 AUTO_LOOP_TURNS 次以上 = 在同一區打轉
// → 往最近比較少轉的那邊轉約 AUTO_ESCAPE_TURN_MS（隨機 0.7～1.3 倍）離開
constexpr int AUTO_MEMORY_SIZE = 16;
constexpr unsigned long AUTO_LOOP_WINDOW_MS = 12000;
constexpr int AUTO_LOOP_TURNS = 5;
constexpr unsigned long AUTO_ESCAPE_TURN_MS = 1000;

// ===== 電池（2S 18650：滿電 8.4 V）=====
constexpr float BATTERY_DIVIDER_RATIO = 3.0f;  // (20k + 10k) / 10k
constexpr float BATTERY_LOW_V = 7.0f;          // 3.5 V／顆：手把震動提醒
constexpr float BATTERY_CRITICAL_V = 6.6f;     // 3.3 V／顆：停車保護電池（LG MJ1 沒有保護板）
constexpr unsigned long BATTERY_CRITICAL_HOLD_MS = 3000;  // 連續低於 CRITICAL 這麼久就鎖定停車，重開機才解除
constexpr float BATTERY_ABSENT_V = 5.0f;       // 低於此值視為沒接電池（只插 USB），不鎖定

// ===== 供電保護（D26：撞到、頂住時馬達電流暴增 → 電池電壓被拉低 → L298N 的 5V 掉下去 → ESP32 BROWNOUT）=====
// 電池電壓每 POWER_SAMPLE_MS 量一次（獨立的工作，不受 loop 被超音波卡住影響）；
// 瞬間電壓低於 POWER_SAG_V 就把馬達 PWM 往下壓（每次量到再壓 POWER_SAG_STEP，最低 POWER_SAG_MIN_SCALE），
// 回到 POWER_SAG_RELEASE_V 以上再以每秒 POWER_SAG_RECOVER_PER_S 慢慢放開。只插 USB（沒接電池）時不作用
// D28：取樣工作的總開關。2026-12-02 D26 第一次實車（#88）Joy-Con 連線變差（hz 平均 30，之前約 57），
// 還不確定是不是每 2 ms 讀 ADC 造成的 → 實車開一趟 true、一趟 false 比較 LOG 的 hz。
// false = 回到 D26 以前：loop 每 100 ms 讀一次電壓，不壓 PWM（軟啟動、頂住限制照樣作用）
constexpr bool POWER_SAG_GUARD_ENABLED = true;
constexpr unsigned long POWER_SAMPLE_MS = 2;
// 2026-12-02 #100：倒退＋轉彎時掉到 6.15 V（壓到 60%），1 秒內又一次 BROWNOUT → 提早、加快壓（平常開車 vmin 約 7.05～7.3 V）
constexpr float POWER_SAG_V = 6.9f;
constexpr float POWER_SAG_RELEASE_V = 7.1f;
constexpr float POWER_SAG_STEP = 0.2f;       // 每次低於門檻，PWM 比例再減這麼多（2 ms 一次，約 8 ms 壓到最低）
constexpr float POWER_SAG_MIN_SCALE = 0.25f; // 最多壓到原本 PWM 的 25%
// D40：1.0 → 4.0（壓到 25% 後約 0.2 秒恢復，原本要 0.75 秒，壓一下就整台鈍掉）。ESP32 改行動電源獨立供電後，電池掉電不會再讓 ESP32 重開機
constexpr float POWER_SAG_RECOVER_PER_S = 4.0f;
// 軟啟動：馬達輸出每秒最多增加這麼多 %（0 → 85% 約 0.3 秒）；減速、停車照樣立刻生效
// D40：300 → 800（0 → 85% 約 0.1 秒）。使用者：轉彎延遲太大很難操控；原本 0.3 秒是為了防 ESP32 BROWNOUT（當時 ESP32 吃 L298N 的 5V）
constexpr int MOTOR_RAMP_UP_PCT_PER_S = 800;
// 反轉（前進 ↔ 後退）時先停這麼久再往反方向加速：馬達還在轉時直接反轉，電流比卡住還大
// 2026-12-02 #100：前進中直接拉倒退＋轉彎掉到 6.15 V → 80 ms 加長到 200 ms，讓馬達先慢下來
// D40：200 → 60。原地轉、左右換邊時一側要反轉，200 ms＋軟啟動 0.3 秒 ≈ 0.5 秒才轉得起來。電池掉電由上面的供電保護處理
constexpr unsigned long MOTOR_REVERSE_PAUSE_MS = 60;
// 頂住障礙物（任一顆超音波小於 ASSIST_NEAR_CM）時，手動模式的原地轉／後退輸出最多 ASSIST_NEAR_CAP_PCT
constexpr int ASSIST_NEAR_CM = 10;
constexpr int ASSIST_NEAR_CAP_PCT = 50;

// ===== 除錯輸出 =====
constexpr unsigned long DEBUG_SERIAL_MS = 200;  // DEBUG_SERIAL：給人看的狀態行間隔
constexpr unsigned long DEBUG_STREAM_MS = 100;  // DEBUG_STREAM：給 tools/gamepad_monitor.html 讀的「GP ...」行間隔

// ===== Flash LOG（FEATURE_FLASH_LOG，見 logger.h）=====
// 寫 Flash 會讓程式卡住數 ms～數十 ms，所以先存在 RAM，停車時才寫進 Flash
constexpr size_t LOG_RAM_BUFFER_BYTES = 32768;      // RAM 暫存區大小：手把連著時不寫 Flash（D22），約可留最近 2～3 分鐘，滿了丟最舊的
// WiFi 模式（D33）：沒有手把、本來就會寫 Flash，暫存用小的。32 KB 時 WiFi 開著只剩約 30 KB heap，
// WiFi／lwip 配不到送出緩衝 → 網頁只送出 5.8 KB 就卡住、手機打不開（2026-12-02 實測）
constexpr size_t LOG_RAM_BUFFER_BYTES_WIFI = 8192;
constexpr size_t LOG_FILE_MAX_BYTES = 131072;       // 單一檔案上限（128 KB）；超過就換新檔，只保留前一個檔案
constexpr unsigned long LOG_FLUSH_STOPPED_MS = 1000;  // 車子停住這麼久之後，把 RAM 暫存寫進 Flash
constexpr size_t LOG_FLUSH_MIN_BYTES = 512;            // 停車時：有事件、或暫存超過這麼多、
constexpr unsigned long LOG_FLUSH_MAX_WAIT_MS = 5000;  //         或距離上次寫入超過這麼久，才寫（避免一直小量寫 Flash）
constexpr unsigned long LOG_SNAPSHOT_DRIVE_MS = 1000; // 手把可以開車時，每隔多久記一行狀態快照
constexpr unsigned long LOG_SNAPSHOT_IDLE_MS = 10000; // 沒有手把（車子不能開）時的快照間隔
constexpr size_t LOG_FORCE_FLUSH_BYTES = 30720;     // 沒手把（手機遙控）行駛中暫存超過這麼多也要寫入（會短暫卡住，一次最多寫 LOG_FLUSH_CHUNK_BYTES）
constexpr size_t LOG_FLUSH_CHUNK_BYTES = 1024;

// ===== 手機遙控（FEATURE_PHONE，見 phone.h）=====
// WiFi 熱點名稱與密碼（2026-12-01 組員指定；密碼至少 8 個字元）
#define PHONE_WIFI_SSID "manhengwuli-car"
#define PHONE_WIFI_PASSWORD "170170170"
constexpr int PHONE_WIFI_CHANNEL = 1;
constexpr int PHONE_WS_PORT = 81;  // 網頁在 80 埠，即時資料（WebSocket）在這個埠
// 手機遙控中每 PHONE_CONTROL_INTERVAL_MS 送一次搖桿值；超過 PHONE_CONTROL_TIMEOUT_MS 沒收到就停車
// （手機鎖螢幕、切到別的 App、走出 WiFi 範圍都會觸發）
constexpr unsigned long PHONE_CONTROL_INTERVAL_MS = 50;
// D35：300 → 500 ms（和 Joy-Con 的 PAD_DATA_TIMEOUT_MS 一樣）。WiFi 偶爾晚到 300 多 ms 是常態，300 ms 太容易誤判
constexpr unsigned long PHONE_CONTROL_TIMEOUT_MS = 500;
// D35：失聯不到這麼久就恢復（WiFi 卡一下）→ 直接接著開，不用先放開搖桿回中；超過才要回中
constexpr unsigned long PHONE_RESUME_NO_CENTER_MS = 1500;
// 手機超過這麼久完全沒送任何訊息（網頁沒在遙控時每秒也會送一次心跳）就斷開連線，
// 讓手把可以重新連線
constexpr unsigned long PHONE_CLIENT_TIMEOUT_MS = 5000;
constexpr unsigned long PHONE_STATUS_MS = 200;  // 送車子狀態（距離、速度、電池）給手機的間隔
// （D24 起拿掉 PHONE_KEEP_WIFI_WITH_GAMEPAD：手把在線時 WiFi 一律保持開著、手機只能看 LOG，
//   因為執行中關 WiFi 曾讓系統當機。手把延遲變差的話看 LOG 的 hz）
// 網頁（80 埠）連線（D28）：最多同時處理幾條（Safari 常一次開好幾條）、超過多久沒送完就關掉。
// D33：3 條時 Safari 多開的連線會把正在送網頁的那條擠掉 → 改 5 條；天線忙時 12 KB 網頁 5 秒可能送不完 → 15 秒
constexpr int PHONE_PAGE_SLOTS = 5;
constexpr unsigned long PHONE_PAGE_TIMEOUT_MS = 15000;
constexpr unsigned long PHONE_PAGE_CLOSE_WAIT_MS = 2000;  // 送完後等手機關連線最多這麼久（太早關，網頁可能沒送完）
constexpr size_t PHONE_LOG_HISTORY_BYTES = 3072;  // 手機一連上就先補送最近這麼多 LOG
constexpr size_t PHONE_TX_BUFFER_BYTES = 8192;    // 送給手機的資料先排在這裡；滿了就丟掉新的 LOG（不會卡住 loop）
