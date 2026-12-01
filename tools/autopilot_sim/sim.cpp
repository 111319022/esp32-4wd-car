// 自動避障／防撞輔助 電腦模擬器（D19）
//
// 直接編譯 firmware/car_main/autopilot.cpp（和車上同一份程式、同一份 config.h），放進隨機擺了柱子和紙箱的場地跑，
// 統計碰撞次數。改 config.h 的 AUTO_* 參數後重跑，就能先在電腦上比較好壞，再上實車確認。
//
// 編譯與執行（在專案根目錄）：
//   c++ -std=c++17 -O2 -Itools/autopilot_sim/stub -Ifirmware/car_main \
//       tools/autopilot_sim/sim.cpp firmware/car_main/autopilot.cpp -o /tmp/autopilot_sim
//   /tmp/autopilot_sim                 # 自動避障：50 個隨機場地 × 2 分鐘
//   /tmp/autopilot_sim --manual        # 手動模式：全速直衝牆／柱子，看防撞輔助停不停得住
//   /tmp/autopilot_sim --hold 0 --order old   # 模擬舊版超音波（沒有漏回音保持、三顆輪流）
//   /tmp/autopilot_sim --trace 3       # 印出第 3 個場地的逐步紀錄（可貼到試算表畫軌跡）
//
// 模型都是估計值（車速、慣性、超音波漏回音的機率），只能拿來「比較」參數好壞，最後以實車 LOG 為準。
// 手動防撞的邏輯是 car_main.ino manualDrive() 的簡化複本，改那邊時這裡要一起改。

#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "Arduino.h"
#include "autopilot.h"
#include "config.h"

namespace {

unsigned long simMs = 0;

// ===== 車子與環境的估計參數 =====
constexpr double kDt = 0.010;            // 模擬步長 10 ms（實車 loop 約 1～22 ms）
constexpr double kCarLen = 26.0;         // 車長 cm
constexpr double kCarWid = 16.0;         // 車寬 cm
constexpr double kTrack = 14.0;          // 左右輪距 cm
constexpr double kSlip = 0.6;            // 四驅坦克轉向的打滑係數（原地轉比理想慢）
constexpr double kVmax = 80.0;           // 100% 時的車速 cm/s（TT 馬達 + L298N 壓降，估計）
constexpr double kAccelTau = 0.12;       // 加速的時間常數 s
constexpr double kCoastDecel = 200.0;    // 滑行減速 cm/s²
constexpr double kBrakeDecel = 600.0;    // 短路煞車減速 cm/s²
constexpr double kBeamHalfDeg = 15.0;    // 超音波波束半角
double kSpecularDeg = 12.0;              // 入射角小於這個才有回音（斜面會把聲波彈開）；--specular 可改
constexpr double kPillarMaxCm = 120.0;   // 細柱子回音弱，超過這個距離量不到
double kRandomDropout = 0.08;            // 其他原因的隨機漏回音機率；--dropout 可改
constexpr double kPi = 3.14159265358979;

struct Circle {
  double x, y, r;
};
struct Rect {
  double x0, y0, x1, y1;
};

struct World {
  double w = 400, h = 300;
  std::vector<Circle> pillars;
  std::vector<Rect> boxes;
};

struct Hit {
  double t;
  double nx, ny;
  bool pillar;
};

bool rayCircle(double px, double py, double dx, double dy, const Circle& c, Hit& h) {
  double fx = px - c.x, fy = py - c.y;
  double b = fx * dx + fy * dy;
  double cc = fx * fx + fy * fy - c.r * c.r;
  double disc = b * b - cc;
  if (disc < 0) return false;
  double t = -b - std::sqrt(disc);
  if (t < 0) return false;
  double hx = px + dx * t, hy = py + dy * t;
  h = {t, (hx - c.x) / c.r, (hy - c.y) / c.r, true};
  return true;
}

// 射線打到軸對齊矩形（從外面打進去）
bool rayRect(double px, double py, double dx, double dy, const Rect& r, Hit& h) {
  double tmin = -1e9, tmax = 1e9, nx = 0, ny = 0;
  double o[2] = {px, py}, d[2] = {dx, dy}, lo[2] = {r.x0, r.y0}, hi[2] = {r.x1, r.y1};
  for (int i = 0; i < 2; i++) {
    if (std::fabs(d[i]) < 1e-9) {
      if (o[i] < lo[i] || o[i] > hi[i]) return false;
      continue;
    }
    double t1 = (lo[i] - o[i]) / d[i], t2 = (hi[i] - o[i]) / d[i];
    double n = -1;
    if (t1 > t2) {
      std::swap(t1, t2);
      n = 1;
    }
    if (t1 > tmin) {
      tmin = t1;
      nx = (i == 0) ? n : 0;
      ny = (i == 1) ? n : 0;
    }
    tmax = std::min(tmax, t2);
  }
  if (tmin > tmax || tmin < 0) return false;
  h = {tmin, nx, ny, false};
  return true;
}

// 射線從場地內部打到外牆
bool rayWalls(const World& w, double px, double py, double dx, double dy, Hit& h) {
  double best = 1e9, nx = 0, ny = 0;
  if (dx > 1e-9 && (w.w - px) / dx < best) best = (w.w - px) / dx, nx = -1, ny = 0;
  if (dx < -1e-9 && -px / dx < best) best = -px / dx, nx = 1, ny = 0;
  if (dy > 1e-9 && (w.h - py) / dy < best) best = (w.h - py) / dy, nx = 0, ny = -1;
  if (dy < -1e-9 && -py / dy < best) best = -py / dy, nx = 0, ny = 1;
  h = {best, nx, ny, false};
  return best < 1e9;
}

std::mt19937 rng(1);
double urand() {
  return std::uniform_real_distribution<double>(0, 1)(rng);
}

// 一顆超音波量一次：波束內射 11 條線，入射角夠正的才有回音，回報最近的；沒回音回傳 -1
int pingSonar(const World& w, double sx, double sy, double heading) {
  if (urand() < kRandomDropout) return -1;
  double best = 1e9;
  for (int k = -5; k <= 5; k++) {
    double a = heading + k * kBeamHalfDeg / 5 * kPi / 180;
    double dx = std::cos(a), dy = std::sin(a);
    Hit nearest{1e9, 0, 0, false}, h;
    if (rayWalls(w, sx, sy, dx, dy, h) && h.t < nearest.t) nearest = h;
    for (auto& c : w.pillars)
      if (rayCircle(sx, sy, dx, dy, c, h) && h.t < nearest.t) nearest = h;
    for (auto& r : w.boxes)
      if (rayRect(sx, sy, dx, dy, r, h) && h.t < nearest.t) nearest = h;
    if (nearest.t > SONAR_MAX_CM) continue;
    double cosInc = -(dx * nearest.nx + dy * nearest.ny);
    if (cosInc < std::cos(kSpecularDeg * kPi / 180)) continue;  // 太斜：聲波彈開
    if (nearest.pillar && nearest.t > kPillarMaxCm) continue;
    best = std::min(best, nearest.t);
  }
  if (best > SONAR_MAX_CM) return -1;
  return static_cast<int>(best + (urand() - 0.5) * 2);
}

struct Car {
  double x, y, th;     // 車子中心、朝向（rad，逆時針為正）
  double vl = 0, vr = 0;
};

// 車身外框取樣點（世界座標）
void bodyPoints(const Car& c, std::vector<std::pair<double, double>>& pts) {
  pts.clear();
  double cs = std::cos(c.th), sn = std::sin(c.th);
  auto add = [&](double fx, double fy) { pts.push_back({c.x + fx * cs - fy * sn, c.y + fx * sn + fy * cs}); };
  for (double f = -kCarLen / 2; f <= kCarLen / 2 + 0.01; f += kCarLen / 6) {
    add(f, kCarWid / 2);
    add(f, -kCarWid / 2);
  }
  for (double s = -kCarWid / 2; s <= kCarWid / 2 + 0.01; s += kCarWid / 4) {
    add(kCarLen / 2, s);
    add(-kCarLen / 2, s);
  }
}

bool collides(const World& w, const Car& c) {
  static std::vector<std::pair<double, double>> pts;
  bodyPoints(c, pts);
  for (auto& p : pts) {
    if (p.first < 0 || p.second < 0 || p.first > w.w || p.second > w.h) return true;
    for (auto& ci : w.pillars)
      if ((p.first - ci.x) * (p.first - ci.x) + (p.second - ci.y) * (p.second - ci.y) < ci.r * ci.r) return true;
    for (auto& r : w.boxes)
      if (p.first > r.x0 && p.first < r.x1 && p.second > r.y0 && p.second < r.y1) return true;
  }
  return false;
}

double approach(double v, double target, bool brake) {
  if (target == 0) {
    double dec = (brake ? kBrakeDecel : kCoastDecel) * kDt;
    if (std::fabs(v) <= dec) return 0;
    return v - (v > 0 ? dec : -dec);
  }
  return v + (target - v) * (kDt / kAccelTau);
}

// 推進一步。回傳是否碰到東西
bool stepCar(const World& w, Car& c, int leftPct, int rightPct, bool brake) {
  c.vl = approach(c.vl, kVmax * leftPct / 100.0, brake);
  c.vr = approach(c.vr, kVmax * rightPct / 100.0, brake);
  Car next = c;
  double v = (c.vl + c.vr) / 2;
  double om = (c.vr - c.vl) / kTrack * kSlip;
  next.th += om * kDt;
  next.x += v * std::cos(c.th) * kDt;
  next.y += v * std::sin(c.th) * kDt;
  if (!collides(w, next)) {
    c = next;
    return false;
  }
  // 撞到：試著只轉、只走、只沿 x 或 y 滑（實車貼著牆會被推著滑，不會整台黏住）
  Car tries[4] = {c, c, c, c};
  tries[0].th = next.th;
  tries[1].x = next.x, tries[1].y = next.y;
  tries[2].x = next.x;
  tries[3].y = next.y;
  for (auto& t : tries) {
    if (!collides(w, t)) {
      c.x = t.x, c.y = t.y, c.th = t.th;
      break;
    }
  }
  c.vl *= 0.5;
  c.vr *= 0.5;
  return true;
}

// ===== 超音波排程與漏回音保持（對應 sonar.cpp）=====
struct Sonar {
  bool newOrder = true;
  unsigned long holdMs = SONAR_DROPOUT_HOLD_MS;
  int dist[3] = {SONAR_MAX_CM, SONAR_MAX_CM, SONAR_MAX_CM};
  int lastValid[3] = {SONAR_MAX_CM, SONAR_MAX_CM, SONAR_MAX_CM};
  unsigned long lastValidMs[3] = {0, 0, 0};
  int idx = 0;
  unsigned long lastPing = 0;

  void update(const World& w, const Car& c) {
    if (simMs - lastPing < static_cast<unsigned long>(SONAR_INTERVAL_MS)) return;
    lastPing = simMs;
    static const int kNew[] = {1, 0, 1, 2}, kOld[] = {0, 1, 2};
    int i = newOrder ? kNew[idx % 4] : kOld[idx % 3];
    idx = (idx + 1) % (newOrder ? 4 : 3);
    // 感測器裝在車頭：左前 +30°（往左）、正前 0°、右前 −30°
    static const double kAngle[3] = {30, 0, -30}, kSide[3] = {5, 0, -5};
    double cs = std::cos(c.th), sn = std::sin(c.th);
    double sx = c.x + kCarLen / 2 * cs - kSide[i] * sn, sy = c.y + kCarLen / 2 * sn + kSide[i] * cs;
    int cm = pingSonar(w, sx, sy, c.th + kAngle[i] * kPi / 180);
    if (cm >= 0) {
      dist[i] = lastValid[i] = cm;
      lastValidMs[i] = simMs;
    } else {
      bool recentNear = lastValid[i] < SONAR_HOLD_MAX_CM && simMs - lastValidMs[i] < holdMs;
      dist[i] = (holdMs > 0 && recentNear) ? lastValid[i] : SONAR_MAX_CM;
    }
  }
};

World randomWorld(int seed) {
  rng.seed(seed * 7919 + 17);
  World w;
  auto freeOfStart = [](double x, double y, double margin) {
    return std::hypot(x - 40, y - 150) > 45 + margin;
  };
  int nPillars = 4 + seed % 4;
  int nBoxes = 3 + seed % 3;
  while (static_cast<int>(w.pillars.size()) < nPillars) {
    Circle c{30 + urand() * (w.w - 60), 30 + urand() * (w.h - 60), 2.5 + urand() * 5};
    if (freeOfStart(c.x, c.y, c.r)) w.pillars.push_back(c);
  }
  while (static_cast<int>(w.boxes.size()) < nBoxes) {
    double bw = 25 + urand() * 25, bh = 20 + urand() * 25;
    double x = 20 + urand() * (w.w - 40 - bw), y = 20 + urand() * (w.h - 40 - bh);
    if (freeOfStart(x + bw / 2, y + bh / 2, std::max(bw, bh) / 2)) w.boxes.push_back({x, y, x + bw, y + bh});
  }
  return w;
}

struct AutoResult {
  int collisions = 0;
  double distance = 0;
  double stuckSec = 0;  // 貼著障礙物的時間
};

AutoResult runAuto(int seed, Sonar sonarTemplate, double seconds, bool trace) {
  World w = randomWorld(seed);
  Car c{40, 150, 0};
  Sonar s = sonarTemplate;
  simMs = 1000;
  s.lastPing = 0;
  autopilotReset();
  AutoResult r;
  bool wasHit = false;
  if (trace) std::printf("t_ms,x,y,heading_deg,state,dl,dc,dr,ol,or,hit\n");
  for (int n = 0; n < static_cast<int>(seconds / kDt); n++) {
    simMs += static_cast<unsigned long>(kDt * 1000);
    s.update(w, c);
    int l = 0, rr = 0;
    autopilotStep(s.dist[0], s.dist[1], s.dist[2], l, rr);
    double px = c.x, py = c.y;
    bool hit = stepCar(w, c, l, rr, false);
    r.distance += std::hypot(c.x - px, c.y - py);
    if (hit && !wasHit) r.collisions++;
    if (hit) r.stuckSec += kDt;
    wasHit = hit;
    if (trace && n % 5 == 0)
      std::printf("%lu,%.1f,%.1f,%.0f,%s,%d,%d,%d,%d,%d,%d\n", simMs, c.x, c.y, c.th * 180 / kPi, autopilotStateName(),
                  s.dist[0], s.dist[1], s.dist[2], l, rr, hit);
  }
  return r;
}

// ===== 手動模式：car_main.ino manualDrive() 的簡化複本 =====
struct ManualOut {
  int l, r;
  bool brake;
};

bool prevBlock = false;
unsigned long blockStart = 0;

ManualOut manualNew(int throttle, int steer, int dl, int dc, int dr, int limit) {
  bool forward = throttle > 0;
  bool block = forward && (dc < ASSIST_STOP_CM || (dl < ASSIST_SIDE_STOP_CM && steer < ASSIST_SIDE_AWAY_PCT) ||
                           (dr < ASSIST_SIDE_STOP_CM && steer > -ASSIST_SIDE_AWAY_PCT));
  if (block && !prevBlock) blockStart = simMs;
  prevBlock = block;
  if (block) {
    throttle = 0;
  } else if (forward && dc < ASSIST_SLOW_CM) {
    throttle = std::min<int>(throttle, map(dc, ASSIST_STOP_CM, ASSIST_SLOW_CM, ASSIST_SLOW_MIN_PCT, 100));
  }
  ManualOut o{constrain(throttle + steer, -100, 100) * limit / 100, constrain(throttle - steer, -100, 100) * limit / 100,
              false};
  if (block && simMs - blockStart < ASSIST_BRAKE_MS) o = {0, 0, true};
  return o;
}

// 舊版（2026-12-01 以前）：只看正前 < 25 cm，油門歸零後滑行
ManualOut manualOld(int throttle, int steer, int, int dc, int, int limit) {
  if (dc < 25 && throttle > 0) throttle = 0;
  return {constrain(throttle + steer, -100, 100) * limit / 100, constrain(throttle - steer, -100, 100) * limit / 100,
          false};
}

// 全速直衝牆或柱子（不轉向），每種情況跑 20 次（漏回音是隨機的），看撞到幾次
void runManual(bool useNew, Sonar sonarTemplate) {
  struct Case {
    std::string name;
    World w;
    Car start;
  };
  std::vector<Case> cases;
  char name[64];
  for (int deg : {0, 20, 40, 60}) {
    // 右牆在 x = 350；車子從離撞擊點 (350, 300) 250 cm 處出發，行進方向和牆的法線夾 deg 度
    World w;
    w.w = 350;
    w.h = 600;
    double th = deg * kPi / 180;
    std::snprintf(name, sizeof(name), "斜 %2d° 衝向牆", deg);
    cases.push_back({name, w, Car{350 - 250 * std::cos(th), 300 - 250 * std::sin(th), th}});
  }
  for (double off : {0.0, 6.0, 10.0}) {
    World w;
    w.w = 800;
    w.h = 600;
    w.pillars.push_back({400, 300 + off, 4});
    std::snprintf(name, sizeof(name), "直衝柱子（偏 %2.0f cm）", off);
    cases.push_back({name, w, Car{150, 300, 0}});
  }

  int total = 0, crashes = 0;
  for (auto& cs : cases) {
    for (int boost = 0; boost <= 1; boost++) {
      int limit = boost ? SPEED_LIMIT_BOOST_PCT : SPEED_LIMIT_NORMAL_PCT;
      int crashTrials = 0;
      constexpr int kTrials = 20;
      for (int trial = 0; trial < kTrials; trial++) {
        rng.seed(trial * 31 + boost);
        Car c = cs.start;
        Sonar s = sonarTemplate;
        simMs = 1000;
        prevBlock = false;
        bool hit = false;
        for (int n = 0; n < 600 && !hit; n++) {  // 6 秒
          simMs += 10;
          s.update(cs.w, c);
          ManualOut o = useNew ? manualNew(100, 0, s.dist[0], s.dist[1], s.dist[2], limit)
                               : manualOld(100, 0, s.dist[0], s.dist[1], s.dist[2], limit);
          hit = stepCar(cs.w, c, o.l, o.r, o.brake);
        }
        if (hit) crashTrials++;
      }
      total += kTrials;
      crashes += crashTrials;
      std::printf("  %-28s %s：撞到 %2d／%d 次\n", cs.name.c_str(), boost ? "加速 100%" : "平常  85%", crashTrials, kTrials);
    }
  }
  std::printf("手動防撞（%s）：共撞到 %d／%d 次\n", useNew ? "新版" : "舊版", crashes, total);
}

}  // namespace

unsigned long millis() {
  return simMs;
}

int main(int argc, char** argv) {
  Sonar sonar;
  int worlds = 50, trace = -1;
  double seconds = 120;
  bool manual = false, manualOldLogic = false;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--hold" && i + 1 < argc) sonar.holdMs = std::strtoul(argv[++i], nullptr, 10);
    else if (a == "--order" && i + 1 < argc) sonar.newOrder = std::string(argv[++i]) != "old";
    else if (a == "--worlds" && i + 1 < argc) worlds = std::atoi(argv[++i]);
    else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
    else if (a == "--trace" && i + 1 < argc) trace = std::atoi(argv[++i]);
    else if (a == "--specular" && i + 1 < argc) kSpecularDeg = std::atof(argv[++i]);
    else if (a == "--dropout" && i + 1 < argc) kRandomDropout = std::atof(argv[++i]);
    else if (a == "--manual") manual = true;
    else if (a == "--manual-old") manual = manualOldLogic = true;
    else {
      std::printf("用法：%s [--manual|--manual-old] [--hold ms] [--order new|old] [--worlds N] [--seconds S] [--trace N] [--specular 度] [--dropout 機率]\n",
                  argv[0]);
      return 1;
    }
  }

  if (manual) {
    runManual(!manualOldLogic, sonar);
    return 0;
  }
  if (trace >= 0) {
    runAuto(trace, sonar, seconds, true);
    return 0;
  }

  int collisions = 0, cleanWorlds = 0;
  double distance = 0, stuck = 0;
  for (int i = 0; i < worlds; i++) {
    AutoResult r = runAuto(i, sonar, seconds, false);
    collisions += r.collisions;
    distance += r.distance;
    stuck += r.stuckSec;
    if (r.collisions == 0) cleanWorlds++;
  }
  std::printf("自動避障：%d 個場地 × %.0f 秒\n", worlds, seconds);
  std::printf("  碰撞 %d 次（每分鐘 %.2f 次）；完全沒撞的場地 %d／%d\n", collisions, collisions / (worlds * seconds / 60),
              cleanWorlds, worlds);
  std::printf("  平均每場行駛 %.1f m（每公尺碰撞 %.2f 次）；貼著障礙物的時間平均 %.1f 秒／場\n", distance / worlds / 100,
              collisions / std::max(distance / 100, 0.01), stuck / worlds);
  return 0;
}
