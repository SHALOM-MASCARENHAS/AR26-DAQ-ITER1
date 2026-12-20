// Concept mockups for GRAPHS improvements (host only, NOT firmware). Real drawing primitives + real SIM data.
#include "../DISPLAYCODE/DISPLAYCODE.ino"
#include <string>
#include <vector>
uint32_t g_host_ms = 1000; HostSerial Serial, Serial1; HostESP ESP;
void hostGfx(int, int, int, int) {} void hostText(const char *, int, int, int, int) {} void hostCard(int, int, int, int) {}

static void savePng(const char *name)
{
  const uint8_t *b = (const uint8_t *)fb.getBuffer();
  char path[200]; snprintf(path, sizeof path, "/tmp/cc/%s.ppm", name);
  FILE *f = fopen(path, "wb"); fprintf(f, "P6\n%d %d\n255\n", SCR_W, SCR_H);
  for (int i = 0; i < SCR_W * SCR_H; i++) {
    const uint16_t v = (uint16_t)((b[2 * i] << 8) | b[2 * i + 1]);
    const uint8_t rgb[3] = {(uint8_t)(((v >> 11) & 31) * 255 / 31), (uint8_t)(((v >> 5) & 63) * 255 / 63), (uint8_t)((v & 31) * 255 / 31)};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}
// lap-distance recording (concept 2): speed + throttle vs lap fraction for the current and the previous (best) lap
static constexpr int LD = 240; static float ldCur[LD], ldBest[LD], ldCurT[LD], ldBestT[LD]; static float lastFrac = 0; static bool haveBest = false;
static std::vector<std::pair<uint32_t, int>> gShifts; static std::vector<uint32_t> gLaps; static int lastGear = -1;
static void logic(uint32_t ms)
{
  static uint32_t lastSim = g_host_ms;
  for (uint32_t t = 0; t < ms; t += 5) {
    g_host_ms += 5;
    medApplyToVehicle();
    const uint32_t el = g_host_ms - lastSim;
    if (el >= 16) {
      const float dt = el > 100 ? 0.1f : el * 0.001f; lastSim = g_host_ms; vehicleTick(dt); timingUpdate(g_host_ms, dt); historyUpdate(g_host_ms, dt);
      if (locFrac >= 0) {
        if (locFrac < lastFrac - 0.5f) { memcpy(ldBest, ldCur, sizeof ldBest); memcpy(ldBestT, ldCurT, sizeof ldBestT); haveBest = true; gLaps.push_back(g_host_ms); }
        const int k = (int)clampf(locFrac * LD, 0, LD - 1); ldCur[k] = V.spdF; ldCurT[k] = V.tps; lastFrac = locFrac;
      }
      if (V.gear != lastGear) { if (lastGear >= 0 && V.gear > 0) gShifts.push_back({g_host_ms, V.gear}); lastGear = V.gear; }
    }
  }
}
static void render() { int a, b; uiRenderLocked(g_host_ms, a, b); }

// ---- helpers over the real graph ring ----
template <class F> static void forEach(uint8_t p, uint32_t win, uint32_t now, F cb)
{
  const GDef &d = GDEF[p]; const GRing &r = gGr[d.src]; const int N = GP_N[d.src]; const int16_t *val = r.v + (size_t)d.slot * N;
  int i0 = r.count;
  for (int k = 0; k < r.count; k++) { const int idx = (r.head - 1 - k + 2 * N) % N; if ((int32_t)(now - r.t[idx]) > (int32_t)win) { i0 = k + 1; break; } }
  if (i0 > r.count) i0 = r.count;
  for (int k = i0 - 1; k >= 0; k--) { const int idx = (r.head - 1 - k + 2 * N) % N; if (val[idx] != GP_INV) cb(r.t[idx], val[idx] / d.k); }
}
static float sampleAt(uint8_t p, uint32_t tq)
{
  float best = 0; uint32_t bd = 0xFFFFFFFF;
  forEach(p, 60000, g_host_ms, [&](uint32_t t, float v) { const uint32_t dd = t > tq ? t - tq : tq - t; if (dd < bd) { bd = dd; best = v; } });
  return best;
}
static void bottomRow(const char *mode, const char *info, const char *infoVal)
{
  char b[20]; snprintf(b, sizeof b, "WINDOW %u S", (unsigned)GWIN_S[cfg.gwin]);
  button(R_GWIN, b, BS_NORMAL, false);
  button(R_GMODE, mode, BS_NORMAL, false);
  card(R_GINFO.x, R_GINFO.y, R_GINFO.w, R_GINFO.h);
  txtM(info, R_GINFO.x + 12, R_GINFO.y + R_GINFO.h / 2, F13, C_LABEL);
  txtM(infoVal, R_GINFO.x + R_GINFO.w - 12, R_GINFO.y + R_GINFO.h / 2, F16, C_WHITE, AL_R);
}
static void frameStart() { fb.fillScreen(C_BG); drawEdge(); }
static void chips() { for (int i = 0; i < GSLOTS; i++) graphChip(i, g_host_ms); }
static float xOf(uint32_t t, int x, int w, uint32_t win) { return x + w - 1 - (float)(g_host_ms - t) * (w - 1) / win; }
// plain AA polyline of one parameter into a box, value mapped lo..hi (used by the concepts)
static void poly(uint8_t p, int x, int y, int w, int h, float lo, float hi, uint16_t col, float wid = 1.4f,
                 float thrA = 1e9f, float thrR = 1e9f)
{
  const uint32_t win = graphWinMs(); bool have = false; float px = 0, py = 0, pv = 0;
  fb.setClipRect(x, y, w, h);
  forEach(p, win, g_host_ms, [&](uint32_t t, float v) {
    const float X = xOf(t, x, w, win), Y = y + h - 1 - clampf((v - lo) / (hi - lo), 0, 1) * (h - 1);
    if (have && X - px >= 0.7f) {
      const float m = fmaxf(v, pv); const uint16_t c = m >= thrR ? C_RED : (m >= thrA ? C_AMBER : col);
      aaLineF(px + 0.5f, py + 0.5f, X + 0.5f, Y + 0.5f, wid, c); px = X; py = Y; pv = v;
    } else if (!have) { px = X; py = Y; pv = v; have = true; }
  });
  fb.clearClipRect();
}
static void laneBox(int x, int y, int w, int h)
{
  const uint16_t bg = mix565(C_PANEL, C_PANEL2, 120), grid = mix565(bg, C_LINE, 80);
  fb.fillRect(x, y, w, h, bg); for (int q = 1; q < 4; q++) fb.drawFastVLine(x + w * q / 4, y, h, grid);
}

static void graphSet3();
// 1 OVERLAY: 3 traces on one big axis, each normalised to its own range (0..100 % of scale)
static void cOverlay()
{
  graphSet3(); frameStart(); chips();
  card(X0, GPL_Y, CW_FULL, GPL_H);
  const int x = X0 + 52, y = GPL_Y + 10, w = X1 - 8 - x, h = GPL_H - 20;
  laneBox(x, y, w, h);
  for (int q = 1; q < 4; q++) fb.drawFastHLine(x, y + h * q / 4, w, mix565(C_PANEL, C_LINE, 60));
  txt("100%", x - 6, y, F11, C_LABEL, AL_R); txtM("50%", x - 6, y + h / 2, F11, C_LABEL, AL_R); txt("0", x - 6, y + h - 11, F11, C_LABEL, AL_R);
  poly(GP_RPM, x, y, w, h, 0, 12000, graphCol(0), 1.6f); poly(GP_TPS, x, y, w, h, 0, 100, graphCol(1), 1.6f); poly(GP_BRAKE, x, y, w, h, 0, 100, graphCol(2), 1.6f);
  bottomRow("OVERLAY", "LAYOUT", "1 AXIS");
}
static void graphSet3() { cfg.gp[0] = GP_RPM; cfg.gp[1] = GP_TPS; cfg.gp[2] = GP_BRAKE; cfg.gp[3] = GP_OFF; cfg.gp[4] = GP_OFF; }

// 2 LAP DISTANCE + best-lap ghost
static void cLapGhost()
{
  frameStart();
  cfg.gp[0] = GP_SPEED; cfg.gp[1] = GP_TPS; cfg.gp[2] = GP_DELTA; cfg.gp[3] = GP_OFF; cfg.gp[4] = GP_OFF; chips();
  card(X0, GPL_Y, CW_FULL, GPL_H);
  const int x = X0 + 52, w = X1 - 8 - x; const int y1 = GPL_Y + 10, h1 = 110, y2 = y1 + h1 + 6, h2 = GPL_H - 20 - h1 - 6;
  laneBox(x, y1, w, h1); laneBox(x, y2, w, h2);
  const int cur = (int)clampf(lastFrac * LD, 0, LD - 1);
  auto draw = [&](const float *a, int n, int y, int h, float lo, float hi, uint16_t c, float wid) {
    fb.setClipRect(x, y, w, h);
    for (int i = 1; i < n; i++) { if (!a[i] || !a[i - 1]) continue;
      aaLineF(x + (i - 1) * (w - 1.0f) / (LD - 1) + 0.5f, y + h - 1 - (a[i - 1] - lo) / (hi - lo) * (h - 1) + 0.5f, x + i * (w - 1.0f) / (LD - 1) + 0.5f, y + h - 1 - (a[i] - lo) / (hi - lo) * (h - 1) + 0.5f, wid, c); }
    fb.clearClipRect();
  };
  const uint16_t ghost = mix565(C_PANEL, C_WHITE, 110);
  draw(ldBest, LD, y1, h1, 0, 150, ghost, 2.2f); draw(ldCur, cur + 1, y1, h1, 0, 150, graphCol(0), 1.6f);
  draw(ldBestT, LD, y2, h2, 0, 100, ghost, 2.0f); draw(ldCurT, cur + 1, y2, h2, 0, 100, graphCol(1), 1.6f);
  const int cx = x + cur * (w - 1) / (LD - 1); fb.drawFastVLine(cx, y1, h1, C_WHITE); fb.drawFastVLine(cx, y2, h2, C_WHITE);
  fb.fillRect(X0 + 8, y1, 3, h1, graphCol(0)); fb.fillRect(X0 + 8, y2, 3, h2, graphCol(1));
  txt("150", x - 6, y1, F11, C_LABEL, AL_R); txt("0", x - 6, y1 + h1 - 11, F11, C_LABEL, AL_R);
  txtM("BEST", x - 6, y1 + h1 / 2, F11, ghost, AL_R);
  txt("100", x - 6, y2, F11, C_LABEL, AL_R); txt("0", x - 6, y2 + h2 - 11, F11, C_LABEL, AL_R);
  bottomRow("LAP DIST", "VS BEST", "-0.12");
}

// 3 FREEZE + SCRUB: PUSH freezes, knob moves a cursor, chips show the values AT the cursor
static void cScrub()
{
  frameStart(); cfg.gp[0] = GP_RPM; cfg.gp[1] = GP_SPEED; cfg.gp[2] = GP_TPS; cfg.gp[3] = GP_BRAKE; cfg.gp[4] = GP_GEAR;
  const uint32_t win = graphWinMs(); const uint32_t tq = g_host_ms - 7400;
  // chips at the cursor time
  for (int i = 0; i < GSLOTS; i++) {
    const Rect r = GCHIP_R(i); const uint8_t p = cfg.gp[i]; card(r.x, r.y, r.w, r.h);
    fb.fillRect(r.x + 10, r.y + 5, r.w - 20, 3, graphCol(i)); txt(GDEF[p].name, r.x + 10, r.y + 13, F13, C_LABEL);
    char b[12]; graphFmt(p, sampleAt(p, tq), b, sizeof b); txtFit(b, r.x + r.w - 9, r.y + r.h - 9, r.w - 19, F25, C_AMBER, AL_R);
  }
  card(X0, GPL_Y, CW_FULL, GPL_H);
  graphLanes(X0 + 8, GPL_Y + 8, CW_FULL - 16, GPL_H - 16, true, g_host_ms);
  const int lx = X0 + 8 + 44, lw = CW_FULL - 16 - 44; const int cx = (int)xOf(tq, lx, lw, win);
  for (int k = 0; k < 2; k++) fb.drawFastVLine(cx + k, GPL_Y + 8, GPL_H - 16, C_AMBER);
  aaTri(cx - 6, GPL_Y + 2, cx + 7, GPL_Y + 2, cx, GPL_Y + 9, C_AMBER);
  button(R_GWIN, "FROZEN", BS_ARMED, false);
  button(R_GMODE, "-7.4 S", BS_NORMAL, false);
  card(R_GINFO.x, R_GINFO.y, R_GINFO.w, R_GINFO.h); txtM("KNOB = SCRUB", R_GINFO.x + R_GINFO.w / 2, R_GINFO.y + R_GINFO.h / 2, F13, C_LABEL, AL_C);
}

// 4 EVENT MARKERS: gear changes, lap line, alert flag on the time axis
static void cEvents()
{
  frameStart(); cfg.gp[0] = GP_RPM; cfg.gp[1] = GP_SPEED; cfg.gp[2] = GP_TPS; cfg.gp[3] = GP_BRAKE; cfg.gp[4] = GP_OFF; chips();
  card(X0, GPL_Y, CW_FULL, GPL_H);
  const int top = GPL_Y + 22; graphLanes(X0 + 8, top, CW_FULL - 16, GPL_H - 30, true, g_host_ms);
  const uint32_t win = graphWinMs(); const int lx = X0 + 52, lw = CW_FULL - 16 - 44;
  fb.fillRect(lx, GPL_Y + 6, lw, 14, mix565(C_PANEL, C_PANEL2, 60));          // marker rail
  for (auto &s : gShifts) { if (g_host_ms - s.first > win) continue; const int x = (int)xOf(s.first, lx, lw, win);
    fb.drawFastVLine(x, top, GPL_H - 30, mix565(C_PANEL, C_WHITE, 70));
    char b[4]; snprintf(b, sizeof b, "%d", s.second); txtM(b, x, GPL_Y + 13, F11, s.second ? C_WHITE : C_GREEN, AL_C); }
  for (uint32_t t : gLaps) { if (g_host_ms - t > win) continue; const int x = (int)xOf(t, lx, lw, win);
    for (int k = 0; k < 2; k++) fb.drawFastVLine(x + k, top, GPL_H - 30, C_PURPLE);
    aaRRect(x - 15, GPL_Y + 6, 30, 14, 4, C_PURPLE); txtM("LAP", x, GPL_Y + 13, F11, C_INK, AL_C); }
  { const int x = (int)xOf(g_host_ms - 3200, lx, lw, win); aaRRect(x - 16, GPL_Y + 6, 32, 14, 4, C_AMBER); txtM("ECT", x, GPL_Y + 13, F11, C_INK, AL_C);
    fb.drawFastVLine(x, top, GPL_H - 30, C_AMBER); }
  bottomRow("ROLL", "MARKERS", "ON");
}

// 5 STATS + PEAK HOLD: per lane MIN / AVG / MAX column, peak dot held on the trace
static void cStats()
{
  frameStart(); graphSet3(); cfg.gp[3] = GP_SPEED; chips();
  card(X0, GPL_Y, CW_FULL, GPL_H);
  const int sw = 92, gx = X0 + 8, gw = CW_FULL - 16 - sw - 6;
  graphLanes(gx, GPL_Y + 8, gw, GPL_H - 16, true, g_host_ms);
  uint8_t a[GSLOTS]; const int n = graphActive(a); const int gap = n > 3 ? 4 : 6, lh = (GPL_H - 16 - gap * (n - 1)) / n;
  for (int i = 0; i < n; i++) {
    const uint8_t p = cfg.gp[a[i]]; float mn = 1e9f, mx = -1e9f, s = 0; int c = 0; uint32_t tmx = 0;
    forEach(p, graphWinMs(), g_host_ms, [&](uint32_t t, float v) { if (v < mn) mn = v; if (v > mx) { mx = v; tmx = t; } s += v; c++; });
    const int y = GPL_Y + 8 + i * (lh + gap), x = gx + gw + 6;
    fb.fillRect(x, y, sw, lh, mix565(C_PANEL, C_PANEL2, 120));
    char b[16]; const int row = lh / 3;
    auto rowTxt = [&](int k, const char *l, float v, uint16_t col) { char vv[12]; graphFmt(p, v, vv, sizeof vv);
      txtM(l, x + 6, y + row * k + row / 2, F11, C_LABEL); txtM(vv, x + sw - 6, y + row * k + row / 2, F11, col, AL_R); };
    rowTxt(0, "MAX", mx, graphCol(a[i])); rowTxt(1, "AVG", c ? s / c : 0, C_WHITE); rowTxt(2, "MIN", mn, C_LABEL); (void)b;
    // peak-hold marker on the trace
    const GRange &g = gRange[a[i]]; const int lx = gx + 44, lw = gw - 44;
    const int px = (int)xOf(tmx, lx, lw, graphWinMs()), py = (int)(y + lh - 1 - (mx - g.lo) / (g.hi - g.lo) * (lh - 1));
    aaRing(px, py, 4, C_WHITE);
  }
  bottomRow("ROLL", "STATS", "20 S");
}

// 6 THRESHOLD BANDS: alarm zones shaded, the trace turns amber / red past the limit
static void cThresh()
{
  frameStart(); cfg.gp[0] = GP_BTFL; cfg.gp[1] = GP_BTFR; cfg.gp[2] = GP_ECT; cfg.gp[3] = GP_VBAT; cfg.gp[4] = GP_OFF; chips();
  card(X0, GPL_Y, CW_FULL, GPL_H);
  struct L { uint8_t p; float lo, hi, a, r; bool below; };
  const L ls[4] = {{GP_BTFL, 100, 260, 200, 230, false}, {GP_BTFR, 100, 260, 200, 230, false}, {GP_ECT, 70, 110, 88, 98, false}, {GP_VBAT, 12, 15, 13.4f, 12.8f, true}};
  const int x = X0 + 52, w = X1 - 8 - x, gap = 6, lh = (GPL_H - 16 - 3 * gap) / 4;
  for (int i = 0; i < 4; i++) {
    const L &l = ls[i]; const int y = GPL_Y + 8 + i * (lh + gap); laneBox(x, y, w, lh);
    auto Yv = [&](float v) { return (int)(y + lh - 1 - clampf((v - l.lo) / (l.hi - l.lo), 0, 1) * (lh - 1)); };
    const uint16_t ba = mix565(mix565(C_PANEL, C_PANEL2, 120), C_AMBER, 40), br = mix565(mix565(C_PANEL, C_PANEL2, 120), C_RED, 55);
    if (!l.below) { fb.fillRect(x, Yv(l.r), w, Yv(l.a) - Yv(l.r), ba); fb.fillRect(x, y, w, Yv(l.r) - y, br); }
    else { fb.fillRect(x, Yv(l.a), w, Yv(l.r) - Yv(l.a), ba); fb.fillRect(x, Yv(l.r), w, y + lh - Yv(l.r), br); }
    fb.drawFastHLine(x, Yv(l.a), w, C_AMBER); fb.drawFastHLine(x, Yv(l.r), w, C_RED);
    if (!l.below) poly(l.p, x, y, w, lh, l.lo, l.hi, graphCol(i), 1.6f, l.a, l.r);
    else poly(l.p, x, y, w, lh, l.lo, l.hi, graphCol(i), 1.6f);
    fb.fillRect(X0 + 8, y, 3, lh, graphCol(i));
    char t[12];
    graphTick(l.p, l.r, l.hi - l.lo, t, sizeof t); txtM(t, x - 6, Yv(l.r), F11, C_RED, AL_R);
  }
  bottomRow("ROLL", "ALARMS", "2 HIGH");
}

// 7 SCALE LOCK: AUTO by default, PUSH-hold on a lane = lock its scale (padlock + fixed range)
static void cLock()
{
  frameStart(); graphSet3(); cfg.gp[3] = GP_SPEED; chips();
  card(X0, GPL_Y, CW_FULL, GPL_H);
  graphLanes(X0 + 8, GPL_Y + 8, CW_FULL - 16, GPL_H - 16, true, g_host_ms);
  uint8_t a[GSLOTS]; const int n = graphActive(a); const int gap = n > 3 ? 4 : 6, lh = (GPL_H - 16 - gap * (n - 1)) / n;
  for (int i = 0; i < n; i++) {
    const int y = GPL_Y + 8 + i * (lh + gap), x = X1 - 8 - 58;
    const bool lock = i == 3 || i == 1;
    aaRRect(x, y + 4, 52, 16, 5, lock ? C_AMBER : mix565(C_PANEL, C_PANEL2, 200));
    // padlock glyph
    const int px = x + 8, py = y + 9; aaRRectLine(px, py - 3, 7, 6, 3, lock ? C_INK : C_LABEL); fb.fillRect(px - 1, py + 1, 9, 6, lock ? C_INK : C_LABEL);
    txtM(lock ? "LOCK" : "AUTO", x + 46, y + 12, F11, lock ? C_INK : C_LABEL, AL_R);
  }
  bottomRow("ROLL", "LOCKED", "2");
}

// 8 PRESETS: one press loads a whole set (DRIVER / ENGINE / CHASSIS / BRAKES / CUSTOM)
static void cPresets()
{
  frameStart(); cfg.gp[0] = GP_SPEED; cfg.gp[1] = GP_TPS; cfg.gp[2] = GP_BRAKE; cfg.gp[3] = GP_GEAR; cfg.gp[4] = GP_GLAT; chips();
  card(X0, GPL_Y, CW_FULL, GPL_H);
  graphLanes(X0 + 8, GPL_Y + 8, CW_FULL - 16, GPL_H - 16, true, g_host_ms);
  const char *pr[5] = {"DRIVER", "ENGINE", "CHASSIS", "BRAKES", "CUSTOM"};
  const int bw = (CW_FULL - 4 * 6) / 5;
  for (int i = 0; i < 5; i++) { const Rect r{(int16_t)(X0 + i * (bw + 6)), GBT_Y, (int16_t)bw, GBT_H}; button(r, pr[i], i == 0 ? BS_GO : BS_NORMAL, false); }
}

int main()
{
  inputStart(); uiInputInit();
  fb.setColorDepth(16); fb.setPsram(false); fb.createSprite(SCR_W, SCR_H);
  gFbOk = true; gFbDouble = false;
  for (int m = 0; m < MD_COUNT; m++) { gModeScr[m] = 0; for (int i = 0; i < MODES[m].n; i++) { gPageMode[MODES[m].pg[i]] = (uint8_t)m; gPageScr[MODES[m].pg[i]] = (uint8_t)i; } }
  for (int i = 0; i < PG_COUNT; i++) nav.focus[i] = -1;
  gUiMtx = xSemaphoreCreateMutex(); gRespQ = xQueueCreate(2, sizeof(RespMsg)); gTxMutex = xSemaphoreCreateMutex();
  vehicleInit(); cfg = CFG_DEFAULT; themeApply();
  uiGoPage(PG_GRAPH, 1); nav.ring = false;
  setSource(true); logic(200000);                   // ~3 laps on the sim oval, recorded on the GRAPHS page
  // settle the auto scales with a few real renders
  for (int k = 0; k < 40; k++) { logic(60); render(); }
  while (!(lastFrac > 0.55f && lastFrac < 0.62f)) logic(20);   // mid-lap (concept 2 shows a half-done lap)
  for (int k = 0; k < 3; k++) { logic(20); render(); }
  struct C { const char *n; void (*f)(); uint8_t win; } cs[] = {
    {"c1_overlay", cOverlay, 1}, {"c2_lap_ghost", cLapGhost, 1}, {"c3_freeze_scrub", cScrub, 1}, {"c4_event_markers", cEvents, 1},
    {"c5_stats_peak", cStats, 1}, {"c6_threshold_bands", cThresh, 3}, {"c7_scale_lock", cLock, 1}, {"c8_presets", cPresets, 1}};
  for (auto &c : cs) { cfg.gwin = c.win; for (int k = 0; k < 3; k++) render(); c.f(); savePng(c.n); }
  cfg.gwin = 1; graphSet3(); cfg.gp[3] = GP_SPEED; render(); savePng("c0_current");
  printf("ok, laps %zu shifts %zu best %d\n", gLaps.size(), gShifts.size(), (int)haveBest);
  return 0;
}
