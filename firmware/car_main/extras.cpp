#include "extras.h"

#include <Arduino.h>

#include "config.h"

namespace {
bool headlightOn = false;
}

void extrasBegin() {
#if FEATURE_LIGHTS
  pinMode(PIN_HEADLIGHT, OUTPUT);
  pinMode(PIN_BRAKELIGHT, OUTPUT);
#endif
#if FEATURE_BUZZER
  pinMode(PIN_BUZZER, OUTPUT);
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
  digitalWrite(PIN_BUZZER, hornHeld ? HIGH : LOW);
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
  digitalWrite(PIN_BUZZER, LOW);
#endif
}
