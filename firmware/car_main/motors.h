// motors.h — L298N 坦克式驅動（左側一組、右側一組）
#pragma once

void motorsBegin();

// 速度 -255～255，正值前進、負值後退、0 停止（滑行）
void motorsSet(int left, int right);

// 速度 -100～100（%），內部換算成 PWM
void motorsSetPercent(int leftPct, int rightPct);

void motorsStop();

// 短路煞車：L298N 兩支方向腳同為 HIGH、致能全開，馬達兩端短路，比滑行（motorsStop）停得快
void motorsBrake();

// 供電保護（D26）：把之後所有的 PWM 乘上 scale（0～1），並立刻用目前的指令重算。
// 由 battery.cpp 的電壓取樣工作呼叫（電池瞬間被拉低時壓低馬達電流，避免 ESP32 BROWNOUT）
void motorsSetPowerScale(float scale);
