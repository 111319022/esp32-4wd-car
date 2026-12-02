// sonar.h — 三顆 HC-SR04 輪流測距（正前 → 左前 → 正前 → 右前，正前更新得比較快）
#pragma once

enum SonarId { SONAR_LEFT = 0, SONAR_CENTER = 1, SONAR_RIGHT = 2, SONAR_COUNT = 3 };

void sonarBegin();

// 每次呼叫最多量一顆；距離上次量測未滿 SONAR_INTERVAL_MS 就直接返回 false
// 量測時會阻塞最多 SONAR_TIMEOUT_US（約 20 ms）
bool sonarUpdate();

// 最近一次量到的距離（cm）。左前、右前突然變近很多（> SONAR_JUMP_CM）的讀值，要 SONAR_CONFIRM_WINDOW_MS 內
// 同一顆再量到一次才採用（擋假回音）；正前不做確認。
// 沒收到回波時：剛剛（SONAR_DROPOUT_HOLD_MS 內）量到近的東西就沿用那個距離，
// 否則是 SONAR_MAX_CM
int sonarCm(SonarId id);

// 從上次呼叫到現在，這顆有幾次沒收到回波（給 LOG 快照用，呼叫後歸零）
unsigned long sonarTakeDropouts(SonarId id);

// 左前、右前「突然變近、還在等確認」的讀值（cm）；沒有就是 -1。防撞輔助拿來先減速（可能是真的障礙物）
int sonarPendingCm(SonarId id);

// 從上次呼叫到現在，這顆有幾次「突然變近、但沒被證實」的假回音被擋掉（正前永遠是 0）（給 LOG 快照用，呼叫後歸零）
unsigned long sonarTakeGhosts(SonarId id);

// 三顆都多久沒收到任何回音（ms）。很久都沒有 → 多半是超音波沒電（電池開關沒開：超音波吃 L298N 的 5V）、
// GND 沒共地或線鬆了；這時防撞輔助完全沒作用（D29：主程式會記 LOG 提醒）
unsigned long sonarAllSilentMs();
