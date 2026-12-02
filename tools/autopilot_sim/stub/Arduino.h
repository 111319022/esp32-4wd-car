// 電腦上模擬用的極簡 Arduino.h：只提供 autopilot.cpp 用到的函式（時間由模擬器控制）
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

using std::max;
using std::min;

unsigned long millis();  // 由 sim.cpp 提供（模擬時間）
long random(long howBig);  // 由 sim.cpp 提供（固定種子，結果可重現）

inline long map(long x, long inMin, long inMax, long outMin, long outMax) {
  return (x - inMin) * (outMax - outMin) / (inMax - inMin) + outMin;
}

template <class T, class L, class H>
T constrain(T x, L lo, H hi) {
  return x < lo ? static_cast<T>(lo) : (x > hi ? static_cast<T>(hi) : x);
}
