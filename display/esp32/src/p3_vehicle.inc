
// =====================================================================================
// ===================== vehicle model, local timing (sim / legacy), history ===========
// =====================================================================================
Vehicle V = {}; bool simEnabled = false; uint32_t dataSeq = 0; float peakF = 0, peakG = 0;
float gLatH[GN], gLongH[GN]; int gHead = 0;
float trX[TN], trY[TN]; int trCount = 0, trHead = 0;           // track map points (metres, local frame)
float trSfX = 0, trSfY = 0; bool trSf = false;                   // start/finish gate
static double trLat0 = 0, trLon0 = 0; static bool trHave = false;
static bool gTrackFromV7 = false;                                 // map fed by TRACK frames (else GPS lat/lon)

bool speedValid() { return isOk(VB_SPD) || V.fix || isOk(VB_WFL) || isOk(VB_WFR); }
float dispSpeed()
{
  if (isOk(VB_SPD)) return V.spdF;                                // v7: fused GPS + wheel speed from the STM32
  if (V.fix) return V.spd;
  if (isOk(VB_WFL) && isOk(VB_WFR)) return (V.wFL + V.wFR) * 0.5f;
  return isOk(VB_WFL) ? V.wFL : (isOk(VB_WFR) ? V.wFR : 0.0f);
}
bool parked() { return speedValid() ? dispSpeed() < PARKED_KMH : (!isOk(VB_RPM) || V.rpm < 500.0f); }
bool linkAlive() { DisplayFramePkt f; uint32_t t; const uint32_t now = millis(); return medGetFrame(&f, &t) && msSince(now, t) <= MED_TIMEOUT_MS; }

static bool gV7Live = false;                                      // VEH_FAST fresh (set by medApplyToVehicle)
void logToggle()
{
  if (gV7Live) espCmd(V.sdLog ? ECMD_LOG_STOP : ECMD_LOG_START);   // v7 STM32: binary command, ACKed
  else uartSendLine(V.sdLog ? "LOG,STOP" : "LOG,START");          // v6 STM32: $LOG line
}

static void trackClear() { trCount = 0; trHead = 0; trHave = false; trSf = false; }
static void trackAdd(float x, float y)
{
  if (trCount) {                                                  // decimate: one point per >= 3 m
    const int last = (trHead + TN - 1) % TN; const float dx = x - trX[last], dy = y - trY[last];
    if (dx * dx + dy * dy < 9.0f) return;
  }
  trX[trHead] = x; trY[trHead] = y; trHead = (trHead + 1) % TN; if (trCount < TN) trCount++;
}

static void graphInit(); static void graphReset(); static void graphSimTick(uint32_t now);   // v8.2 GRAPHS history (p3b_graph)
void historyReset()
{
  memset(gLatH, 0, sizeof gLatH); memset(gLongH, 0, sizeof gLongH); gHead = 0;
  graphReset();
  trackClear(); peakF = 0; peakG = 0;
}
void historyUpdate(uint32_t now, float dt)
{
  static uint32_t tG = 0, tT = 0;
  if (isOk(VB_BF)) { if (V.brkF > peakF) peakF = V.brkF; }
  if (isOk(VB_IMU)) { float g = sqrtf(V.gLat * V.gLat + V.gLong * V.gLong); if (g > peakG) peakG = g; }
  (void)dt;
  // v8.2: the G-G trail is page work: recorded only while DYNAMICS is open, starts empty when it opens
  static bool gOn = false; const bool on = uiPage == PG_DYN;
  if (on && !gOn) { memset(gLatH, 0, sizeof gLatH); memset(gLongH, 0, sizeof gLongH); gHead = 0; }
  gOn = on;
  if (on && now - tG >= 100) { tG = now; gLatH[gHead] = isOk(VB_IMU) ? V.gLat : 0; gLongH[gHead] = isOk(VB_IMU) ? V.gLong : 0; gHead = (gHead + 1) % GN; }
  if (!gTrackFromV7 && now - tT >= 200 && V.fix) {                // legacy / sim: map from lat/lon
    tT = now;
    if (!trHave) { trLat0 = V.lat; trLon0 = V.lon; trHave = true; }
    trackAdd((float)((V.lon - trLon0) * 111320.0 * cos(trLat0 * DEG_TO_RAD)), (float)((V.lat - trLat0) * 110540.0));
  }
}
void setSource(bool sim)
{
  simEnabled = sim;
  if (sim) simInit();
  else { V.valid = 0; V.fix = false; V.sdOk = false; V.sdLog = false; historyReset(); }
  dataSeq++;
}
void vehicleInit() { V.valid = 0; graphInit(); historyReset(); }
void vehicleTick(float dt) { if (simEnabled) { simStep(dt); graphSimTick(millis()); } }

// ---- local timing model: used in SIM mode and with a v6 STM32 (no TIMING / PERF frames) ----
static bool lapRunning = false;
static uint32_t currentLapTime = 0, lastLapTime = 0, bestLapTime = 0, lapStartMs = 0;
uint32_t lapCount = 0;
static uint32_t locSec[3], locBestSec[3], locSecStart = 0; static uint8_t locSecIdx = 0;
static bool locLastBest = false;
static float locFrac = -1;                                        // lap progress 0..1 (sim only, -1 unknown)
static float locBestT[101]; static bool locBestValid = false;     // best lap time at each 1 % of the lap
static float locCurT[101];
static int32_t locDelta = 0; static bool locHasDelta = false;

void splitLap()
{
  const uint32_t now = millis();
  if (!lapRunning) { lapStartMs = locSecStart = now; lapRunning = true; currentLapTime = 0; locSecIdx = 0; memset(locSec, 0, sizeof locSec); return; }
  lastLapTime = now - lapStartMs; lapCount++;
  if (locSecIdx < 3) locSec[locSecIdx] = now - locSecStart;
  for (int i = 0; i < 3; i++) if (locSec[i] && (!locBestSec[i] || locSec[i] < locBestSec[i])) locBestSec[i] = locSec[i];
  locLastBest = bestLapTime == 0 || lastLapTime < bestLapTime;
  if (locLastBest) { bestLapTime = lastLapTime; memcpy(locBestT, locCurT, sizeof locBestT); locBestValid = locFrac >= 0; }
  lapStartMs = locSecStart = now; locSecIdx = 0; memset(locSec, 0, sizeof locSec);
}

// ESP-side perf runs (sim / legacy only; the v7 STM32 sends PERF frames)
static uint8_t locAccState = 0, locBrkState = 0; static bool locAccArmed = false;
static uint32_t locAccT0 = 0, locBrkT0 = 0; static float loc40 = 0, loc60 = 0, loc100 = 0, locBrkD = 0, locBrkT = 0, locBrkV0 = 0;
static uint16_t locAccRuns = 0, locBrkRuns = 0;
void resetRuns()
{
  locAccState = locBrkState = 0; locAccArmed = false; loc40 = loc60 = loc100 = locBrkD = locBrkT = locBrkV0 = 0;
  locAccRuns = locBrkRuns = 0;
}
static void updateMetrics(float v, uint32_t now, float dt)
{
  switch (locAccState) {
    case 0: if (v <= 1.0f) locAccArmed = true;
            if (locAccArmed && v > 1.5f) { locAccT0 = now; loc40 = loc60 = loc100 = 0; locAccArmed = false; locAccState = 1; locAccRuns++; }
            break;
    case 1: { const float el = (now - locAccT0) / 1000.0f;
            if (!loc40 && v >= 40.0f) loc40 = el;
            if (!loc60 && v >= 60.0f) loc60 = el;
            if (v >= 100.0f) { loc100 = el; locAccState = 2; }
            else if (v < 1.0f || el > 30.0f) locAccState = 0;
            break; }
    default: if (v < 1.0f) locAccState = 0; break;
  }
  switch (locBrkState) {
    case 0: if (v >= 40.0f) locBrkState = 1; break;
    case 1: if (isOk(VB_BF) && V.brkF > 3.0f && v >= 30.0f) { locBrkT0 = now; locBrkD = 0; locBrkV0 = v; locBrkState = 2; } break;
    case 2: locBrkD += (v / 3.6f) * dt;
            if (v <= 1.0f) { locBrkT = (now - locBrkT0) / 1000.0f; locBrkState = 3; locBrkRuns++; }
            else if (!isOk(VB_BF) || V.brkF < 1.0f) locBrkState = 1;
            break;
    default: if (v >= 40.0f) locBrkState = 1; break;
  }
}
void timingUpdate(uint32_t now, float dt)
{
  if (lapRunning) {
    currentLapTime = now - lapStartMs;
    if (locFrac >= 0) {                                           // sim: sectors at 1/3, 2/3 + live delta
      const int k = (int)clampf(locFrac * 100.0f, 0, 100);
      locCurT[k] = currentLapTime / 1000.0f;
      while (locSecIdx < 2 && locFrac >= (locSecIdx + 1) / 3.0f) { locSec[locSecIdx] = now - locSecStart; locSecStart = now; locSecIdx++; }
      locHasDelta = locBestValid && bestLapTime;
      if (locHasDelta) locDelta = (int32_t)((locCurT[k] - locBestT[k]) * 1000.0f);
    }
  }
  if (speedValid()) updateMetrics(dispSpeed(), now, dt);
}

// ---- v7 data (copied from the RX task store once per logic cycle) ----
static V7Store gV7;                                               // logic + render context (under gUiMtx)
static bool gV7Timing = false, gV7Perf = false;

void lapViewGet(LapView &o)
{
  memset(&o, 0, sizeof o);
  if (gV7Live && gV7.timCnt) {
    const VehFastPkt &f = gV7.fast; const TimingPkt &t = gV7.tim;
    o.v7 = true; o.timing = (f.flags & VF_TIMING) && f.lap_ms != INV_I32 && f.lap_ms >= 0;
    o.lapMs = o.timing ? f.lap_ms : 0;
    o.hasDelta = (f.flags & VF_DELTA) && f.delta_ms != INV_I32;
    o.deltaMs = o.hasDelta ? f.delta_ms : 0;
    o.lapNo = (uint16_t)(f.lap_no ? f.lap_no : t.lap_no + 1);
    o.lastMs = t.last_ms; o.bestMs = t.best_ms; o.theoMs = t.theo_best_ms; o.predMs = t.predicted_ms;
    o.lastBest = t.last_flags & 1; o.distM = t.lap_dist_m;
    o.nSec = t.n_sectors > 6 ? 6 : t.n_sectors;
    for (int i = 0; i < 6; i++) { o.sec[i] = t.sector_ms[i]; o.bestSec[i] = t.best_sector_ms[i]; }
    return;
  }
  o.timing = lapRunning; o.lapMs = (int32_t)currentLapTime; o.lapNo = (uint16_t)(lapCount + 1);
  o.lastMs = lastLapTime; o.bestMs = bestLapTime; o.lastBest = locLastBest;
  o.hasDelta = locHasDelta; o.deltaMs = locDelta;
  if (locFrac >= 0) {
    o.nSec = 3; uint32_t th = 0;
    for (int i = 0; i < 3; i++) { o.sec[i] = locSec[i]; o.bestSec[i] = locBestSec[i]; th += locBestSec[i]; }
    o.theoMs = (locBestSec[0] && locBestSec[1] && locBestSec[2]) ? th : 0;
    if (locHasDelta && bestLapTime) o.predMs = (uint32_t)((int32_t)bestLapTime + locDelta);
  }
}

void perfViewGet(PerfView &o)
{
  memset(&o, 0, sizeof o);
  if (gV7Perf) {
    const PerfPkt &a = gV7.acc, &b = gV7.brk;
    o.accOk = gV7.accCnt > 0; o.accRun = a.run_no; o.accFlags = a.flags;
    o.t40 = (a.flags & 1) ? a.t40_ms : 0; o.t60 = (a.flags & 2) ? a.t60_ms : 0; o.t100 = (a.flags & 4) ? a.t100_ms : 0;
    o.t75 = (a.flags & 8) ? a.t75m_ms : 0; o.v75 = a.v75m_x100 / 100.0f;
    o.brkOk = gV7.brkCnt > 0; o.brkRun = b.run_no; o.brkFlags = b.flags;
    o.brkDist = b.brake_dist_cm / 100.0f; o.brkTime = b.brake_time_ms / 1000.0f;
    o.d100 = b.brake_100_0_cm / 100.0f; o.d60 = b.brake_60_0_cm / 100.0f; o.v0 = b.v0_x100 / 100.0f;
    o.peakDecel = b.peak_decel_mg / 1000.0f; o.meanDecel = b.mean_decel_mg / 1000.0f; o.peakBpsF = b.peak_bpsf_kpa / 100.0f;
    return;
  }
  o.accOk = locAccRuns > 0; o.accRun = locAccRuns;
  o.t40 = (uint32_t)(loc40 * 1000); o.t60 = (uint32_t)(loc60 * 1000); o.t100 = (uint32_t)(loc100 * 1000);
  o.brkOk = locBrkRuns > 0; o.brkRun = locBrkRuns; o.brkDist = locBrkD; o.brkTime = locBrkT; o.v0 = locBrkV0;
  if (locBrkT > 0) o.meanDecel = locBrkV0 / 3.6f / locBrkT / 9.81f;
}
