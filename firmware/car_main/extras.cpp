#include "extras.h"

#include <Arduino.h>

#include "config.h"

namespace {
bool headlightOn = false;

#if FEATURE_BUZZER
// ===== 喇叭旋律（D32，只有 BUZZER_PASSIVE = true 才用）=====
// 台灣垃圾車的〈給愛麗絲〉（貝多芬，公有領域）開頭一段，比原曲高一個八度（蜂鳴器在 500～1500 Hz 比較清楚）。
// len 是幾個十六分音符；hz = 0 是休止符。按住喇叭鍵從頭播、播完接著重複，放開就停。
struct Note {
  uint16_t hz;
  uint8_t len;
};
constexpr uint16_t C5 = 523, E5 = 659, GS5 = 831, A5 = 880, B5 = 988;
constexpr uint16_t C6 = 1047, D6 = 1175, DS6 = 1245, E6 = 1319, REST = 0;
constexpr Note MELODY[] = {
    {E6, 1}, {DS6, 1},                                         // 弱起
    {E6, 1}, {DS6, 1}, {E6, 1}, {B5, 1}, {D6, 1}, {C6, 1},     // 1
    {A5, 2}, {REST, 1}, {C5, 1}, {E5, 1}, {A5, 1},             // 2
    {B5, 2}, {REST, 1}, {E5, 1}, {GS5, 1}, {B5, 1},            // 3
    {C6, 2}, {REST, 1}, {E5, 1}, {E6, 1}, {DS6, 1},            // 4
    {E6, 1}, {DS6, 1}, {E6, 1}, {B5, 1}, {D6, 1}, {C6, 1},     // 5
    {A5, 2}, {REST, 1}, {C5, 1}, {E5, 1}, {A5, 1},             // 6
    {B5, 2}, {REST, 1}, {E5, 1}, {C6, 1}, {B5, 1},             // 7
    {A5, 4}, {REST, 2},                                        // 8（重複前停一下）
};
constexpr size_t MELODY_LEN = sizeof(MELODY) / sizeof(MELODY[0]);
constexpr int BUZZER_LEDC_BITS = 10;  // 占空比 0～1023；512 = 50% = 最大聲

bool melodyPlaying = false;
bool noteSounding = false;
size_t noteIndex = 0;
unsigned long noteStartMs = 0;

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
  // 音量：占空比越小越小聲（無源蜂鳴器 50% 最大聲）
  uint32_t duty = (uint32_t)(1 << (BUZZER_LEDC_BITS - 1)) * constrain(BUZZER_VOLUME_PCT, 1, 100) / 100;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcChangeFrequency(PIN_BUZZER, hz, BUZZER_LEDC_BITS);
  ledcWrite(PIN_BUZZER, duty);
#else
  ledcSetup(BUZZER_LEDC_CHANNEL, hz, BUZZER_LEDC_BITS);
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
  pinMode(PIN_BRAKELIGHT, OUTPUT);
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

void extrasUpdate(bool lightTogglePressed, bool hornHeld, bool stopped, bool reversing) {
#if FEATURE_LIGHTS
  if (lightTogglePressed) headlightOn = !headlightOn;
  digitalWrite(PIN_HEADLIGHT, headlightOn ? HIGH : LOW);
  digitalWrite(PIN_BRAKELIGHT, (stopped || reversing) ? HIGH : LOW);
#else
  (void)lightTogglePressed;
  (void)stopped;
  (void)reversing;
#endif

#if FEATURE_BUZZER
  // 喇叭純手動（D31）：只有按住手把喇叭鍵或手機「喇叭」鈕才響，車子不會自己叫（後退、警示都不響）
  if (BUZZER_PASSIVE) {
    melodyUpdate(hornHeld);  // 無源：按住播垃圾車旋律（D32）
  } else {
    digitalWrite(PIN_BUZZER, hornHeld ? HIGH : LOW);  // 有源：只能單音嗶
  }
#else
  (void)hornHeld;
#endif
}

void extrasOff() {
  headlightOn = false;
#if FEATURE_LIGHTS
  digitalWrite(PIN_HEADLIGHT, LOW);
  digitalWrite(PIN_BRAKELIGHT, LOW);
#endif
#if FEATURE_BUZZER
  if (BUZZER_PASSIVE) {
    stopMelody();
  } else {
    digitalWrite(PIN_BUZZER, LOW);
  }
#endif
}
