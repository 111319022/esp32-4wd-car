// extras.h — 選配的車燈與喇叭（由 config.h 的 FEATURE_LIGHTS / FEATURE_BUZZER 開關）
#pragma once

void extrasBegin();

// lightTogglePressed：車燈鍵剛按下（手把 B 或手機「大燈」）→ 大燈開／關（D34）
// hornHeld：按住喇叭鍵（手把 A 或手機「喇叭」鈕），只有這時蜂鳴器才響（D31）
// leftPct、rightPct：這一圈實際送給馬達的輸出；往後走就自動亮倒車燈（D34）
void extrasUpdate(bool lightTogglePressed, bool hornHeld, int leftPct, int rightPct);

// 大燈現在是不是開著（給手機網頁顯示按鈕狀態、LOG 快照）
bool extrasHeadlightOn();
bool extrasReverseLightOn();

// 遙控斷線、送 LOG 時：關倒車燈和蜂鳴器；大燈維持原狀（只有車燈鍵能開關，D34）
void extrasOff();

// 喇叭調音（序列埠「horn」指令用；改的值重開機回到 config.h 的 BUZZER_VOLUME_PCT／BUZZER_PITCH_SHIFT）
void extrasHornTest(bool start);          // true = 從頭試播 BUZZER_TEST_MS（不用連手把、不會動馬達）；false = 停
void extrasHornSetVolume(int pct);        // 1～100
void extrasHornSetPitch(int semitones);   // 半音，負數 = 降低
int extrasHornVolume();
int extrasHornPitch();
