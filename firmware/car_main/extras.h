// extras.h — 選配的車燈與喇叭（由 config.h 的 FEATURE_LIGHTS / FEATURE_BUZZER 開關）
#pragma once

void extrasBegin();

// lightTogglePressed：B 剛按下；hornHeld：按住喇叭鍵（手把 A 或手機「喇叭」鈕），只有這時蜂鳴器才響（D31）
// stopped：左右輪都是 0；reversing：兩側都在後退（只給煞車燈用）
void extrasUpdate(bool lightTogglePressed, bool hornHeld, bool stopped, bool reversing);

// 立刻關掉所有燈和蜂鳴器（例如手把斷線時）
void extrasOff();

// 喇叭調音（序列埠「horn」指令用；改的值重開機回到 config.h 的 BUZZER_VOLUME_PCT／BUZZER_PITCH_SHIFT）
void extrasHornTest(bool start);          // true = 從頭試播 BUZZER_TEST_MS（不用連手把、不會動馬達）；false = 停
void extrasHornSetVolume(int pct);        // 1～100
void extrasHornSetPitch(int semitones);   // 半音，負數 = 降低
int extrasHornVolume();
int extrasHornPitch();
