#include "extras.h"

#include <Arduino.h>

#include "config.h"
#include "logger.h"

namespace {
bool headlightOn = false;
bool reverseOn = false;
unsigned long lastReverseMs = 0;  // 最後一次「在往後走」的時間（倒車燈放開後保留 REVERSE_LIGHT_HOLD_MS）

#if FEATURE_BUZZER
// ===== 喇叭旋律（D32，只有 BUZZER_PASSIVE = true 才用）=====
// 台灣垃圾車的〈給愛麗絲〉（貝多芬，公有領域）開頭一段。
// 原曲 A 小調；第一版高一個八度（523～1319 Hz）太高，2026-12-02 整首降純四度成 E 小調（392～988 Hz）。
// （中間試過自編「蠻橫無理，我愛一七零」，使用者決定維持垃圾車）
// len 是幾個十六分音符（BUZZER_MELODY_UNIT_MS）；hz = 0 是休止符。按住喇叭鍵從頭播、播完重複，放開就停。
struct Note {
  uint16_t hz;
  uint8_t len;
};
constexpr uint16_t G4 = 392, B4 = 494, DS5 = 622, E5 = 659, FS5 = 740;
constexpr uint16_t G5 = 784, A5 = 880, AS5 = 932, B5 = 988, REST = 0;
constexpr Note MELODY[] = {
    {B5, 1}, {AS5, 1},                                         // 弱起
    {B5, 1}, {AS5, 1}, {B5, 1}, {FS5, 1}, {A5, 1}, {G5, 1},    // 1
    {E5, 2}, {REST, 1}, {G4, 1}, {B4, 1}, {E5, 1},             // 2
    {FS5, 2}, {REST, 1}, {B4, 1}, {DS5, 1}, {FS5, 1},          // 3
    {G5, 2}, {REST, 1}, {B4, 1}, {B5, 1}, {AS5, 1},            // 4
    {B5, 1}, {AS5, 1}, {B5, 1}, {FS5, 1}, {A5, 1}, {G5, 1},    // 5
    {E5, 2}, {REST, 1}, {G4, 1}, {B4, 1}, {E5, 1},             // 6
    {FS5, 2}, {REST, 1}, {B4, 1}, {G5, 1}, {FS5, 1},           // 7
    {E5, 4}, {REST, 2},                                        // 8（重複前停一下）
};
constexpr size_t MELODY_LEN = sizeof(MELODY) / sizeof(MELODY[0]);
constexpr int BUZZER_LEDC_BITS = 10;  // 占空比 0～1023；512 = 50% = 最大聲

bool melodyPlaying = false;
bool noteSounding = false;
size_t noteIndex = 0;
unsigned long noteStartMs = 0;

// 序列埠可以暫時改（重開機回到 config.h）
int volumePct = BUZZER_VOLUME_PCT;
int pitchShift = BUZZER_PITCH_SHIFT;
bool testing = false;            // 序列埠「horn」試播中（不用連手把，只會響蜂鳴器、不會動馬達）
unsigned long testStartMs = 0;

bool testActive() {
  if (testing && millis() - testStartMs >= BUZZER_TEST_MS) testing = false;
  return testing;
}

// arduino-esp32 2.x 和 3.x 的 LEDC API 不同（同 motors.cpp）
void toneOut(uint16_t hz) {
  if (hz == 0) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWrite(PIN_BUZZER, 0);
#else
    ledcWrite(BUZZER_LEDC_CHANNEL, 0);
#endif
    return;
  }
  uint32_t freq = (uint32_t)lroundf(hz * powf(2.0f, pitchShift / 12.0f));
  // 音量：占空比越小越小聲，但也越尖（無源蜂鳴器 50% 最大聲、聲音最圓）
  uint32_t duty = (uint32_t)(1 << (BUZZER_LEDC_BITS - 1)) * constrain(volumePct, 1, 100) / 100;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcChangeFrequency(PIN_BUZZER, freq, BUZZER_LEDC_BITS);
  ledcWrite(PIN_BUZZER, duty);
#else
  ledcSetup(BUZZER_LEDC_CHANNEL, freq, BUZZER_LEDC_BITS);
  ledcWrite(BUZZER_LEDC_CHANNEL, duty);
#endif
}

void startNote(unsigned long now) {
  noteStartMs = now;
  uint16_t hz = MELODY[noteIndex].hz;
  toneOut(hz);
  noteSounding = hz != 0;
}

void stopMelody() {
  if (BUZZER_PASSIVE) toneOut(0);
  melodyPlaying = false;
  noteSounding = false;
}

// 不阻塞：每次 loop 看時間決定要不要換下一個音
void melodyUpdate(bool held) {
  if (!held) {
    if (melodyPlaying) stopMelody();
    return;
  }
  unsigned long now = millis();
  if (!melodyPlaying) {
    melodyPlaying = true;
    noteIndex = 0;
    startNote(now);
    return;
  }
  unsigned long dur = (unsigned long)MELODY[noteIndex].len * BUZZER_MELODY_UNIT_MS;
  unsigned long elapsed = now - noteStartMs;
  if (elapsed >= dur) {
    noteIndex = (noteIndex + 1) % MELODY_LEN;
    startNote(now);
  } else if (noteSounding && elapsed + BUZZER_NOTE_GAP_MS >= dur) {
    // 每個音尾巴留一點空白，連續同音（E D# E D# E）才聽得出是分開的
    toneOut(0);
    noteSounding = false;
  }
}
#endif  // FEATURE_BUZZER
}  // namespace

void extrasBegin() {
#if FEATURE_LIGHTS
  pinMode(PIN_HEADLIGHT, OUTPUT);
  pinMode(PIN_REVERSELIGHT, OUTPUT);
#endif
#if FEATURE_BUZZER
  if (BUZZER_PASSIVE) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttach(PIN_BUZZER, 1000, BUZZER_LEDC_BITS);
#else
    ledcSetup(BUZZER_LEDC_CHANNEL, 1000, BUZZER_LEDC_BITS);
    ledcAttachPin(PIN_BUZZER, BUZZER_LEDC_CHANNEL);
#endif
  } else {
    pinMode(PIN_BUZZER, OUTPUT);
  }
#endif
  extrasOff();
}

void extrasUpdate(bool lightTogglePressed, bool hornHeld, int leftPct, int rightPct) {
#if FEATURE_LIGHTS
  // 大燈：按一下開、再按一下關（D34）
  if (lightTogglePressed) {
    headlightOn = !headlightOn;
    logEvent("light", "大燈%s", headlightOn ? "開" : "關");
  }
  digitalWrite(PIN_HEADLIGHT, headlightOn ? HIGH : LOW);
  // 倒車燈：兩側都沒往前、合計往後 = 車子在倒退（含倒退轉彎）；原地轉（一正一負）不算（D34）
  unsigned long now = millis();
  if (leftPct <= 0 && rightPct <= 0 && leftPct + rightPct < 0) lastReverseMs = now;
  bool rev = lastReverseMs != 0 && now - lastReverseMs < REVERSE_LIGHT_HOLD_MS;
  reverseOn = rev;
  digitalWrite(PIN_REVERSELIGHT, rev ? HIGH : LOW);
#else
  (void)lightTogglePressed;
  (void)leftPct;
  (void)rightPct;
#endif

#if FEATURE_BUZZER
  // 喇叭純手動（D31）：只有按住手把喇叭鍵或手機「喇叭」鈕才響，車子不會自己叫（後退、警示都不響）
  // （序列埠「horn」試播是人在電腦前手動下的指令，也算手動）
  bool on = hornHeld || testActive();
  if (BUZZER_PASSIVE) {
    melodyUpdate(on);  // 無源：按住播垃圾車旋律（D32）
  } else {
    digitalWrite(PIN_BUZZER, on ? HIGH : LOW);  // 有源：只能單音嗶
  }
#else
  (void)hornHeld;
#endif
}

void extrasOff() {
#if FEATURE_LIGHTS
  // 大燈維持原狀（D34 修正）：只有按車燈鍵才開關。手機 300 ms／Joy-Con 500 ms 沒資料就算斷線，
  // 以前這裡會順便關大燈 → WiFi 卡一下大燈就熄、連回來也不會自己亮
  digitalWrite(PIN_HEADLIGHT, headlightOn ? HIGH : LOW);
  digitalWrite(PIN_REVERSELIGHT, LOW);
#endif
  reverseOn = false;
  lastReverseMs = 0;
#if FEATURE_BUZZER
  // 沒有遙控時（斷線、送 LOG）喇叭一律停；只有序列埠試播例外（只響蜂鳴器、不會動馬達）
  bool on = testActive();
  if (BUZZER_PASSIVE) {
    melodyUpdate(on);
  } else {
    digitalWrite(PIN_BUZZER, on ? HIGH : LOW);
  }
#endif
}

bool extrasHeadlightOn() {
  return headlightOn;
}

bool extrasReverseLightOn() {
  return reverseOn;
}

void extrasHornTest(bool start) {
#if FEATURE_BUZZER
  if (start) {
    if (BUZZER_PASSIVE) stopMelody();  // 從頭播
    testing = true;
    testStartMs = millis();
  } else {
    testing = false;
  }
#else
  (void)start;
#endif
}

void extrasHornSetVolume(int pct) {
#if FEATURE_BUZZER
  volumePct = constrain(pct, 1, 100);
#else
  (void)pct;
#endif
}

void extrasHornSetPitch(int semitones) {
#if FEATURE_BUZZER
  pitchShift = constrain(semitones, -24, 24);
#else
  (void)semitones;
#endif
}

int extrasHornVolume() {
#if FEATURE_BUZZER
  return volumePct;
#else
  return 0;
#endif
}

int extrasHornPitch() {
#if FEATURE_BUZZER
  return pitchShift;
#else
  return 0;
#endif
}
