// autopilot.h — 自動避障（非阻塞的狀態機）
#pragma once

// ESCAPE：偵測到在同一區打轉，轉大約半圈離開（D20）
enum class AutoState { CRUISE, BACKUP, TURN, ESCAPE };

// 進入自動模式時呼叫，從「直行」狀態開始
void autopilotReset();

// 依三顆超音波的距離（cm）算出左右輪速度（%，-100～100）
void autopilotStep(int leftCm, int centerCm, int rightCm, int& leftPct, int& rightPct);

AutoState autopilotState();

// 開機以來因為「在同一區打轉」而脫困幾次（給 LOG 看行為記憶有沒有在作用）
unsigned long autopilotEscapeCount();
const char* autopilotStateName();
