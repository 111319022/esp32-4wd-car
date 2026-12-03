#include "gamepad.h"

#include <Arduino.h>
#include <Bluepad32.h>

#include "config.h"
#include "logger.h"

// Bluepad32 內部介面（C 語言），只用來補送 Joy-Con 的「開啟震動」指令，見 enableJoyConVibration()
extern "C" {
#include <btstack_run_loop.h>
#include <hci.h>
#include <uni_hid_device.h>
// Bluepad32 現在有沒有在搜尋新手把（WiFi 模式用來確認藍牙真的安靜，D33）
bool uni_bt_enable_new_connections_is_enabled(void);
}

// 一次只用一支手把（見 docs/decisions.md D15）：
//   - 一支 Joy-Con（左或右）直握：同一支搖桿上下 = 油門、左右 = 轉向
//   - 一支大手把（Switch Pro、Xbox、PS4／PS5 等雙搖桿手把）：左搖桿上下 = 油門、右搖桿左右 = 轉向
// 同時連兩支會讓藍牙連線不穩、延遲變大，所以：
//   - 已經有一支手把時，其他手把一律斷開
//   - 連上之後關掉「接受新配對」（Bluepad32 不再搜尋新手把），斷線後再打開
// 連上後要先歸零、再等搖桿回到中間才能開車；斷線就停車。

namespace {

enum Slot { SLOT_LEFT, SLOT_RIGHT, SLOT_STANDARD, SLOT_COUNT };  // 順序與 GamepadSlotId 相同
const char* const SLOT_NAMES[SLOT_COUNT] = {"左 Joy-Con", "右 Joy-Con", "大手把"};
const char* const SLOT_SHORT_NAMES[SLOT_COUNT] = {"JL", "JR", "STD"};

ControllerPtr active = nullptr;  // 目前使用中的那一支手把
Slot activeSlot = SLOT_STANDARD;
bool activeStreams = false;      // Switch 手把：連線時會持續送資料，可以用「多久沒收到資料」判斷失聯
unsigned long lastDataMs = 0;    // 最近一次收到新資料的時間
bool dataStalled = false;        // 超過 PAD_DATA_TIMEOUT_MS 沒收到資料
// 失聯後自動恢復（D21）：資料停太久 → 主動斷開；斷不開（藍牙沒回應）→ 請主程式重開機
bool disconnectRequested = false;
unsigned long disconnectRequestMs = 0;
bool restartNeeded = false;
// 震動紀錄（D21 除錯用：對照手把資料停住前有沒有送震動指令）
unsigned long rumbleSentCount = 0;
unsigned long lastRumbleSentMs = 0;
bool anyRumbleSent = false;

GamepadState state;
bool prevPlus = false;
bool prevB = false;
bool prevU = false;
unsigned long lastRumbleMs = 0;
unsigned long updateCount = 0;
// 連上（歸零完成）後要等搖桿回到中間才能開，避免連線瞬間搖桿剛好被推著就暴衝
bool waitNeutral = false;
bool resumedFromStall = false;  // 剛從「資料停住」恢復（D37：短暫停住恢復後不用回中）
bool prevReady = false;
bool accepting = true;  // false = WiFi 模式，不接受手把（D30）
// D39：WiFi 模式關掉藍牙控制器
bool btOffWanted = false;
bool btOffSent = false;
bool btOffChecked = false;
unsigned long btOffSentMs = 0;
btstack_context_callback_registration_t btOffJob;
void btOffOnBtThread(void*) {
  hci_power_control(HCI_POWER_OFF);  // ESP32 版 BTstack 關閉時會呼叫 esp_bt_controller_disable()
}
unsigned long lastScanCheckMs = 0;  // WiFi 模式：上次確認藍牙沒在搜尋的時間（D33）

bool isUsable(ControllerPtr ctl) {
  return ctl && ctl->isConnected() && ctl->isGamepad();
}

// ===== 補送 Joy-Con「開啟震動」指令 =====
// Joy-Con 要先收到子指令 0x48（enable vibration）才會理會震動訊號。esp32_bluepad32 4.1.0
// 初始化時沒有送（Bluepad32 5.0 才補上），所以 Joy-Con 連上後由我們補送一次。
// - 必須在手把初始化完成後才送：4.1.0 初始化期間收到任何子指令回覆都會跳到下一步。
//   onConnected() 是在 Bluepad32 完成初始化（STATE_READY）之後才被呼叫，所以在這裡送是安全的。
// - 藍牙相關函式只能在 BTstack 的執行緒呼叫，所以用 btstack_run_loop_execute_on_main_thread() 轉交。
// - 換成 Bluepad32 5.0 以上的開發板套件後，這段就不需要了（重送一次也無害）。
struct VibrationEnableJob {
  btstack_context_callback_registration_t registration;
  uint8_t btaddr[6];
  volatile bool pending;
};
VibrationEnableJob vibrationJob;

void sendVibrationEnableOnBtThread(void* context) {
  VibrationEnableJob* job = static_cast<VibrationEnableJob*>(context);
  uni_hid_device_t* d = uni_hid_device_get_instance_for_address(job->btaddr);
  if (d != nullptr) {
    static uint8_t packetNum = 0;
    // 0xA2：HID DATA | OUTPUT；0x01：子指令報告；接著 8 bytes 中性震動資料；0x48 0x01：開啟震動
    uint8_t report[] = {0xA2, 0x01, packetNum, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x48, 0x01};
    packetNum = (packetNum + 1) & 0x0F;
    uni_hid_device_send_intr_report(d, report, sizeof(report));
  }
  job->pending = false;
}

void enableJoyConVibration(ControllerPtr ctl) {
  if (vibrationJob.pending) return;  // 上一次還沒送出，不能重複登記同一個 registration
  ControllerProperties props = ctl->getProperties();
  memcpy(vibrationJob.btaddr, props.btaddr, sizeof(vibrationJob.btaddr));
  vibrationJob.registration = {};
  vibrationJob.registration.callback = &sendVibrationEnableOnBtThread;
  vibrationJob.registration.context = &vibrationJob;
  vibrationJob.pending = true;
  btstack_run_loop_execute_on_main_thread(&vibrationJob.registration);
}

// ===== 連線時自動歸零 =====
// 4.1.0 讀右 Joy-Con 校正資料有誤，放開搖桿時轉向讀值停在約 +60，超過死區，車子會自己偏。
// 所以手把連上後先取 STICK_CENTER_SAMPLE_MS 的平均當作中心點；歸零完成前不能開車。
// 取樣期間搖桿有在動（變化太大）或中心偏太多，就判定有人在推搖桿，重新取樣。
struct StickCalibration {
  bool started = false;
  bool done = false;
  unsigned long startMs = 0;
  long sum[2] = {0, 0};
  int count = 0;
  int minV[2] = {0, 0};
  int maxV[2] = {0, 0};
  int center[2] = {0, 0};
};
StickCalibration calibration;

void onConnected(ControllerPtr ctl) {
  int model = ctl->getModel();
  String name = ctl->getModelName();

  if (!accepting) {
    logEvent("gamepad", "拒絕 %s（model=%d）：現在是 WiFi 模式；要用手把請長按模式按鈕切回藍牙", name.c_str(), model);
    ctl->disconnect();
    return;
  }
  if (active) {
    logEvent("gamepad", "拒絕 %s（model=%d）：一次只能用一支手把；要換手把請先關掉目前這支", name.c_str(), model);
    ctl->disconnect();
    return;
  }

  Slot slot;
  if (model == Controller::CONTROLLER_TYPE_SwitchJoyConLeft) {
    slot = SLOT_LEFT;
  } else if (model == Controller::CONTROLLER_TYPE_SwitchJoyConRight) {
    slot = SLOT_RIGHT;
  } else if (ctl->isGamepad()) {
    slot = SLOT_STANDARD;  // Switch Pro、Xbox、PS4／PS5 等雙搖桿手把都走這裡
  } else {
    logEvent("gamepad", "拒絕 %s（model=%d）：不是手把（滑鼠、鍵盤等）", name.c_str(), model);
    ctl->disconnect();
    return;
  }

  active = ctl;
  activeSlot = slot;
  activeStreams = slot != SLOT_STANDARD || model == Controller::CONTROLLER_TYPE_SwitchProController;
  lastDataMs = millis();
  dataStalled = false;
  disconnectRequested = false;
  calibration = StickCalibration();
  if (GAMEPAD_RUMBLE_ENABLED && slot != SLOT_STANDARD) enableJoyConVibration(ctl);  // D23：預設不送
  // 已經有手把了，停止搜尋新手把：藍牙不用一直掃描，連線比較穩、延遲比較小
  BP32.enableNewBluetoothConnections(false);
  logEvent("gamepad", "%s 已連線：%s（model=%d）；停止搜尋其他手把。連線時先不要碰搖桿", SLOT_NAMES[slot],
           name.c_str(), model);
}

void onDisconnected(ControllerPtr ctl) {
  if (ctl != active) return;  // 被拒絕的那支斷線，不用處理
  active = nullptr;
  disconnectRequested = false;
  BP32.enableNewBluetoothConnections(accepting);
  logEvent("gamepad", "%s 斷線，停車；重新開始搜尋手把（Joy-Con 按一下任一顆鍵重連，連不上就按側邊同步鍵）",
           SLOT_NAMES[activeSlot]);
}

// ===== 原始搖桿讀值：[0] = 油門（正值前進）、[1] = 轉向（正值右轉）=====
// Joy-Con 直握時，Bluepad32 把單支 Joy-Con 當成橫握的小手把，軸向轉了 90 度：
//   左 Joy-Con：往上推 axisX 是負值（2026-11-04 實測）；往右推 axisY 是負值（由轉向關係推算，待實測）
//   右 Joy-Con：往右推 axisY 是正值（2026-11-04 實測）；往上推 axisX 是正值（由轉向關係推算，待實測）
void rawAxes(ControllerPtr ctl, int out[2]) {
  if (activeSlot == SLOT_LEFT) {
    out[0] = JOYCON_LEFT_THROTTLE_INVERTED ? ctl->axisX() : -ctl->axisX();
    out[1] = JOYCON_LEFT_STEER_INVERTED ? ctl->axisY() : -ctl->axisY();
  } else if (activeSlot == SLOT_RIGHT) {
    out[0] = JOYCON_RIGHT_THROTTLE_INVERTED ? -ctl->axisX() : ctl->axisX();
    out[1] = JOYCON_RIGHT_STEER_INVERTED ? -ctl->axisY() : ctl->axisY();
  } else {
    out[0] = -ctl->axisY();  // 大手把：左搖桿往上推時 axisY 是負值
    out[1] = ctl->axisRX();  // 大手把：右搖桿左右
  }
}

void updateCalibration(ControllerPtr ctl) {
  StickCalibration& c = calibration;
  if (c.done) return;

  int v[2];
  rawAxes(ctl, v);
  unsigned long now = millis();
  if (!c.started) {
    c = StickCalibration();
    c.started = true;
    c.startMs = now;
    for (int i = 0; i < 2; i++) c.minV[i] = c.maxV[i] = v[i];
  }
  for (int i = 0; i < 2; i++) {
    c.sum[i] += v[i];
    c.minV[i] = min(c.minV[i], v[i]);
    c.maxV[i] = max(c.maxV[i], v[i]);
  }
  c.count++;
  if (now - c.startMs < STICK_CENTER_SAMPLE_MS) return;

  bool ok = true;
  int avg[2];
  for (int i = 0; i < 2; i++) {
    avg[i] = c.sum[i] / c.count;
    if (c.maxV[i] - c.minV[i] > STICK_CENTER_MAX_SPREAD || abs(avg[i]) > STICK_CENTER_MAX_OFFSET) ok = false;
  }
  if (!ok) {
    logEvent("gamepad", "%s 歸零失敗：請放開搖桿（平均 %d／%d），重新取樣", SLOT_NAMES[activeSlot], avg[0], avg[1]);
    c.started = false;
    return;
  }
  c.center[0] = avg[0];
  c.center[1] = avg[1];
  c.done = true;
  logEvent("gamepad", "%s 搖桿歸零完成：油門中心 %d、轉向中心 %d", SLOT_NAMES[activeSlot], avg[0], avg[1]);
}

// 扣掉中心點、套死區，再把「死區～推到底」線性放大到 0～±512：
//   離中心 < STICK_DEADZONE → 0；離中心 ≥ fullTravel → ±512（100%）
// 實測 Joy-Con 推到底離中心只有約 ±380，所以不能假設 ±512，不然永遠推不到全速
int shapeAxis(int value, int center, int fullTravel) {
  int delta = value - center;
  int magnitude = abs(delta);
  if (magnitude < STICK_DEADZONE) return 0;
  long scaled = (long)(magnitude - STICK_DEADZONE) * 512 / (fullTravel - STICK_DEADZONE);
  if (scaled > 512) scaled = 512;
  return delta > 0 ? (int)scaled : -(int)scaled;
}

void readSticks(GamepadState& next) {
  int v[2];
  rawAxes(active, v);
  int fullTravel = activeSlot == SLOT_STANDARD ? STICK_FULL_TRAVEL_STANDARD : STICK_FULL_TRAVEL_JOYCON;
  next.throttle = shapeAxis(v[0], calibration.center[0], fullTravel);
  next.steer = shapeAxis(v[1], calibration.center[1], fullTravel);
}

// 按鍵：plus = 切換模式鍵、b = 車燈鍵、u = 掉頭鍵（D27）
void readButtons(GamepadState& next, bool& plus, bool& b, bool& u) {
  ControllerPtr ctl = active;
  if (activeSlot == SLOT_RIGHT) {
    // 右 Joy-Con（2026-11-04 實測）：ZR → r2()、「＋」→ MISC_BUTTON_START、手把上印的 A → a()、B → x()
    next.boost = ctl->r2();
    next.hornHeld = ctl->a();
    plus = ctl->miscStart();
    b = ctl->x();
    // 手把上印的 X → b()：依 A → a()、B → x() 推算（橫握轉 90 度），待 test_gamepad 實測
    u = ctl->b();
  } else if (activeSlot == SLOT_LEFT) {
    // 左 Joy-Con（2026-11-25 實測）：ZL → r2()、L → l2()、SL → l1()、SR → r1()、「−」→ misc 0x02
    // 左 Joy-Con 沒有「＋」，改用「−」切換模式；ZL 或 L 加速
    // 左 Joy-Con 沒有 X 鍵：用直握時最上面的方向鍵（↑）掉頭。下面三顆都是依橫握轉 90 度推算，待實測
    next.boost = ctl->r2() || ctl->l2();
    next.hornHeld = ctl->a();     // 選配喇叭（←，推算）
    plus = ctl->miscSelect();     // 「−」
    b = ctl->b();                 // 選配車燈（↓，推算）
    u = ctl->x();                 // 掉頭（↑，推算）
  } else {
    // 右扳機（Switch 的 ZR、Xbox 的 RT、PS 的 R2）可能回報成 r2() 或類比的 throttle()，兩個都看
    next.boost = ctl->r2() || ctl->throttle() > 512;
    // Bluepad32 依 Xbox 的「按鍵位置」對應：Xbox 手把的 A/B 就是 a()/b()；
    // Switch Pro 手把上印的 A/B 位置和 Xbox 相反，PS 手把是 ✕／○，請用 test_gamepad 確認
    next.hornHeld = ctl->a();
    plus = ctl->miscStart();  // Switch 的「＋」、Xbox 的 ≡ 選單鍵、PS 的 OPTIONS
    b = ctl->b();
    // 掉頭：Xbox 的 X 在左邊 → x()；Switch Pro 印的 X 在上面 → y()（Bluepad32 照位置對應）；PS 是 □（左邊）
    u = ctl->getModel() == Controller::CONTROLLER_TYPE_SwitchProController ? ctl->y() : ctl->x();
  }
}

}  // namespace

void gamepadBegin() {
  BP32.setup(&onConnected, &onDisconnected);
  BP32.enableVirtualDevice(false);
  BP32.enableNewBluetoothConnections(true);
  // 手把一直連不上或重連失敗時，可以暫時打開下面這行清除配對紀錄
  // BP32.forgetBluetoothKeys();
}

void gamepadUpdate() {
  BP32.update();

  // WiFi 模式（D33）：藍牙搜尋會搶天線，手機會連不上熱點、網頁載不完。
  // 每 GAMEPAD_SCAN_CHECK_MS 確認一次 Bluepad32 真的沒在搜尋；有的話記 LOG、再關一次
  // D39：WiFi 模式等藍牙初始化好就整個關掉，之後不再碰藍牙
  if (btOffWanted) {
    unsigned long t = millis();
    if (!btOffSent && t >= GAMEPAD_BT_OFF_DELAY_MS && hci_get_state() == HCI_STATE_WORKING) {
      btOffSent = true;
      btOffSentMs = t;
      btOffJob.callback = &btOffOnBtThread;
      btOffJob.context = nullptr;
      btstack_run_loop_execute_on_main_thread(&btOffJob);
    }
    // 關閉要先斷開正在連的手把（狀態 3 = HALTING），可能要好幾秒（2026-12-03 #180：1 秒時還在 HALTING）
    if (btOffSent && !btOffChecked && hci_get_state() == HCI_STATE_OFF) {
      btOffChecked = true;
      logEvent("gamepad", "WiFi 模式：藍牙控制器已關閉（花 %lu ms），天線全部給 WiFi", t - btOffSentMs);
    }
    if (btOffSent && !btOffChecked && t - btOffSentMs >= 10000) {
      btOffChecked = true;
      logEvent("gamepad", "WiFi 模式：藍牙控制器 10 秒都沒關成（狀態 %d），WiFi 可能還是會被藍牙搶天線", (int)hci_get_state());
    }
    if (!btOffSent && !btOffChecked && t > 10000) {
      btOffChecked = true;
      logEvent("gamepad", "WiFi 模式：藍牙 10 秒都沒初始化完成（狀態 %d），沒有關藍牙", (int)hci_get_state());
    }
  }
  if (!btOffWanted && !accepting && !active && millis() - lastScanCheckMs >= GAMEPAD_SCAN_CHECK_MS) {
    lastScanCheckMs = millis();
    if (uni_bt_enable_new_connections_is_enabled()) {
      logEvent("gamepad", "WiFi 模式但藍牙還在搜尋手把（會搶天線）：再關一次");
      BP32.enableNewBluetoothConnections(false);
    }
  }

  bool usable = isUsable(active);
  unsigned long now = millis();
  if (usable && active->hasData()) {
    updateCount++;
    lastDataMs = now;
    if (dataStalled) {
      dataStalled = false;
      resumedFromStall = true;
      logEvent("gamepad", "%s 恢復送資料", SLOT_NAMES[activeSlot]);
    }
  }
  // 失聯保護：Switch 手把超過 PAD_DATA_TIMEOUT_MS 沒送資料就停車（Bluepad32 不一定會回報斷線，
  // 這時讀到的會是最後一筆搖桿值，不停車的話車子會照最後的指令一直跑）
  if (usable && activeStreams && !dataStalled && now - lastDataMs > PAD_DATA_TIMEOUT_MS) {
    dataStalled = true;
    // 順便記下停住前最後一次震動、寫 Flash 是什麼時候（找原因用，D21）
    char rumbleInfo[32] = "沒震過";
    if (anyRumbleSent) snprintf(rumbleInfo, sizeof(rumbleInfo), "%lu ms 前", now - lastRumbleSentMs);
    char flashInfo[48] = "沒寫過";
    unsigned long flashAgo = 0, flashDur = 0;
    if (logLastFlashWrite(flashAgo, flashDur)) snprintf(flashInfo, sizeof(flashInfo), "%lu ms 前（花 %lu ms）", flashAgo, flashDur);
    logEvent("gamepad", "%s 超過 %lu ms 沒有送資料，當作失聯、停車；上次震動 %s、上次寫 Flash %s", SLOT_NAMES[activeSlot],
             PAD_DATA_TIMEOUT_MS, rumbleInfo, flashInfo);
  }
  // 失聯後自動恢復（D21）：實測資料停住後不會自己恢復、Bluepad32 也不回報斷線 → 主動斷開，讓手把可以重連
  if (usable && dataStalled && !disconnectRequested && now - lastDataMs > PAD_STALL_DISCONNECT_MS) {
    disconnectRequested = true;
    disconnectRequestMs = now;
    logEvent("gamepad", "%s 資料停了 %lu ms 沒恢復：主動斷開，等一下按手把上的鍵重新連線", SLOT_NAMES[activeSlot],
             now - lastDataMs);
    active->disconnect();
  }
  // 斷開後一直沒收到斷線通知：藍牙那邊沒回應，只能重開機（主程式會先停車、寫 LOG）
  if (disconnectRequested && active && !restartNeeded && now - disconnectRequestMs > PAD_DISCONNECT_WAIT_MS) {
    restartNeeded = true;
    logEvent("gamepad", "要求斷開 %lu ms 後藍牙仍沒回應：自動重開機", now - disconnectRequestMs);
  }
  if (usable) updateCalibration(active);
  bool ready = usable && calibration.done && !dataStalled;

  GamepadState next;
  bool plus = false;
  bool b = false;
  bool u = false;
  if (ready) {
    readSticks(next);
    readButtons(next, plus, b, u);
  }

  if (ready && !prevReady) {
    if (resumedFromStall) {
      // D37：資料只停了一下（PAD_STALL_DISCONNECT_MS 內就恢復，手指還在搖桿上）→ 直接接著開。
      // 以前一律要回中：右 Joy-Con 連線差時每卡一次就要放開搖桿，開起來一頓一頓
      logEvent("gamepad", "%s 短暫停住後恢復，直接接著開", SLOT_NAMES[activeSlot]);
    } else {
      waitNeutral = true;
      logEvent("gamepad", "使用 %s；放開搖桿（回到中間）後就能開車", SLOT_NAMES[activeSlot]);
    }
  }
  resumedFromStall = false;
  if (!ready) waitNeutral = false;
  prevReady = ready;
  if (waitNeutral && next.throttle == 0 && next.steer == 0) {
    waitNeutral = false;
    logEvent("gamepad", "搖桿已回中，可以開車");
  }

  // connected = false → 主程式停車並回到手動模式（T／S 仍保留，監看網頁看得到搖桿被推著）
  next.connected = ready && !waitNeutral;
  if (next.connected) {
    next.modeTogglePressed = plus && !prevPlus;
    next.lightTogglePressed = b && !prevB;
    next.plusHeld = plus;
    next.lightHeld = b;
    next.uTurnPressed = u && !prevU;
    next.uTurnHeld = u;
  }
  prevPlus = plus;
  prevB = b;
  prevU = u;
  state = next;
}

const GamepadState& gamepadState() {
  return state;
}

bool gamepadPresent() {
  return isUsable(active);
}

void gamepadSetAccepting(bool accept) {
  if (accept == accepting) return;
  accepting = accept;
  logEvent("gamepad", accept ? "開始搜尋手把" : "不搜尋手把（WiFi 模式）");
  if (!active) BP32.enableNewBluetoothConnections(accept);  // 有手把時本來就停止搜尋，斷線時再依 accepting 決定
}

void gamepadBluetoothOff() {
  if (!WIFI_MODE_BLUETOOTH_OFF) return;
  btOffWanted = true;
}

GamepadSlotStatus gamepadSlotStatus(GamepadSlotId slotId) {
  if (!isUsable(active) || static_cast<Slot>(slotId) != activeSlot) return PAD_ABSENT;
  return calibration.done ? PAD_READY : PAD_CALIBRATING;
}

const char* gamepadShortName() {
  return isUsable(active) ? SLOT_SHORT_NAMES[activeSlot] : "-";
}

bool gamepadNeedsRestart() {
  return restartNeeded;
}

int gamepadBatteryPct() {
  if (!isUsable(active)) return -1;
  uint8_t b = active->battery();  // Bluepad32：0 = 不知道、1 = 沒電、255 = 滿
  if (b == 0) return -1;
  return (b * 100 + 127) / 255;
}

unsigned long gamepadTakeRumbleCount() {
  unsigned long n = rumbleSentCount;
  rumbleSentCount = 0;
  return n;
}

unsigned long gamepadTakeUpdateCount() {
  unsigned long n = updateCount;
  updateCount = 0;
  return n;
}

void gamepadRumble(int durationMs) {
  if (!GAMEPAD_RUMBLE_ENABLED) return;  // D23：送震動給 Joy-Con 會讓藍牙卡死，先關掉
  unsigned long now = millis();
  if (now - lastRumbleMs < RUMBLE_COOLDOWN_MS) return;
  lastRumbleMs = now;
  // Joy-Con 要先送過「開啟震動」指令才會震（連線時已由 enableJoyConVibration() 補送）
  if (isUsable(active) && !dataStalled) {
    active->playDualRumble(0, durationMs, 0x80, 0x40);
    rumbleSentCount++;
    lastRumbleSentMs = now;
    anyRumbleSent = true;
  }
}
