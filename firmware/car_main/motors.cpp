#include "motors.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "config.h"

namespace {

constexpr int CH_LEFT = 0;
constexpr int CH_RIGHT = 1;

// 供電保護（D26）：電池電壓瞬間下降時，battery.cpp 的取樣工作會呼叫 motorsSetPowerScale() 把 PWM 往下壓。
// 主程式（loop）和取樣工作都會改馬達輸出，用互斥鎖保護
SemaphoreHandle_t lock = nullptr;
float powerScale = 1.0f;
int lastLeft = 0;   // 最近一次 motorsSet() 的指令（壓 PWM 時要用原本的指令重算）
int lastRight = 0;
bool braking = false;

void take() {
  if (lock) xSemaphoreTake(lock, portMAX_DELAY);
}
void give() {
  if (lock) xSemaphoreGive(lock);
}

// arduino-esp32 2.x 和 3.x 的 LEDC（PWM）API 不同，這裡兩種都支援
void pwmAttach(int pin, int channel) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  (void)channel;
  ledcAttach(pin, PWM_FREQ_HZ, PWM_RESOLUTION_BITS);
#else
  ledcSetup(channel, PWM_FREQ_HZ, PWM_RESOLUTION_BITS);
  ledcAttachPin(pin, channel);
#endif
}

void pwmWrite(int pin, int channel, int duty) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  (void)channel;
  ledcWrite(pin, duty);
#else
  (void)pin;
  ledcWrite(channel, duty);
#endif
}

void driveSide(int pinEn, int channel, int pinA, int pinB, int value, bool inverted, float trim) {
  if (inverted) value = -value;
  value = constrain(static_cast<int>(value * trim), -PWM_MAX, PWM_MAX);

  // 把 1～255 映射到 MOTOR_MIN_PWM～255，避免低速時馬達只嗡嗡叫不轉
  int duty = abs(value);
  if (duty > 0) duty = map(duty, 1, PWM_MAX, MOTOR_MIN_PWM, PWM_MAX);
  // 供電保護：壓的是最後的 PWM（可以低於 MOTOR_MIN_PWM；卡住的馬達電流大約和 PWM 成正比）
  duty = static_cast<int>(duty * powerScale);

  digitalWrite(pinA, value > 0 ? HIGH : LOW);
  digitalWrite(pinB, value < 0 ? HIGH : LOW);
  pwmWrite(pinEn, channel, duty);
}

void applyLocked(int left, int right) {
  lastLeft = left;
  lastRight = right;
  braking = false;
  driveSide(PIN_ENA, CH_LEFT, PIN_IN1, PIN_IN2, left, LEFT_MOTOR_INVERTED, LEFT_TRIM);
  driveSide(PIN_ENB, CH_RIGHT, PIN_IN3, PIN_IN4, right, RIGHT_MOTOR_INVERTED, RIGHT_TRIM);
}

}  // namespace

void motorsBegin() {
  if (!lock) lock = xSemaphoreCreateMutex();
  pinMode(PIN_IN1, OUTPUT);
  pinMode(PIN_IN2, OUTPUT);
  pinMode(PIN_IN3, OUTPUT);
  pinMode(PIN_IN4, OUTPUT);
  pwmAttach(PIN_ENA, CH_LEFT);
  pwmAttach(PIN_ENB, CH_RIGHT);
  motorsStop();
}

void motorsSet(int left, int right) {
  take();
  applyLocked(left, right);
  give();
}

void motorsSetPercent(int leftPct, int rightPct) {
  leftPct = constrain(leftPct, -100, 100);
  rightPct = constrain(rightPct, -100, 100);
  motorsSet(leftPct * PWM_MAX / 100, rightPct * PWM_MAX / 100);
}

void motorsStop() {
  motorsSet(0, 0);
}

void motorsBrake() {
  take();
  braking = true;
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, HIGH);
  digitalWrite(PIN_IN3, HIGH);
  digitalWrite(PIN_IN4, HIGH);
  pwmWrite(PIN_ENA, CH_LEFT, PWM_MAX);
  pwmWrite(PIN_ENB, CH_RIGHT, PWM_MAX);
  give();
}

void motorsSetPowerScale(float scale) {
  scale = constrain(scale, 0.0f, 1.0f);
  take();
  if (scale != powerScale) {
    powerScale = scale;
    // 短路煞車時不動（煞車電流在馬達和 L298N 之間循環，不從電池拿電）
    if (!braking) applyLocked(lastLeft, lastRight);
  }
  give();
}
