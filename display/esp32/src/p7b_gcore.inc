// =====================================================================================
// ============ v8.3 GRAPHS core: geometry, FREEZE + scrub, TinyML 2 s predictor ========
// =====================================================================================
// ---- geometry (single source: the nav widget rects in p8 and the drawing in p10c both use these) ----
//   y   8..56   5 slot chips (48 px): name + violet trend arrow (predicted, +2 s), live value (+ unit when it fits)
//   y  62..312  plot card: gear strip 66..80, lanes 83..282 (stacked, own scale each), axis row 286..310
//   axis row:   [MODE ROLL/SWEEP/FROZEN] [WINDOW] -15S -10S -5S [NOW] [AI +2 S ......]
//   lanes, x:   gutter 21..64 | history 65..331 | AI future zone 332..421 (2 s) | value tags 422..464
//               (prediction off or SWEEP: history uses the full 65..464)
static constexpr int GCH_Y = Y0, GCH_H = 48, GCH_W = (CW_FULL - 4 * 6) / 5, GCH_DX = GCH_W + 6;   // 87 px chips
static constexpr int GPL_Y = GCH_Y + GCH_H + 6, GPL_H = Y1 - GPL_Y;                               // plot card
static constexpr int GIN_X = X0 + 8, GIN_R = X1 - 8;                                              // card inner
static constexpr int GLX = GIN_X + 44, GLW = GIN_R - GLX;                                         // lanes (all)
static constexpr int GGR_Y = GPL_Y + 4, GGR_H = 15;                                               // gear strip
static constexpr int GAX_H = 24, GAX_Y = Y1 - 2 - GAX_H;                                          // axis row
static constexpr int GLN_Y = GGR_Y + GGR_H + 2, GLN_H = GAX_Y - 4 - GLN_Y;                       // lanes area
static constexpr int GTAG_W = 43;                                                                 // value tags
static constexpr int GHW_P = (GLW - GTAG_W) * 3 / 4, GFUT_W = GLW - GTAG_W - GHW_P;              // history / future
static constexpr int GFUT_X = GLX + GHW_P;
#define GCHIP_R(i) Rect{(int16_t)(X0 + (i) * GCH_DX), (int16_t)GCH_Y, (int16_t)((i) == 4 ? X1 - (X0 + 4 * GCH_DX) : GCH_W), (int16_t)GCH_H}
static constexpr Rect R_GFRZ  {(int16_t)GLX, (int16_t)GGR_Y, (int16_t)GLW, (int16_t)(GLN_Y + GLN_H - GGR_Y)};
static constexpr Rect R_GMODE {(int16_t)GIN_X, (int16_t)GAX_Y, 46, (int16_t)GAX_H};                 // fits "FROZEN"
static constexpr Rect R_GWIN  {(int16_t)(GIN_X + 46 + 4), (int16_t)GAX_Y, 42, (int16_t)GAX_H};
static constexpr Rect R_GPRED {(int16_t)GFUT_X, (int16_t)GAX_Y, (int16_t)(GIN_R - GFUT_X), (int16_t)GAX_H};
static_assert(GLN_H >= 190 && GFUT_W >= 80 && GAX_Y + GAX_H <= Y1 - 2, "GRAPHS v8.3 geometry");

static constexpr uint16_t GWIN_S[4] = {10, 20, 30, 60};
static uint32_t graphWinMs() { return (uint32_t)GWIN_S[cfg.gwin < 4 ? cfg.gwin : 1] * 1000u; }
static bool graphFut() { return cfg.gpred && cfg.gmode == 0; }   // future zone shown (prediction on, ROLL)
static int graphHistW() { return graphFut() ? GHW_P : GLW; }      // history width in px

// ---- FREEZE (state in p3b: gGrFrz). EVENT CONTEXT (logic task, gUiMtx held). ----
static uint32_t graphFrzMaxOff() { const uint32_t w = graphWinMs(); return w > 1000u ? w - 1000u : 0u; }
static void graphFreeze(bool on)
{
  if (on == gGrFrz.on) return;
  if (on) {
    const GRing &r = gGr[GS_FAST];
    gGrFrz.tF = r.count ? r.lastMs : millis();                    // the newest sample = the right edge
    gGrFrz.off = 0;
  }
  gGrFrz.on = on;                                                 // off: recording resumes (the pause shows as a gap)
}
static void graphScrub(int detents)                               // knob / UP / DOWN: one detent = window / 80
{
  if (!gGrFrz.on || !detents) return;
  const int32_t st = (int32_t)(graphWinMs() / 80u), o = (int32_t)gGrFrz.off - detents * st;   // + = later in time
  gGrFrz.off = o < 0 ? 0u : ((uint32_t)o > graphFrzMaxOff() ? graphFrzMaxOff() : (uint32_t)o);
}
static void graphScrubX(int x)                                    // touch drag on the frozen plot
{
  if (!gGrFrz.on) return;
  const int hw = graphHistW(), xr = GLX + hw - 1;
  const float d = (float)(xr - (x < GLX ? GLX : (x > xr ? xr : x))) * graphWinMs() / hw;
  gGrFrz.off = d > graphFrzMaxOff() ? graphFrzMaxOff() : (uint32_t)d;
}

// newest stored sample of parameter p at or before t (false: none, invalid, or older than 3 intervals + 250 ms)
static bool graphValAt(uint8_t p, uint32_t t, float &v)
{
  if (!gGrOk || p == GP_OFF || p >= GP_COUNT) return false;
  const GDef &d = GDEF[p]; const GRing &r = gGr[d.src]; const int N = GP_N[d.src];
  const uint32_t gap = r.perMs > 0 ? (uint32_t)fmaxf(250.0f, r.perMs * 3.0f) : 250u;
  for (int k = 0; k < r.count; k++) {
    const int i = (r.head - 1 - k + 2 * N) % N;
    if ((int32_t)(r.t[i] - t) > 0) continue;
    if ((uint32_t)(t - r.t[i]) > gap) return false;
    const int16_t q = r.v[d.slot * N + i]; if (q == GP_INV) return false;
    v = q / d.k; return true;
  }
  return false;
}

// =====================================================================================
// TinyML predictor (tools/tinyml/train.py writes the weights into p3c_model.inc)
//   in : SPEED, THROTTLE, BRAKE, RPM, G LAT, G LONG at t0 - 0.9 s ... t0, every 0.1 s (60 values, normalised)
//   out: change of SPEED, THROTTLE, BRAKE, RPM at t0 + 0.25 ... 2.0 s (32 values) + their test error sd (cone)
//   MLP 60 -> 24 ReLU -> 32 in float: 2,208 multiply-adds, 9 KB of weights in flash, no heap, no RTOS calls.
// It runs in the render task ONLY while GRAPHS is drawn with prediction on: at most 10 times a second live,
// and only when the cursor moves while frozen. Any missing / invalid / stale input = no prediction (never guessed).
// The prediction is a display aid only: nothing (alerts, shift light, logging) uses it.
// =====================================================================================
static constexpr int PR_CH = 4, PR_H = 8;                         // predicted channels, horizons (0.25 s apart)
static const uint8_t PR_IN_P[6] = {GP_SPEED, GP_TPS, GP_BRAKE, GP_RPM, GP_GLAT, GP_GLONG};
static const float PR_SC[6] = {150, 100, 100, 12000, 1.5f, 1.5f};  // must match train.py SC
static const float PR_MAX[PR_CH] = {400, 100, 250, 20000};         // physical clamp (lower bound 0)
static_assert(PM_NI == 60 && PM_NH == 24 && PM_NO == PR_CH * PR_H, "model shape = predictor code");
struct GPred { bool ok; uint32_t t0; float v0[PR_CH], v[PR_CH][PR_H], sd[PR_CH][PR_H]; };
static GPred gPredLive = {}, gPredHold = {}, gPredCur = {};      // live (t0 = now) / frozen at tF / at the cursor
static uint32_t gPredRuns = 0, gPredLiveMs = 0;                   // host: inference count (page-only + rate checks)
static int predCh(uint8_t p) { for (int c = 0; c < PR_CH; c++) if (PR_IN_P[c] == p) return c; return -1; }

static void predForward(const float *x, float *y)                 // the MLP (also run by the host test vector check)
{
  float h[PM_NH];
  for (int j = 0; j < PM_NH; j++) h[j] = PM_B1[j];
  for (int i = 0; i < PM_NI; i++) { const float xi = x[i]; if (xi == 0.0f) continue; const float *w = PM_W1 + i * PM_NH; for (int j = 0; j < PM_NH; j++) h[j] += xi * w[j]; }
  for (int o = 0; o < PM_NO; o++) y[o] = PM_B2[o];
  for (int j = 0; j < PM_NH; j++) { const float a = h[j]; if (a <= 0.0f) continue; const float *w = PM_W2 + j * PM_NO; for (int o = 0; o < PM_NO; o++) y[o] += a * w[o]; }
}
// one pass back through the fast ring: the sample at or before each of t0, t0-100 ... t0-900
static bool predInputs(uint32_t t0, float x[60])
{
  const GRing &r = gGr[GS_FAST]; const int N = GP_N[GS_FAST];
  if (!gGrOk || r.count < 2 || GDEF[GP_SPEED].src != GS_FAST) return false;
  int k = 0;
  for (int s = 0; s < 10; s++) {
    const uint32_t tq = t0 - (uint32_t)s * 100u;
    while (k < r.count && (int32_t)(r.t[(r.head - 1 - k + 2 * N) % N] - tq) > 0) k++;
    if (k >= r.count) return false;                               // not 0.9 s of history yet
    const int i = (r.head - 1 - k + 2 * N) % N;
    if ((uint32_t)(tq - r.t[i]) > 150u) return false;             // gap (link lost / paused)
    for (int c = 0; c < 6; c++) {
      const int16_t q = r.v[GDEF[PR_IN_P[c]].slot * N + i]; if (q == GP_INV) return false;
      x[(9 - s) * 6 + c] = q / GDEF[PR_IN_P[c]].k / PR_SC[c];
    }
  }
  return true;
}
static bool predRun(uint32_t t0, GPred &P)
{
  P.ok = false; P.t0 = t0;
  float x[60], y[PM_NO];
  if (!predInputs(t0, x)) return false;
#ifndef HOST_PREVIEW
  const uint32_t us0 = micros();
#endif
  predForward(x, y); gPredRuns++;
#ifndef HOST_PREVIEW
  static uint8_t shown = 0;                                       // bench check: the real cost, first 3 runs after boot
  if (shown < 3) { shown++; const uint32_t us = micros() - us0; if (Serial.availableForWrite() >= 48) Serial.printf("[AI] inference %u us\n", (unsigned)us); }
#endif
  for (int c = 0; c < PR_CH; c++) {
    P.v0[c] = x[54 + c] * PR_SC[c];
    for (int k = 0; k < PR_H; k++) {
      const float v = (x[54 + c] + y[c * PR_H + k]) * PR_SC[c];
      P.v[c][k] = v < 0 ? 0 : (v > PR_MAX[c] ? PR_MAX[c] : v);
      P.sd[c][k] = PM_SD[c * PR_H + k] * PR_SC[c];
    }
  }
  P.ok = true; return true;
}
// RENDER CONTEXT (gUiMtx held), GRAPHS page only
static void graphPredTick(uint32_t now)
{
  if (!cfg.gpred) { gPredLive.ok = gPredHold.ok = gPredCur.ok = false; return; }
  if (!gGrFrz.on) {
    gPredHold = GPred{}; gPredCur = GPred{};                       // t0 = 0: recomputed on the next freeze
    if (graphFut() && (gPredLiveMs == 0 || msSince(now, gPredLiveMs) >= 100)) { gPredLiveMs = now ? now : 1; predRun(now, gPredLive); }
    if (!graphFut()) gPredLive.ok = false;
    return;
  }
  gPredLive.ok = false;
  if (gPredHold.t0 != gGrFrz.tF) predRun(gGrFrz.tF, gPredHold);
  const uint32_t tc = gGrFrz.tF - gGrFrz.off;
  if (gPredCur.t0 != tc) predRun(tc, gPredCur);
}
