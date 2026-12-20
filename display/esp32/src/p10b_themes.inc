// =====================================================================================
// ===================== v8 THEMES: MAIN + TRACK layouts ================================
// =====================================================================================
// Theme 0 (APEX) uses the v7 pgMain/pgTrack unchanged. Every other theme draws its own MAIN and TRACK
// here from the same data the v7 pages use (gDispRpm / gRpmShown / smSpd / smTpsF / smBrkF / LapView),
// so values, smoothing, anti-tear slew and the shift-light maths (segCol = the LED strip) are identical.
// Rules kept in every theme: gear never red (N green), only the RPM graphic + RPM number go red at the
// shift point, no blue anywhere near redline, front brake only, no animation except the shift pattern.
// All other pages keep the v7 layout and pick up the theme through card()/shape()/palette/number font.

#ifdef HOST_PREVIEW
static inline void zoneCard(int x, int y, int w, int h) { hostCard(x - 3, y - 3, w + 6, h + 6); }   // text area of a cardless design (no edge to keep clear of)
static inline void zoneGfx(int x, int y, int w, int h) { hostGfx(x, y, w, h); }
#else
static inline void zoneCard(int, int, int, int) {}
static inline void zoneGfx(int, int, int, int) {}
#endif

// ---- geometry helpers (all integer triangles into the PSRAM frame: cheap, no per-pixel library work) ----
static inline void quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, uint16_t c)
{
  aaQuad(x0, y0, x1, y1, x2, y2, x3, y3, c);                 // v8.1: one anti-aliased polygon
}
static inline void arcQuad(float cx, float cy, float r0, float r1, float a0, float a1, uint16_t c)   // degrees, screen (y down)
{ aaArc(cx, cy, r0, r1, a0, a1, c); }                                  // v8.1: exact AA annular sector (was 4-degree polygons)
static inline float polX(float cx, float r, float a) { return cx + r * cosf(a * (float)DEG_TO_RAD); }
static inline float polY(float cy, float r, float a) { return cy + r * sinf(a * (float)DEG_TO_RAD); }
static void par(int x, int y, int w, int h, int k, uint16_t c)              // parallelogram leaning right by k
{
  if (w <= k || h <= 0) return;
  quad(x + k, y, x + w, y, x + w - k, y + h, x, y + h, c);
}

// ---- one snapshot of everything a home screen shows ----
struct HV {
  char rpm[8], spd[8], gear[2], lap[12], delta[12], last[12], best[12], clt[8], bat[8], thr[8], brk[12];
  bool rpmOk, spdOk, gearOk, cltOk, batOk, thrOk, brkOk, shift;
  uint16_t gearCol, deltaC, lastC; LapView L;
};
static void hvGet(HV &h)
{
  h.rpmOk = gDispRpmOk; h.shift = gDispRpmOk && gDispRpm >= cfg.shift;
  if (h.rpmOk) snprintf(h.rpm, sizeof h.rpm, "%d", gLedTestUntil ? ((int)(gDispRpm + 25) / 50) * 50 : gRpmShown); else strcpy(h.rpm, "--");
  h.spdOk = speedValid(); if (h.spdOk) snprintf(h.spd, sizeof h.spd, "%d", (int)(smSpd + 0.5f)); else strcpy(h.spd, "--");
  gearStr(h.gear); h.gearOk = isOk(VB_GEAR); h.gearCol = !h.gearOk ? C_DIM : (V.gear <= 0 ? C_GREEN : C_WHITE);
  lapViewGet(h.L);
  if (h.L.timing) fmtLap((uint32_t)h.L.lapMs, h.lap, sizeof h.lap); else strcpy(h.lap, "--");
  if (h.L.hasDelta) fmtDelta(h.L.deltaMs, h.delta, sizeof h.delta); else strcpy(h.delta, "--");
  h.deltaC = h.L.hasDelta ? deltaCol(h.L.deltaMs) : C_DIM;
  if (h.L.lastMs) fmtLap(h.L.lastMs, h.last, sizeof h.last); else strcpy(h.last, "--");
  h.lastC = h.L.lastMs ? (h.L.lastBest ? C_PURPLE : C_WHITE) : C_DIM;
  if (h.L.bestMs) fmtLap(h.L.bestMs, h.best, sizeof h.best); else strcpy(h.best, "--");
  h.cltOk = isOk(VB_ECT); if (h.cltOk) snprintf(h.clt, sizeof h.clt, "%d", (int)lroundf(V.ect)); else strcpy(h.clt, "--");
  h.batOk = isOk(VB_VBAT); if (h.batOk) snprintf(h.bat, sizeof h.bat, "%.1f", V.vbat); else strcpy(h.bat, "--");
  h.thrOk = isOk(VB_TPS); if (h.thrOk) snprintf(h.thr, sizeof h.thr, "%d%%", (int)(V.tps + 0.5f)); else strcpy(h.thr, "--");
  h.brkOk = isOk(VB_BF); if (h.brkOk) snprintf(h.brk, sizeof h.brk, "%.0f BAR", V.brkF); else strcpy(h.brk, "--");
}
static inline uint16_t rpmNumCol(const HV &h) { return !h.rpmOk ? C_DIM : (h.shift ? C_RED : C_WHITE); }
static inline int32_t dSign(const HV &h) { return !h.L.hasDelta ? 0 : (h.L.deltaMs >= 20 ? 1 : (h.L.deltaMs <= -20 ? -1 : 0)); }
static inline uint16_t deltaTint(const HV &h, uint8_t a) { const int s = dSign(h); return s > 0 ? mix565(C_PANEL, C_RED, a) : (s < 0 ? mix565(C_PANEL, C_GREEN, a) : C_PANEL); }
static inline uint16_t deltaSolid(const HV &h) { const int s = dSign(h); return s > 0 ? C_RED : (s < 0 ? C_GREEN : C_PANEL2); }

// ---- telemetry history (sampled by the renderer every 40 ms whatever page is open) ----
static constexpr int PT_N = 100, DG_N = 120;
static uint8_t gPtT[PT_N], gPtB[PT_N]; static int gPtHead = 0;      // last 4 s of throttle / brake (0..255)
static int16_t gDg[DG_N]; static int gDgN = 0; static uint16_t gDgLap = 0xFFFF;   // delta (ms/10) vs lap fraction
static void themeSample(uint32_t now)
{
  // v8.2: only the TELEMETRY theme's MAIN / TRACK draw these traces: sample only there, start empty on open
  static bool on0 = false; const bool on = TH.style == CS_BRACKET && (uiPage == PG_MAIN || uiPage == PG_TRACK);
  if (on && !on0) { memset(gPtT, 0, sizeof gPtT); memset(gPtB, 0, sizeof gPtB); gPtHead = 0; gDgN = 0; gDgLap = 0xFFFF; }
  on0 = on;
  if (!on) return;
  static uint32_t tP = 0;
  if (!tP || (int32_t)(now - tP) > 400) tP = now - 40;                // after a pause: one sample, no burst
  while ((int32_t)(now - tP) >= 40) {
    tP += 40;
    gPtT[gPtHead] = (uint8_t)clampf(smTpsF * 255.0f, 0, 255); gPtB[gPtHead] = (uint8_t)clampf(smBrkF * 255.0f, 0, 255);
    gPtHead = (gPtHead + 1) % PT_N;
  }
  LapView L; lapViewGet(L);
  if (!L.timing) { gDgN = 0; gDgLap = 0xFFFF; return; }
  if (L.lapNo != gDgLap) { gDgLap = L.lapNo; gDgN = 0; }
  if (!L.hasDelta) return;
  const float ref = L.bestMs ? (float)L.bestMs : 90000.0f;
  const int bin = (int)clampf(L.lapMs / ref * DG_N, 0, DG_N - 1);
  const int16_t v = (int16_t)clampf(L.deltaMs / 10.0f, -32000, 32000);
  while (gDgN <= bin) gDg[gDgN++] = v;                                // fill skipped bins with the current value
  gDg[bin] = v;
}

// ---- shared pieces ----
static void lapRow(int x, int y, int w, int h, const HV &h_)
{
  char b[16]; card(x, y, w, h);
  snprintf(b, sizeof b, "LAP %u", h_.L.lapNo);
  txtM(h_.L.timing ? b : "LAP", x + 12, y + h / 2, F13, C_LABEL);
  txtFit(h_.lap, x + w - 12, y + (h + F32) / 2, w - 80, F32, h_.L.timing ? C_WHITE : C_DIM, AL_R);
}
static void deltaStrip(int x, int y, int w, int hh, const HV &h)   // +-2 s from the centre
{
  zoneGfx(x, y - 2, w, hh + 4);
  fb.fillRect(x, y, w, hh, C_TRACK);
  if (h.L.hasDelta) {
    const int cx = x + w / 2, dw = (int)(clampf(h.L.deltaMs / 2000.0f, -1, 1) * (w / 2));
    if (dw > 0) fb.fillRect(cx, y, dw, hh, C_RED); else if (dw < 0) fb.fillRect(cx + dw, y, -dw, hh, C_GREEN);
  }
  fb.fillRect(x + w / 2 - 1, y - 2, 2, hh + 4, C_WHITE);
}

// =====================================================================================
// 2  READY - KTM orange, everything slanted, italic numerals, rising RPM ramp, orange gear slab
// =====================================================================================
static void readyRamp(int x, int y, int w, int h, int n, float lo, uint32_t now)
{
  zoneGfx(x, y, w + 2, h);
  const int gap = 3; const float sw = (w - gap * (n - 1) - 6) / (float)n;
  for (int i = 0; i < n; i++) {
    const float t = (float)i / (n - 1), hh = h * (lo + (1 - lo) * powf(t, 1.3f)), k = 6.0f * hh / h;
    const float sx = x + i * (sw + gap);
    quad(sx + k, y + h - hh, sx + sw + k, y + h - hh, sx + sw, y + h - 1, sx, y + h - 1, segCol(i, n, now));
  }
}
static void readyGear(int x, int y, int w, int h, const HV &hv)
{
  const uint16_t slab = !hv.gearOk ? C_PANEL2 : (V.gear <= 0 ? C_GREEN : TH.accent);
  par(x, y, w, h, 14, slab);
  zoneCard(x, y, w, h);
  if (hv.gearOk) txt(hv.gear, x + w / 2, y + (h - F116) / 2, F116, C_INK, AL_C);
  else txt(hv.gear, x + w / 2, y + h / 2 - 16, F32, C_DIM, AL_C);
}
static void readyPedal(int x, int y, int w, int h, const char *lbl, float f, uint16_t col, const char *val, bool ok)
{
  par(x, y, w, h, 7, C_PANEL); zoneCard(x, y, w, h);
  const int fw = (int)(clampf(f, 0, 1) * w + 0.5f);
  if (fw > 8) { fb.setClipRect(x, y, fw, h); par(x, y, w, h, 7, col); fb.clearClipRect(); }
  txtM(lbl, x + 16, y + h / 2, F16, fw > 70 ? C_INK : C_LABEL);
  txtM(val, x + w - 16, y + h / 2, F20, ok ? C_WHITE : C_DIM, AL_R);
}
static void mainReady(uint32_t now)
{
  HV h; hvGet(h);
  readyRamp(10, 6, 340, 54, 26, 0.30f, now);
  par(356, 6, 114, 54, 8, h.shift ? C_RED : C_PANEL); zoneCard(356, 6, 114, 54);
  txtFit(h.rpm, 456, 6 + 27 + F32 / 2, 88, F32, h.shift ? C_WHITE : rpmNumCol(h), AL_R);
  readyGear(10, 68, 124, 150, h);
  par(128, 68, 210, 150, 14, C_PANEL); zoneCard(128, 68, 210, 150);
  txtFit(h.spd, 318, 176, 166, F88, h.spdOk ? C_WHITE : C_DIM, AL_R);
  txt("KM/H", 312, 192, F13, C_LABEL, AL_R);
  statusLine(146, 192, 250, now);
  miniCard(332, 68, 138, 73, "COOLANT", h.clt, "C", ectCol(), F40);
  miniCard(332, 145, 138, 73, "BATTERY", h.bat, "V", batCol(), F40);
  if (alertShowing(now)) { alertBanner(226, 86); return; }
  lapRow(10, 226, 222, 46, h);
  deltaCard(240, 226, 230, 46, h.L, F32, false);
  readyPedal(10, 280, 227, 32, "BRAKE", smBrkF, C_RED, h.brk, h.brkOk);
  readyPedal(243, 280, 227, 32, "THROTTLE", smTpsF, C_GREEN, h.thr, h.thrOk);
}
static void trackReady(uint32_t now)
{
  HV h; hvGet(h);
  readyRamp(10, 6, 460, 56, 34, 0.35f, now);
  readyGear(10, 70, 140, 166, h);
  const uint16_t tint = deltaTint(h, 70);
  par(144, 70, 326, 166, 16, tint); zoneCard(144, 70, 326, 166);
  txt("DELTA", 172, 82, F13, C_LABEL);
  if (h.L.bestMs) { char t[24]; snprintf(t, sizeof t, "BEST %s", h.best); txt(t, 448, 82, F13, C_LABEL, AL_R); }
  txtFit(h.delta, 306, 200, 270, F116, h.deltaC, AL_C);
  if (h.L.hasDelta) {                                 // 5 chevrons: how big the gap is, pointing the way it goes
    const int s = dSign(h), n = (int)clampf(fabsf(h.L.deltaMs) / 400.0f + 1, 1, 5);
    zoneGfx(200, 210, 200, 18);
    for (int i = 0; i < 5; i++) {
      const uint16_t c = (s != 0 && i < n) ? h.deltaC : C_TRACK; const int x = 300 + (s < 0 ? -i * 16 : i * 16);
      if (s < 0) { quad(x, 210, x + 4, 210, x - 4, 218, x - 8, 218, c); quad(x - 8.5f, 217.4f, x - 3.5f, 217.4f, x + 4, 226, x, 226, c); }
      else { quad(x - 4, 210, x, 210, x + 8, 218, x + 4, 218, c); quad(x + 3.5f, 217.4f, x + 8.5f, 217.4f, x, 226, x - 4, 226, c); }
    }
  }
  if (alertShowing(now)) { alertBanner(244, 68); return; }
  miniCard(10, 244, 150, 68, "LAP", h.lap, "", h.L.timing ? C_WHITE : C_DIM, F40);
  miniCard(165, 244, 150, 68, "LAST", h.last, "", h.lastC, F40);
  miniCard(320, 244, 150, 68, "SPEED", h.spd, "KM/H", h.spdOk ? C_WHITE : C_DIM, F40);
}

// =====================================================================================
// 3  ARC - bike tacho around the gear: RING / SWEEP / OFFSET dial, TRACK arch
// =====================================================================================
static uint16_t gradCol(float r)        // smooth white -> green -> amber -> red over the LED zone (no blue)
{
  const float lo = cfg.ledStart, hi = cfg.shift, mid = lo + (hi - lo) * 0.6f;
  if (r < lo - 300) return C_SILVER;
  if (r < lo + 300) return mix565(C_SILVER, C_GREEN, (uint8_t)clampf((r - (lo - 300)) / 600 * 255, 0, 255));
  if (r < mid - 300) return C_GREEN;
  if (r < mid + 300) return mix565(C_GREEN, C_AMBER, (uint8_t)clampf((r - (mid - 300)) / 600 * 255, 0, 255));
  if (r < hi - 400) return C_AMBER;
  if (r < hi) return mix565(C_AMBER, C_RED, (uint8_t)clampf((r - (hi - 400)) / 400 * 255, 0, 255));
  return C_RED;
}
static inline float rpmAng(float r, float a0, float a1) { return a0 + (a1 - a0) * clampf(r / RPM_MAX, 0, 1); }
static void dialTicks(float cx, float cy, float rIn, float rOut, float labR, float a0, float a1, bool labels, int labCap)
{
  for (int k = 0; k <= (int)(RPM_MAX / 500); k++) {
    const float r = k * 500.0f, a = rpmAng(r, a0, a1); const bool maj = (k & 1) == 0, red = r >= cfg.shift - 1;
    const float ri = maj ? rIn : (rIn + rOut) * 0.5f;
    const uint16_t c = red ? C_RED : (maj ? C_WHITE : C_TRACK);
    aaLineF(polX(cx, ri, a), polY(cy, ri, a), polX(cx, rOut, a), polY(cy, rOut, a), maj ? 2.0f : 1.2f, c);
    if (labels && maj) {
      char b[4]; snprintf(b, sizeof b, "%d", k / 2);
      txtM(b, lroundf(polX(cx, labR, a)), lroundf(polY(cy, labR, a)), labCap, red ? C_RED : C_LABEL, AL_C);
    }
  }
}
static void shiftMark(float cx, float cy, float r, float a0, float a1)
{
  const float a = rpmAng(cfg.shift, a0, a1);
  const float px[3] = {polX(cx, r, a), polX(cx, r + 10, a - 2.4f), polX(cx, r + 10, a + 2.4f)};
  const float py[3] = {polY(cy, r, a), polY(cy, r + 10, a - 2.4f), polY(cy, r + 10, a + 2.4f)};
  aaPoly(px, py, 3, C_WHITE);
}
static void redRim(float cx, float cy, float r0, float r1, float a0, float a1)
{
  const bool on = gDispRpmOk && gDispRpm >= cfg.shift - 500;
  arcQuad(cx, cy, r0, r1, rpmAng(cfg.shift - 500, a0, a1), a1, on ? C_RED : mix565(C_BG, C_RED, 110));
}
static void dialRing(float cx, float cy, float R, int n, float thick, float a0, float a1, bool labels, uint32_t now)
{
  zoneCard((int)(cx - R - 12), (int)(cy - R - 12), (int)(2 * R + 24), (int)(2 * R + 24));   // dial face: its labels live inside
  redRim(cx, cy, R + 4, R + 8, a0, a1);
  const float step = (a1 - a0) / n;
  for (int i = 0; i < n; i++) {
    const float t = powf((float)i / (n - 1), 1.6f), r0 = R - thick * (0.6f + 0.4f * t);
    const bool lit = segLit(i, n);
    uint16_t c = segCol(i, n, now);
    if (lit && !(gDispRpm >= cfg.shift) && c == C_SILVER) c = gradCol((i + 0.5f) * RPM_MAX / n);
    arcQuad(cx, cy, r0, R, a0 + i * step + 0.7f, a0 + (i + 1) * step - 0.7f, c);
  }
  if (gDispRpmOk && rpmPeak > gDispRpm + 150 && gDispRpm < cfg.shift) {   // peak hold (last ~1 s)
    const float a = rpmAng(rpmPeak, a0, a1); arcQuad(cx, cy, R - thick, R + 2, a - 0.9f, a + 0.9f, C_WHITE);
  }
  dialTicks(cx, cy, R - thick - 12, R - thick - 4, R - thick - 22, a0, a1, labels, F11);
  shiftMark(cx, cy, R + 9, a0, a1);
}
static void dialSweep(float cx, float cy, float R, float thick, float a0, float a1, uint32_t now)
{
  zoneCard((int)(cx - R - 20), (int)(cy - R - 20), (int)(2 * R + 40), (int)(2 * R + 40));   // dial face: its labels live inside
  arcQuad(cx, cy, R - thick, R, a0, a1, C_TRACK);
  const bool sh = gDispRpmOk && gDispRpm >= cfg.shift;
  const float ae = gDispRpmOk ? rpmAng(gDispRpm, a0, a1) : a0;
  for (float a = a0; a < ae - 0.01f; a += 3.0f) {     // gradient slices: AA radii, hard (exactly tiling) cuts
    const float b = fminf(ae, a + 3.0f), r = (a - a0) / (a1 - a0) * RPM_MAX;
    aaArc(cx, cy, R - thick, R, a, b, sh ? segCol((int)(r / RPM_MAX * 40), 40, now) : gradCol(r), b >= ae);
  }
  if (gDispRpmOk) arcQuad(cx, cy, R - thick - 6, R + 6, ae - 1.0f, ae + 1.0f, C_WHITE);        // bright tip
  if (gDispRpmOk && rpmPeak > gDispRpm + 150 && !sh) { const float ap = rpmAng(rpmPeak, a0, a1); arcQuad(cx, cy, R - thick, R, ap - 0.7f, ap + 0.7f, C_SILVER); }
  for (int k = 0; k <= (int)(RPM_MAX / 250); k++) {                  // outer 250 rpm tick ring
    const float r = k * 250.0f, a = rpmAng(r, a0, a1); const bool maj = k % 4 == 0;
    const uint16_t c = r >= cfg.shift - 1 ? C_RED : (maj ? C_WHITE : C_TRACK);
    aaLineF(polX(cx, R + 4, a), polY(cy, R + 4, a), polX(cx, R + (maj ? 14 : 8), a), polY(cy, R + (maj ? 14 : 8), a), maj ? 2.0f : 1.2f, c);
  }
  for (int k = 0; k <= (int)(RPM_MAX / 1000); k++) {
    char b[4]; snprintf(b, sizeof b, "%d", k); const float a = rpmAng(k * 1000.0f, a0, a1);
    txtM(b, lroundf(polX(cx, R - thick - 13, a)), lroundf(polY(cy, R - thick - 13, a)), F11, k * 1000 >= cfg.shift ? C_RED : C_LABEL, AL_C);
  }
  redRim(cx, cy, R + 15, R + 18, a0, a1);
}
static void dialCentre(int cx, int cy, int rd, const HV &h)
{
  aaArc(cx, cy, 0, rd, 0, 360, C_PANEL);
  const float prog = gDispRpmOk ? clampf((gDispRpm - cfg.ledStart) / (float)(cfg.shift - cfg.ledStart), 0, 1) : 0;
  arcQuad(cx, cy, rd - 4, rd, -90, 270, C_TRACK);
  if (prog > 0) arcQuad(cx, cy, rd - 4, rd, -90, -90 + 360 * prog, h.shift ? C_RED : gradCol(cfg.ledStart + prog * (cfg.shift - cfg.ledStart)));
  zoneCard(cx - rd + 10, cy - rd + 10, 2 * rd - 20, 2 * rd - 20);
  if (h.gearOk) txt(h.gear, cx, cy - F88 / 2 + 8, F88, h.gearCol, AL_C); else txt(h.gear, cx, cy - 8, F32, C_DIM, AL_C);
  txt(h.rpm, cx, cy - rd + 16, F16, h.rpmOk ? (h.shift ? C_RED : C_LABEL) : C_DIM, AL_C);
}
static void arcCorners(const HV &h, uint32_t now, bool bottom)
{
  zoneCard(9, 8, 100, 58); txt(h.L.timing ? "LAP" : "LAP", 22, 14, F13, C_LABEL);
  if (h.L.timing) { char b[8]; snprintf(b, sizeof b, "%u", h.L.lapNo); txt(b, 22 + txtW("LAP ", F13), 14, F13, C_LABEL); }
  txtFit(h.lap, 22, 62, 96, F32, h.L.timing ? C_WHITE : C_DIM, AL_L);
  zoneCard(360, 8, 112, 62); txt("DELTA", 458, 14, F13, C_LABEL, AL_R);
  txtFit(h.delta, 458, 62, 96, F32, h.deltaC, AL_R);
  if (h.L.hasDelta) { zoneGfx(368, 66, 92, 3); fb.fillRect(368, 66, 90, 3, h.deltaC); }
  zoneCard(9, 124, 80, 46); txt("LAST", 22, 128, F11, C_LABEL); txtFit(h.last, 22, 164, 66, F20, h.lastC, AL_L);
  zoneCard(392, 124, 80, 46); txt("BEST", 458, 128, F11, C_LABEL, AL_R); txtFit(h.best, 458, 164, 66, F20, h.L.bestMs ? C_PURPLE : C_DIM, AL_R);
  if (!bottom) return;
  zoneCard(9, 240, 100, 72); txt("COOLANT", 22, 248, F11, C_LABEL); txtFit(h.clt, 22, 296, 80, F32, ectCol(), AL_L);
  zoneCard(372, 240, 100, 72); txt("BATTERY", 458, 248, F11, C_LABEL, AL_R); txtFit(h.bat, 458, 296, 80, F32, batCol(), AL_R);
  zoneCard(180, 262, 120, 52);
  txtFit(h.spd, 240, 304, 110, F40, h.spdOk ? C_WHITE : C_DIM, AL_C);
  (void)now;
}
static void edgeCols(float brk, float thr)          // brake = left (lever), throttle = right (grip)
{
  for (int s = 0; s < 2; s++) {
    const int x = s ? 464 : 9; const float f = clampf(s ? thr : brk, 0, 1); const uint16_t c = s ? C_GREEN : C_RED;
    zoneGfx(x, 70, 8, 160);
    aaRRect(x, 70, 8, 160, 3, C_PANEL2);
    const int fh = (int)(f * 160 + 0.5f);
    if (fh > 1) aaRRect(x, 70 + 160 - fh, 8, fh, 3, c);
  }
}
static void mainArc(uint32_t now)
{
  HV h; hvGet(h);
  const bool al = alertShowing(now);
  if (gDial == DIAL_OFFSET) {
    const int cx = 168, cy = 160;
    dialRing(cx, cy, 148, 60, 26, 135, 405, true, now);
    dialCentre(cx, cy, 82, h);
    deltaCard(336, 8, 136, 74, h.L, F40, true);
    miniCard(336, 88, 136, 60, h.L.timing ? "LAP" : "LAP", h.lap, "", h.L.timing ? C_WHITE : C_DIM, F32);
    miniCard(336, 154, 136, 52, "COOLANT", h.clt, "C", ectCol(), F25);
    if (al) { alertBanner(240, 72); return; }
    miniCard(336, 212, 136, 52, "BATTERY", h.bat, "V", batCol(), F25);
    zoneCard(108, 262, 120, 50); txtFit(h.spd, cx, 306, 110, F40, h.spdOk ? C_WHITE : C_DIM, AL_C);
    levelBar(336, 268, 136, 20, "THR", smTpsF, C_GREEN, h.thr, h.thrOk ? C_WHITE : C_DIM);
    levelBar(336, 292, 136, 20, "BRK", smBrkF, C_RED, h.brkOk ? h.brk : "--", h.brkOk ? C_WHITE : C_DIM);
    return;
  }
  const int cx = 240, cy = 162;
  if (gDial == DIAL_SWEEP) dialSweep(cx, cy, 128, 20, 135, 405, now);
  else dialRing(cx, cy, 142, 66, 26, 135, 405, true, now);
  dialCentre(cx, cy, 80, h);
  arcCorners(h, now, !al);
  edgeCols(smBrkF, smTpsF);
  if (al) alertBanner(244, 68);
}
static void trackArc(uint32_t now)
{
  HV h; hvGet(h);
  const float cx = 240, cy = 262, a0 = 197, a1 = 343, R = 236;
  zoneCard(0, 8, SCR_W, 210);   // dial face: its labels live inside
  redRim(cx, cy, R + 4, R + 8, a0, a1);
  const int n = 50; const float step = (a1 - a0) / n;
  for (int i = 0; i < n; i++) {
    uint16_t c = segCol(i, n, now);
    if (segLit(i, n) && gDispRpm < cfg.shift && c == C_SILVER) c = gradCol((i + 0.5f) * RPM_MAX / n);
    arcQuad(cx, cy, R - 34 * (0.6f + 0.4f * powf((float)i / (n - 1), 1.6f)), R, a0 + i * step + 0.5f, a0 + (i + 1) * step - 0.5f, c);
  }
  dialTicks(cx, cy, R - 46, R - 38, 0, a0, a1, false, F11);
  for (int k = 0; k <= (int)(RPM_MAX / 1000); k++) {
    char b[4]; snprintf(b, sizeof b, "%d", k); const float a = rpmAng(k * 1000.0f, a0, a1);
    txtM(b, lroundf(polX(cx, R - 56, a)), lroundf(polY(cy, R - 56, a)), F11, k * 1000 >= cfg.shift ? C_RED : C_LABEL, AL_C);
  }
  shiftMark(cx, cy, R + 9, a0, a1);
  zoneCard(170, 92, 140, 122);
  if (h.gearOk) txt(h.gear, 240, 96, F116, h.gearCol, AL_C); else txt(h.gear, 240, 140, F32, C_DIM, AL_C);
  zoneCard(9, 8, 90, 80);
  txtFit(h.spd, 18, 40, 80, F25, h.spdOk ? C_WHITE : C_DIM, AL_L); txt("KM/H", 18, 44, F9, C_LABEL);
  txtFit(h.rpm, 18, 78, 80, F20, rpmNumCol(h), AL_L); txt("RPM", 18, 82, F9, C_LABEL);
  zoneCard(382, 8, 90, 50); txt("BEST", 462, 12, F11, C_LABEL, AL_R); txtFit(h.best, 462, 46, 80, F20, h.L.bestMs ? C_PURPLE : C_DIM, AL_R);
  if (alertShowing(now)) { alertBanner(232, 80); return; }
  const uint16_t band = deltaTint(h, 60);
  card(X0, 222, CW_FULL, 90, band);
  if (dSign(h)) fb.fillRect(X0, 222, CW_FULL, 2, h.deltaC);
  txt("DELTA", X0 + 12, 232, F13, C_LABEL);
  txtFit(h.delta, X0 + 12, 302, 250, F68, h.deltaC, AL_L);
  char t[16]; snprintf(t, sizeof t, "LAP %u", h.L.lapNo); txt(h.L.timing ? t : "LAP", X1 - 12, 232, F13, C_LABEL, AL_R);
  txtFit(h.lap, X1 - 12, 278, 170, F32, h.L.timing ? C_WHITE : C_DIM, AL_R);
  txtFit(h.last, X1 - 12, 304, 170, F20, h.lastC, AL_R);
}

// =====================================================================================
// 4  WHEEL - F1 steering-wheel display: LED pills mirror the strip, colour-tabbed tiles, framed gear
// =====================================================================================
static void ledPills(int y, int r, int n, uint32_t now)
{
  zoneGfx(X0 - 2, y - 2, CW_FULL + 4, 2 * r + 6);         // pills + 1 px glow ring
  const uint16_t r16 = (uint16_t)clampf(gDispRpm, 0, 65535); const float gap = (float)CW_FULL / n;
  for (int i = 0; i < n; i++) {
    const uint32_t c = gDispRpmOk ? shift_led(cfg.ledStyle, r16, cfg.ledStart, cfg.shift, (unsigned)i, (unsigned)n, now) : 0;
    uint16_t col;
    if (c) col = c888(c);
    else { const uint32_t z = shift_zone_col(cfg.ledStyle, (unsigned)i, (unsigned)n); col = z ? mix565(C_BG, c888(z), 50) : C_TRACK; }
    const int x = X0 + (int)(gap * i + gap / 2);
    if (c) aaCircle(x, y + r, r + 1, mix565(C_BG, col, 90));
    aaCircle(x, y + r, r - (c ? 0 : 1), col);
  }
}
static void tile(int x, int y, int w, int h, const char *lbl, uint16_t tab, const char *val, uint16_t col, const char *unit = nullptr, int cap = F40)
{
  aaRRect(x, y, w, h, 4, C_PANEL);
#ifdef HOST_PREVIEW
  hostCard(x, y, w, h);
#endif
  aaRRect(x, y, w, 15, 4, tab); fb.fillRect(x, y + 8, w, 7, tab);
  txt(lbl, x + 7, y + 3, F9, C_INK);
  const int yb = y + h - 8; int uw = 0;
  if (unit && unit[0]) { uw = txtW(unit, F11) + 4; txt(unit, x + w - 8, yb - F11, F11, C_LABEL, AL_R); }
  int c = cap; while (c > F13 && capOf(c) > h - 15 - 14) c = capOf(c) - 1;
  txtFit(val, x + w - 8 - uw, yb, w - 16 - uw, c, col, AL_R);
}
static constexpr uint16_t TAB_CLT = RGB(0, 229, 192), TAB_BAT = RGB(255, 196, 0);
static void mainWheel(uint32_t now)
{
  HV h; hvGet(h);
  ledPills(4, 7, 15, now);
  char b[16];
  tile(8 + 5, 26, 136, 72, "DELTA", h.L.hasDelta ? deltaSolid(h) == C_PANEL2 ? C_WHITE : deltaSolid(h) : C_TRACK, h.delta, h.deltaC);
  snprintf(b, sizeof b, "LAP %u", h.L.lapNo);
  tile(13, 104, 136, 64, h.L.timing ? b : "LAP", C_WHITE, h.lap, h.L.timing ? C_WHITE : C_DIM, nullptr, F32);
  tile(13, 174, 136, 64, "LAST", C_PURPLE, h.last, h.lastC, nullptr, F32);
  const int gx = 156, gy = 26, gw = 168, gh = 212;
  aaRRect(gx, gy, gw, gh, 6, h.shift ? C_RED : C_PANEL);
  aaRRectLine(gx, gy, gw, gh, 6, C_WHITE); aaRRectLine(gx + 1, gy + 1, gw - 2, gh - 2, 6, C_WHITE);
  zoneCard(gx, gy, gw, gh);
  if (h.gearOk) txt(h.gear, gx + gw / 2, gy + 30, F116, h.gearCol, AL_C); else txt(h.gear, gx + gw / 2, gy + 80, F32, C_DIM, AL_C);
  txtFit(h.rpm, gx + gw / 2, gy + gh - 12, gw - 20, F25, h.shift ? C_WHITE : (h.rpmOk ? C_LABEL : C_DIM), AL_C);
  tile(332, 26, 136, 72, "SPEED", C_WHITE, h.spd, h.spdOk ? C_WHITE : C_DIM, "KM/H");
  tile(332, 104, 136, 64, "COOLANT", TAB_CLT, h.clt, ectCol(), "C", F32);
  tile(332, 174, 136, 64, "BATTERY", TAB_BAT, h.bat, batCol(), "V", F32);
  if (alertShowing(now)) { alertBanner(246, 66); return; }
  for (int r = 0; r < 2; r++) {
    const int y = r ? 280 : 246; const float f = r ? smBrkF : smTpsF; const uint16_t c = r ? C_RED : C_GREEN;
    aaRRect(X0, y, CW_FULL, 30, 4, C_PANEL);
#ifdef HOST_PREVIEW
    hostCard(X0, y, CW_FULL, 30);
#endif
    aaRRect(X0, y, 46, 30, 4, c);
    txtM(r ? "BRK" : "THR", X0 + 23, y + 15, F16, C_INK, AL_C);
    hbar(X0 + 52, y + 5, 316, 20, f, c);
    txtM(r ? h.brk : h.thr, X1 - 8, y + 15, F20, (r ? h.brkOk : h.thrOk) ? C_WHITE : C_DIM, AL_R);
  }
}
static void trackWheel(uint32_t now)
{
  HV h; hvGet(h);
  ledPills(4, 8, 15, now);
  const uint16_t fill = h.L.hasDelta ? deltaSolid(h) : C_PANEL;
  const uint16_t fg = (fill == C_PANEL || fill == C_PANEL2) ? (h.L.hasDelta ? C_WHITE : C_DIM) : C_INK;
  card(X0, 26, CW_FULL, 152, fill);
  txt("DELTA", X0 + 12, 36, F13, fg == C_INK ? C_INK : C_LABEL);
  if (h.L.bestMs) { char t[24]; snprintf(t, sizeof t, "BEST %s", h.best); txt(t, X1 - 12, 36, F13, fg == C_INK ? C_INK : C_LABEL, AL_R); }
  txtFit(h.delta, 240, 168, CW_FULL - 40, F116, fg, AL_C);
  if (alertShowing(now)) { alertBanner(186, 126); return; }
  aaRRect(X0, 186, 118, 126, 6, h.shift ? C_RED : C_PANEL);
  aaRRectLine(X0, 186, 118, 126, 6, C_WHITE); aaRRectLine(X0 + 1, 187, 116, 124, 6, C_WHITE);
  zoneCard(X0, 186, 118, 126);
  if (h.gearOk) txt(h.gear, X0 + 59, 191, F116, h.gearCol, AL_C); else txt(h.gear, X0 + 59, 236, F32, C_DIM, AL_C);
  char b[16]; snprintf(b, sizeof b, "LAP %u", h.L.lapNo);
  tile(139, 186, 162, 60, h.L.timing ? b : "LAP", C_WHITE, h.lap, h.L.timing ? C_WHITE : C_DIM, nullptr, F32);
  tile(309, 186, 163, 60, "LAST", C_PURPLE, h.last, h.lastC, nullptr, F32);
  tile(139, 252, 162, 60, "SPEED", C_WHITE, h.spd, h.spdOk ? C_WHITE : C_DIM, "KM/H", F32);
  tile(309, 252, 163, 60, "RPM", h.shift ? C_RED : C_WHITE, h.rpm, rpmNumCol(h), nullptr, F32);
}

// =====================================================================================
// 5  STEALTH - no boxes: hairlines, giant numerals, centre-split brake/throttle bar, red frame at shift
// =====================================================================================
static void rpmLine(int x, int y, int w, int hh, uint32_t now)
{
  zoneGfx(x, y - 3, w + 1, hh + 6 + 5);                 // bar + shift marker + tick stubs
  zoneCard(x - 10, y + hh + 8, w + 20, 12);             // tick numbers
  fb.fillRect(x, y, w, hh, C_PANEL2);
  for (int k = 1; k < (int)(RPM_MAX / 1000); k++)       // faint 1000 rpm grid inside the empty part of the bar
    fb.drawFastVLine(x + (int)(w * k * 1000 / RPM_MAX), y + 2, hh - 4, C_TRACK);
  if (gDispRpmOk) {
    const float f = clampf(gDispRpm / RPM_MAX, 0, 1);
    const uint16_t c = gDispRpm >= cfg.shift ? segCol(0, 1, now) : (gDispRpm >= cfg.ledStart ? gradCol(gDispRpm) : C_WHITE);
    hFillF(x, y, w * f, hh, c == C_TRACK ? C_RED : c);   // sub-pixel end: glides instead of stepping 1 px
  }
  for (int k = 1; k <= (int)(RPM_MAX / 1000); k++) {
    const int tx = x + (int)(w * k * 1000 / RPM_MAX); const bool red = k * 1000 >= cfg.shift;
    fb.drawFastVLine(tx, y + hh, 5, red ? C_RED : C_DIM);
    char b[4]; snprintf(b, sizeof b, "%d", k); txt(b, tx, y + hh + 8, F11, red ? C_RED : C_LABEL, AL_C);
  }
  const int sx = x + (int)(w * cfg.shift / RPM_MAX); fb.fillRect(sx, y - 3, 2, hh + 6, C_RED);
}
static void shiftFrame(const HV &h)
{
  if (!h.shift) return;
  zoneGfx(0, 0, SCR_W, 4); zoneGfx(0, SCR_H - 4, SCR_W, 4); zoneGfx(SCR_W - 4, 0, 4, SCR_H);
  fb.fillRect(0, 0, SCR_W, 4, C_RED); fb.fillRect(0, SCR_H - 4, SCR_W, 4, C_RED); fb.fillRect(SCR_W - 4, 0, 4, SCR_H, C_RED);
}
static void mainStealth(uint32_t now)
{
  HV h; hvGet(h);
  rpmLine(16, 10, 356, 28, now);                        // v8.1: 28 px bar (was 10) - readable in peripheral vision
  zoneCard(386, 6, 86, 44); txtFit(h.rpm, 468, 40, 80, F40, rpmNumCol(h), AL_R);
  zoneCard(14, 74, 132, 140);
  if (h.gearOk) txt(h.gear, 24, 92, F116, h.gearCol); else txt(h.gear, 40, 140, F32, C_DIM);
  zoneGfx(150, 70, 1, 144); fb.drawFastVLine(150, 70, 144, C_LINE);
  zoneCard(160, 74, 312, 140);
  txtFit(h.spd, 464, 196, 290, F116, h.spdOk ? C_WHITE : C_DIM, AL_R);
  txt("KM/H", 464, 202, F9, C_LABEL, AL_R);
  statusLine(168, 200, 330, now);
  if (alertShowing(now)) { alertBanner(224, 88); shiftFrame(h); return; }
  zoneGfx(16, 222, 448, 1); fb.drawFastHLine(16, 222, 448, C_LINE);
  char b[16]; snprintf(b, sizeof b, "LAP %u", h.L.lapNo);
  struct { int x, w; const char *l, *v; uint16_t c; } col[4] = {
    {16, 130, h.L.timing ? b : "LAP", h.lap, (uint16_t)(h.L.timing ? C_WHITE : C_DIM)}, {160, 108, "DELTA", h.delta, h.deltaC},
    {284, 76, "COOLANT", h.clt, ectCol()}, {372, 92, "BATTERY", h.bat, batCol()}};
  for (int i = 0; i < 4; i++) {
    zoneCard(col[i].x, 226, col[i].w, 56);
    txt(col[i].l, col[i].x, 228, F9, C_LABEL);
    txtFit(col[i].v, col[i].x, 281, col[i].w - 8, F40, col[i].c, AL_L);
  }
  for (int x : {152, 276, 364}) { zoneGfx(x, 230, 1, 50); fb.drawFastVLine(x, 230, 50, C_LINE); }
  const int cy = 292, mid = 240;
  zoneGfx(16, cy - 4, 448, 14);
  fb.fillRect(16, cy, 448, 6, C_PANEL2);
  const int bw = (int)(224 * clampf(smBrkF, 0, 1)), tw = (int)(224 * clampf(smTpsF, 0, 1));
  if (bw) fb.fillRect(mid - bw, cy, bw, 6, C_RED);
  if (tw) fb.fillRect(mid, cy, tw, 6, C_GREEN);
  fb.fillRect(mid - 1, cy - 4, 2, 14, C_WHITE);
  zoneCard(16, 302, 448, 12);
  char t[24]; snprintf(t, sizeof t, "BRAKE %s", h.brk); txt(t, 16, 304, F9, C_LABEL);
  snprintf(t, sizeof t, "THROTTLE %s", h.thr); txt(t, 464, 304, F9, C_LABEL, AL_R);
  shiftFrame(h);
}
static void trackStealth(uint32_t now)
{
  HV h; hvGet(h);
  rpmLine(16, 10, 448, 30, now);                        // v8.1: 30 px bar (was 12)
  zoneCard(14, 78, 132, 150);
  if (h.gearOk) txt(h.gear, 24, 100, F116, h.gearCol); else txt(h.gear, 40, 150, F32, C_DIM);
  zoneGfx(150, 70, 1, 156); fb.drawFastVLine(150, 70, 156, C_LINE);
  zoneCard(160, 60, 312, 150);
  txt("DELTA", 170, 64, F11, C_LABEL);
  if (h.L.bestMs) { char t[24]; snprintf(t, sizeof t, "BEST %s", h.best); txt(t, 464, 64, F11, C_LABEL, AL_R); }
  txtFit(h.delta, 464, 196, 290, F116, h.deltaC, AL_R);
  deltaStrip(170, 214, 294, 3, h);
  if (alertShowing(now)) { alertBanner(240, 72); shiftFrame(h); return; }
  zoneGfx(16, 236, 448, 1); fb.drawFastHLine(16, 236, 448, C_LINE);
  struct { int x; const char *l, *v; uint16_t c; } col[3] = {{16, "LAP", h.lap, (uint16_t)(h.L.timing ? C_WHITE : C_DIM)},
    {176, "LAST", h.last, h.lastC}, {336, "KM/H", h.spd, (uint16_t)(h.spdOk ? C_WHITE : C_DIM)}};
  for (int i = 0; i < 3; i++) {
    zoneCard(col[i].x, 240, 140, 72);
    txt(col[i].l, col[i].x, 246, F9, C_LABEL);
    txtFit(col[i].v, col[i].x, 304, 134, F40, col[i].c, AL_L);
  }
  for (int x : {166, 326}) { zoneGfx(x, 244, 1, 60); fb.drawFastVLine(x, 244, 60, C_LINE); }
  shiftFrame(h);
}

// =====================================================================================
// 6  NEON - night mode: glowing segments + outlines, hex gear, floor grid (all drawn, no bitmaps)
// =====================================================================================
static void glowTxt(const char *s, int x, int y, int cap, uint16_t col, Align al)
{
  const uint16_t halo = mix565(C_BG, col, 80);
#ifdef HOST_PREVIEW
  gHostMute = true;                          // halo copies sit 1 px off the real text by design
#endif
  txt(s, x - 1, y, cap, halo, al); txt(s, x + 1, y, cap, halo, al); txt(s, x, y - 1, cap, halo, al); txt(s, x, y + 1, cap, halo, al);
#ifdef HOST_PREVIEW
  gHostMute = false;
#endif
  txt(s, x, y, cap, mix565(col, 0xFFFF, 70), al);
}
static void neonSegs(int x, int y, int w, int h, int n, uint32_t now)
{
  zoneGfx(x - 2, y - 2, w + 4, h + 4);
  const int gap = 3; const float sw = (w - gap * (n - 1)) / (float)n;
  for (int i = 0; i < n; i++) {
    const int sx = x + (int)(i * (sw + gap)); const uint16_t c = segCol(i, n, now);
    if (c != C_TRACK && segLit(i, n)) aaRRect(sx - 2, y - 2, (int)sw + 4, h + 4, 3, mix565(C_BG, c, 70));
    aaRRect(sx, y, (int)sw, h, 2, c);
  }
}
static void hexGear(int cx, int cy, int r, const HV &h)
{
  auto hex = [&](float rr, uint16_t c) {               // one convex AA polygon per layer: no seams, clean edges
    float px[6], py[6];
    for (int i = 0; i < 6; i++) { px[i] = cx + 0.5f + rr * 0.92f * cosf((60 * i + 30) * (float)DEG_TO_RAD); py[i] = cy + 0.5f + rr * sinf((60 * i + 30) * (float)DEG_TO_RAD); }
    aaPoly(px, py, 6, c);
  };
  hex(r + 3.0f, mix565(C_BG, TH.accent, 70));          // outer glow
  hex(r + 1.5f, TH.accent);
  hex(r + 0.5f, mix565(TH.accent, 0xFFFF, 70));        // bright core line
  hex(r - 0.5f, TH.accent);
  hex(r - 2.0f, C_PANEL);
  zoneCard(cx - r, cy - r, 2 * r, 2 * r);                // hex outline is decoration around the gear text
  if (h.gearOk) glowTxt(h.gear, cx, cy - F88 / 2, F88, h.gearCol, AL_C); else txt(h.gear, cx, cy - 16, F32, C_DIM, AL_C);
}
static void neonPedal(int y, float f, uint16_t c, const char *lbl, const char *val, bool ok)
{
  zoneCard(X0, y, CW_FULL, 18);
  aaRRect(X0, y, CW_FULL, 18, 9, C_PANEL2);
  const int fw = (int)(clampf(f, 0, 1) * CW_FULL + 0.5f);
  if (fw > 18) { aaRRect(X0, y, fw, 18, 9, mix565(C_BG, c, 150)); aaRRect(X0 + 1, y + 2, fw - 2, 14, 7, c); }
  txtM(lbl, X0 + 12, y + 9, F11, fw > 80 ? C_INK : C_LABEL);
  txtM(val, X1 - 10, y + 9, F11, ok ? C_WHITE : C_DIM, AL_R);
}
static void mainNeon(uint32_t now)
{
  HV h; hvGet(h);
  neonSegs(X0, 10, 340, 34, 30, now);
  zoneCard(360, 8, 112, 40);
  { const int c = txtW(h.rpm, F32) <= 104 ? F32 : F25; glowTxt(h.rpm, 466, 14 + (capOf(F32) - capOf(c)) / 2, c, h.shift ? C_RED : (h.rpmOk ? TH.accent : C_DIM), AL_R); }
  hexGear(78, 128, 70, h);
  zoneCard(158, 64, 182, 130);
  txtFit(h.spd, 334, 164, 170, F88, h.spdOk ? C_WHITE : C_DIM, AL_R);
  txt("KM/H", 334, 172, F11, C_LABEL, AL_R);
  statusLine(166, 172, 270, now);
  miniCard(346, 56, 126, 64, "COOLANT", h.clt, "C", ectCol(), F32);
  miniCard(346, 128, 126, 64, "BATTERY", h.bat, "V", batCol(), F32);
  if (alertShowing(now)) { alertBanner(208, 104); return; }
  lapRow(X0, 208, 214, 52, h);
  deltaCard(X0 + 222, 208, CW_FULL - 222, 52, h.L, F32, false);
  neonPedal(270, smTpsF, C_GREEN, "THROTTLE", h.thr, h.thrOk);
  neonPedal(294, smBrkF, C_RED, "BRAKE", h.brk, h.brkOk);
}
static void neonFloor(int y0)
{
  zoneCard(0, y0, SCR_W, SCR_H - y0);                   // dim floor grid sits behind the cards
  const uint16_t c = mix565(C_BG, TH.accent, 45);
  for (int i = -12; i <= 12; i++) fb.drawLine(240 + i * 14, y0, 240 + i * 70, SCR_H + 20, c);   // dim decoration: plain lines (AA cost, no visible gain)
  for (float y = y0, k = 4; y < SCR_H; y += k, k *= 1.45f) fb.drawFastHLine(0, (int)y, SCR_W, c);
}
static void trackNeon(uint32_t now)
{
  HV h; hvGet(h);
  neonFloor(214);
  neonSegs(X0, 10, CW_FULL, 40, 40, now);
  hexGear(84, 142, 76, h);
  zoneCard(170, 60, 302, 150);
  txt("DELTA", 176, 68, F11, C_LABEL);
  if (h.L.bestMs) { char t[24]; snprintf(t, sizeof t, "BEST %s", h.best); txt(t, 466, 68, F11, C_LABEL, AL_R); }
  { const int c = txtW(h.delta, F88) > 286 ? F68 : F88; glowTxt(h.delta, 466, 192 - capOf(c), c, h.deltaC, AL_R); }
  if (alertShowing(now)) { alertBanner(238, 74); return; }
  miniCard(X0, 238, 147, 74, "LAP", h.lap, "", h.L.timing ? C_WHITE : C_DIM, F40);
  miniCard(X0 + 155, 238, 147, 74, "LAST", h.last, "", h.lastC, F40);
  miniCard(X0 + 310, 238, CW_FULL - 310, 74, "SPEED", h.spd, "KM/H", h.spdOk ? C_WHITE : C_DIM, F40);
}

// =====================================================================================
// 7  DAYLIGHT - light screen for direct sun: black gear slab, solid delta block, Teko numerals
// =====================================================================================
static void dayLadder(int x, int y, int w, int h, int n, uint32_t now)
{
  zoneGfx(x, y, w, h);
  const int gap = 3; const float sw = (w - gap * (n - 1)) / (float)n;
  for (int i = 0; i < n; i++) aaRRect(x + (int)(i * (sw + gap)), y, (int)sw, h, 2, segCol(i, n, now));
}
static void daySlab(int x, int y, int w, int h, const HV &hv)
{
  aaRRect(x, y, w, h, 6, !hv.gearOk ? C_PANEL2 : (V.gear <= 0 ? C_GREEN : C_WHITE));   // C_WHITE = ink here
  zoneCard(x, y, w, h);
  if (hv.gearOk) txt(hv.gear, x + w / 2, y + (h - F116) / 2, F116, 0xFFFF, AL_C); else txt(hv.gear, x + w / 2, y + h / 2 - 16, F32, C_DIM, AL_C);
}
static void dayDelta(int x, int y, int w, int h, const HV &hv, int cap, bool big)
{
  const uint16_t f = hv.L.hasDelta ? deltaSolid(hv) : C_PANEL;
  const bool solid = f == C_GREEN || f == C_RED;
  card(x, y, w, h, solid ? f : C_PANEL);
  const uint16_t fg = solid ? 0xFFFF : (hv.L.hasDelta ? C_WHITE : C_DIM), lc = solid ? 0xFFFF : C_LABEL;
  if (big) {
    txt("DELTA", x + 12, y + 10, F13, lc);
    if (hv.L.bestMs) { char t[24]; snprintf(t, sizeof t, "BEST %s", hv.best); txt(t, x + w - 12, y + 10, F13, lc, AL_R); }
    txtFit(hv.delta, x + w / 2, y + h - 16, w - 30, cap, fg, AL_C);
  } else {
    txtM("DELTA", x + 12, y + h / 2, F13, lc);
    txtFit(hv.delta, x + w - 12, y + (h + cap) / 2, w - 90, cap, fg, AL_R);
  }
}
static void mainDay(uint32_t now)
{
  HV h; hvGet(h);
  card(X0, 8, CW_FULL, 48);
  dayLadder(X0 + 6, 14, 334, 36, 32, now);
  aaRRect(364, 12, 104, 40, 4, h.shift ? C_RED : C_WHITE); zoneCard(364, 12, 104, 40);
  txtFit(h.rpm, 416, 46, 94, F32, h.rpmOk ? 0xFFFF : C_DIM, AL_C);
  daySlab(X0, 64, 114, 148, h);
  card(135, 64, 194, 148);
  txtFit(h.spd, 317, 182, 174, F116, h.spdOk ? C_WHITE : C_DIM, AL_R);
  txt("KM/H", 317, 190, F13, C_LABEL, AL_R);
  statusLine(147, 190, 250, now);
  miniCard(337, 64, 135, 70, "COOLANT", h.clt, "C", ectCol(), F52);
  miniCard(337, 142, 135, 70, "BATTERY", h.bat, "V", batCol(), F52);
  if (alertShowing(now)) { alertBanner(220, 92); return; }
  card(X0, 220, 214, 48);
  { char b[16]; snprintf(b, sizeof b, "LAP %u", h.L.lapNo); txtM(h.L.timing ? b : "LAP", X0 + 12, 244, F13, C_LABEL); }
  txtFit(h.lap, X0 + 202, 260, 140, F40, h.L.timing ? C_WHITE : C_DIM, AL_R);
  dayDelta(X0 + 222, 220, CW_FULL - 222, 48, h, F40, false);
  card(X0, 276, CW_FULL, 36);
  levelBar(X0 + 4, 280, 222, 28, "BRAKE", smBrkF, C_RED, h.brk, h.brkOk ? C_WHITE : C_DIM);
  levelBar(X0 + 232, 280, 223, 28, "THROTTLE", smTpsF, C_GREEN, h.thr, h.thrOk ? C_WHITE : C_DIM);
}
static void trackDay(uint32_t now)
{
  HV h; hvGet(h);
  card(X0, 8, CW_FULL, 50);
  dayLadder(X0 + 6, 14, CW_FULL - 12, 38, 40, now);
  daySlab(X0, 66, 128, 166, h);
  dayDelta(X0 + 136, 66, CW_FULL - 136, 166, h, F116, true);
  if (alertShowing(now)) { alertBanner(240, 72); return; }
  miniCard(X0, 240, 147, 72, "LAP", h.lap, "", h.L.timing ? C_WHITE : C_DIM, F52);
  miniCard(X0 + 155, 240, 147, 72, "LAST", h.last, "", h.lastC, F52);
  miniCard(X0 + 310, 240, CW_FULL - 310, 72, "SPEED", h.spd, "KM/H", h.spdOk ? C_WHITE : C_DIM, F52);
}

// =====================================================================================
// 8  TELEMETRY - engineer view: 0-12k scale, live pedal traces, delta-vs-distance graph
// =====================================================================================
static void telScale(int x, int y, int w, int hh, int n, uint32_t now)
{
  zoneGfx(x, y, w, hh + 6);
  const float sw = (float)w / n;
  for (int i = 0; i < n; i++) fb.fillRect(x + (int)(i * sw), y, (int)sw - 1 > 1 ? (int)sw - 1 : 1, hh, segCol(i, n, now));
  for (int k = 0; k <= (int)(RPM_MAX / 1000); k++) {
    const int tx = x + (int)(w * k * 1000 / RPM_MAX); fb.drawFastVLine(tx > x + w - 1 ? x + w - 1 : tx, y + hh + 1, 5, C_LINE);
    char b[4]; snprintf(b, sizeof b, "%d", k);
    zoneCard(x - 2, y + hh + 6, w + 4, 12);
    txt(b, k == (int)(RPM_MAX / 1000) ? tx - 1 : tx + 2, y + hh + 7, F9, k * 1000 >= cfg.shift ? C_RED : C_LABEL, k == (int)(RPM_MAX / 1000) ? AL_R : AL_L);
  }
}
static void pedalTrace(int x, int y, int w, int hh)
{
  zoneGfx(x, y, w, hh);
  for (int k = 1; k < 5; k++) fb.drawFastVLine(x + w * k / 5, y, hh, C_PANEL2);
  const int mid = y + hh / 2; fb.drawFastHLine(x, mid, w, C_LINE);
  const uint16_t tf = mix565(C_PANEL, C_GREEN, 90), bf = mix565(C_PANEL, C_RED, 90);
  int pxv = -1, pyt = 0, pyb = 0;
  for (int i = 0; i < PT_N; i++) {
    const int k = (gPtHead + i) % PT_N, px = x + (w - 1) * i / (PT_N - 1);
    const int yt = mid - (hh / 2 - 2) * gPtT[k] / 255, yb = mid + (hh / 2 - 2) * gPtB[k] / 255;
    if (pxv >= 0) {
      for (int xx = pxv + 1; xx <= px; xx++) { fb.drawFastVLine(xx, yt, mid - yt, tf); fb.drawFastVLine(xx, mid + 1, yb - mid, bf); }
      aaLine(pxv, pyt, px, yt, C_GREEN); aaLine(pxv, pyb, px, yb, C_RED);
    }
    pxv = px; pyt = yt; pyb = yb;
  }
}
static void mainTelem(uint32_t now)
{
  HV h; hvGet(h);
  telScale(X0, 8, 358, 26, 88, now);
  card(379, 8, 93, 46); txt("RPM", 464, 12, F9, C_LABEL, AL_R);
  txtFit(h.rpm, 464, 48, 80, F25, h.shift ? C_RED : (h.rpmOk ? TH.accent : C_DIM), AL_R);
  card(X0, 62, 104, 132); txt("GEAR", X0 + 10, 70, F9, C_LABEL);
  if (h.gearOk) txt(h.gear, X0 + 52, 94, F88, h.gearCol, AL_C); else txt(h.gear, X0 + 52, 120, F32, C_DIM, AL_C);
  card(125, 62, 176, 132); txt("SPEED KM/H", 135, 70, F9, C_LABEL);
  txtFit(h.spd, 291, 182, 156, F88, h.spdOk ? C_WHITE : C_DIM, AL_R);
  statusLine(140 + txtW("SPEED KM/H", F9), 67, 296, now);   // beside the label: never under the digits
  card(309, 62, 163, 132); txt("PEDALS 4S", 319, 70, F9, C_LABEL);
  char b[24]; snprintf(b, sizeof b, "%s", h.thr); txt(b, 462, 70, F9, C_GREEN, AL_R);
  pedalTrace(315, 84, 151, 104);
  if (alertShowing(now)) { alertBanner(202, 110); return; }
  snprintf(b, sizeof b, "LAP %02u", h.L.lapNo);
  card(X0, 202, 223, 54); txt(h.L.timing ? b : "LAP", X0 + 10, 210, F11, C_LABEL);
  txtFit(h.lap, X0 + 213, 248, 150, F32, h.L.timing ? C_WHITE : C_DIM, AL_R);
  card(X0 + 231, 202, CW_FULL - 231, 54, deltaTint(h, 50)); txt("DELTA vs BEST", X0 + 241, 210, F11, C_LABEL);
  txtFit(h.delta, X1 - 10, 248, 130, F32, h.deltaC, AL_R);
  card(X0, 264, CW_FULL, 48);
  const char *k[5] = {"CLT", "BAT", "BRK", "GPS", "LOG"}; char v[5][12]; uint16_t c[5];
  snprintf(v[0], 12, "%s%s", h.clt, h.cltOk ? "C" : ""); c[0] = ectCol();
  snprintf(v[1], 12, "%s%s", h.bat, h.batOk ? "V" : ""); c[1] = batCol();
  if (h.brkOk) snprintf(v[2], 12, "%.0fBAR", V.brkF); else strcpy(v[2], "--"); c[2] = h.brkOk ? C_RED : C_DIM;
  if (V.fix) snprintf(v[3], 12, "%dSAT", V.sats); else strcpy(v[3], "NO FIX"); c[3] = V.fix ? C_GREEN : C_AMBER;
  strcpy(v[4], V.sdLog ? "REC" : "OFF"); c[4] = V.sdLog ? C_RED : C_DIM;
  for (int i = 0; i < 5; i++) { const int x = X0 + 10 + i * 90; txt(k[i], x, 270, F11, C_LABEL); txtFit(v[i], x, 306, 82, F20, c[i], AL_L); }
}
static void trackTelem(uint32_t now)
{
  HV h; hvGet(h);
  telScale(X0, 8, CW_FULL, 28, 110, now);
  card(X0, 58, 110, 150); txt("GEAR", X0 + 10, 66, F9, C_LABEL);
  if (h.gearOk) txt(h.gear, X0 + 55, 82, F116, h.gearCol, AL_C); else txt(h.gear, X0 + 55, 130, F32, C_DIM, AL_C);
  card(X0 + 118, 58, CW_FULL - 118, 150); txt("DELTA / LAP", X0 + 128, 66, F9, C_LABEL);
  if (h.L.bestMs) { char t[24]; snprintf(t, sizeof t, "BEST %s", h.best); txt(t, X1 - 10, 66, F9, C_LABEL, AL_R); }
  const int gx = X0 + 126, gy = 80, gw = 196, gh = 120, mid = gy + gh / 2;
  zoneGfx(gx, gy, gw, gh);
  fb.drawFastHLine(gx, mid, gw, C_LINE);
  for (int k = 1; k < 4; k++) fb.drawFastVLine(gx + gw * k / 4, gy, gh, C_PANEL2);
  if (gDgN > 1) {                                    // this lap: delta vs best (+-1 s full scale), lap fraction on x
    int px0 = gx, py0 = mid;
    for (int i = 0; i < gDgN; i++) {
      const int px = gx + (gw - 1) * i / (DG_N - 1), py = mid + (int)(clampf(gDg[i] / 100.0f, -1, 1) * (gh / 2 - 3));   // up = gaining
      const uint16_t c = gDg[i] < -2 ? C_GREEN : (gDg[i] > 2 ? C_RED : C_WHITE);
      if (i) { aaLine(px0, py0, px, py, c); fb.drawFastVLine(px, py < mid ? py : mid, abs(py - mid), mix565(C_PANEL, c, 60)); }
      px0 = px; py0 = py;
    }
    aaCircle(px0, py0, 3, h.deltaC);
  }
  zoneCard(gx + gw + 4, 80, X1 - (gx + gw + 4), 120);
  txtFit(h.delta, X1 - 10, 160, X1 - (gx + gw + 4) - 10, F52, h.deltaC, AL_R);
  if (alertShowing(now)) { alertBanner(216, 96); return; }
  miniCard(X0, 216, 147, 96, "LAP", h.lap, "", h.L.timing ? C_WHITE : C_DIM, F40);
  miniCard(X0 + 155, 216, 147, 96, "LAST", h.last, "", h.lastC, F40);
  miniCard(X0 + 310, 216, CW_FULL - 310, 96, "KM/H", h.spd, "", h.spdOk ? C_WHITE : C_DIM, F52);
}

// =====================================================================================
// 9  GT CLUSTER - twin needle gauges (RPM / speed), gear pod between them; TRACK: delta gauge
// =====================================================================================
static void needle(float cx, float cy, float len, float base, float a, uint16_t c)   // tapered AA needle + short tail
{
  const float px[4] = {polX(cx, len, a), polX(cx, base, a + 90), polX(cx, base * 1.6f, a + 180), polX(cx, base, a - 90)};
  const float py[4] = {polY(cy, len, a), polY(cy, base, a + 90), polY(cy, base * 1.6f, a + 180), polY(cy, base, a - 90)};
  aaPoly(px, py, 4, c);
}
static void gtGauge(int cx, int cy, int R, float val, float vmax, int majors, bool rpm, const char *lbl, uint32_t now)
{
  zoneCard(cx - R, cy - R, 2 * R, 2 * R);   // dial face: its labels live inside
  aaArc(cx, cy, 0, R, 0, 360, C_LINE); aaArc(cx, cy, 0, R - 2, 0, 360, C_PANEL);   // 2 px chrome rim
  const float a0 = 135, a1 = 405;
  if (rpm) arcQuad(cx, cy, R - 12, R - 4, a0 + (a1 - a0) * (cfg.shift / vmax), a1, C_RED);
  for (int i = 0; i <= majors * 2; i++) {
    const float a = a0 + (a1 - a0) * i / (majors * 2); const bool maj = (i & 1) == 0;
    const float v = vmax * i / (majors * 2); const bool red = rpm && v >= cfg.shift - 1;
    aaLineF(polX(cx, R - (maj ? 20 : 12), a), polY(cy, R - (maj ? 20 : 12), a), polX(cx, R - 4, a), polY(cy, R - 4, a), maj ? 2.4f : 1.2f, maj ? C_WHITE : C_LABEL);
    if (maj) {
      char b[6]; snprintf(b, sizeof b, "%d", rpm ? (int)(v / 1000) : (int)v);
      txtM(b, lroundf(polX(cx, R - 32, a)), lroundf(polY(cy, R - 32, a)), F11, red ? C_RED : C_LABEL, AL_C);
    }
  }
  const bool ok = rpm ? gDispRpmOk : speedValid();
  const float av = a0 + (a1 - a0) * clampf(val / vmax, 0, 1);
  const bool sh = rpm && gDispRpmOk && gDispRpm >= cfg.shift;
  if (ok && av > a0 + 0.5f) arcQuad(cx, cy, R - 46, R - 40, a0, av, rpm ? (sh ? segCol(0, 1, now) == C_TRACK ? C_RED : segCol(0, 1, now) : gradCol(val)) : C_WHITE);
  if (ok) {
    const uint16_t nc = sh ? C_RED : TH.accent;
    needle(cx, cy, R - 8, 9, av, nc);
  }
  aaArc(cx, cy, 0, 16, 0, 360, C_LINE); aaArc(cx, cy, 0, 15, 0, 360, C_PANEL2);
  zoneCard(cx - 40, cy + 22, 80, 56);
  txt(lbl, cx, cy + 26, F9, C_LABEL, AL_C);
}
static void gtPod(const HV &h)
{
  aaRRect(206, 92, 68, 104, 10, h.shift ? C_RED : C_PANEL2); aaRRectLine(206, 92, 68, 104, 10, C_LINE);
  zoneCard(206, 92, 68, 104);
  if (h.gearOk) txt(h.gear, 240, 104, F88, h.gearCol, AL_C); else txt(h.gear, 240, 130, F32, C_DIM, AL_C);
}
static void gtStrip(const char *const *l, const char *const *v, const uint16_t *c, int n)
{
  card(8 + 5, 272, CW_FULL, 40);
  const int w = CW_FULL / n;
  for (int i = 0; i < n; i++) { const int x = X0 + 10 + i * w; txt(l[i], x, 277, F9, C_LABEL); txtFit(v[i], x, 307, w - 14, F20, c[i], AL_L); }
}
static void mainGt(uint32_t now)
{
  HV h; hvGet(h);
  gtGauge(120, 146, 110, gDispRpm, RPM_MAX, (int)(RPM_MAX / 1000), true, "RPM X1000", now);
  gtGauge(360, 146, 110, smSpd, 200, 10, false, "KM/H", now);
  txtFit(h.rpm, 120, 222, 70, F20, rpmNumCol(h), AL_C);
  txtFit(h.spd, 360, 226, 80, F32, h.spdOk ? C_WHITE : C_DIM, AL_C);
  gtPod(h);
  zoneGfx(212, 204, 56, 18);
  hbar(212, 204, 56, 6, smTpsF, C_GREEN); hbar(212, 214, 56, 6, smBrkF, C_RED);
  if (alertShowing(now)) { alertBanner(258, 54); return; }
  char lap[16]; snprintf(lap, sizeof lap, "LAP %u", h.L.lapNo);
  const char *l[5] = {h.L.timing ? lap : "LAP", "DELTA", "BEST", "COOLANT", "BATTERY"};
  const char *v[5] = {h.lap, h.delta, h.best, h.clt, h.bat};
  const uint16_t c[5] = {(uint16_t)(h.L.timing ? C_WHITE : C_DIM), h.deltaC, (uint16_t)(h.L.bestMs ? C_PURPLE : C_DIM), ectCol(), batCol()};
  gtStrip(l, v, c, 5);
}
static void trackGt(uint32_t now)
{
  HV h; hvGet(h);
  gtGauge(120, 146, 110, gDispRpm, RPM_MAX, (int)(RPM_MAX / 1000), true, "RPM X1000", now);
  txtFit(h.rpm, 120, 222, 70, F20, rpmNumCol(h), AL_C);
  const int cx = 360, cy = 146, R = 110;                // delta gauge: needle = +-2 s
  zoneCard(cx - R, cy - R, 2 * R, 2 * R);   // dial face: its labels live inside
  aaArc(cx, cy, 0, R, 0, 360, C_LINE); aaArc(cx, cy, 0, R - 2, 0, 360, deltaTint(h, 40));
  arcQuad(cx, cy, R - 12, R - 4, 200, 269, C_GREEN); arcQuad(cx, cy, R - 12, R - 4, 271, 340, C_RED);
  for (int i = -4; i <= 4; i++) {
    const float a = 270 + i * 17.5f;
    aaLineF(polX(cx, R - 20, a), polY(cy, R - 20, a), polX(cx, R - 4, a), polY(cy, R - 4, a), i ? 1.2f : 2.4f, i ? C_LABEL : C_WHITE);
  }
  if (h.L.hasDelta) {
    const float a = 270 + clampf(h.L.deltaMs / 2000.0f, -1, 1) * 70;
    needle(cx, cy, R - 8, 8, a, C_WHITE);
  }
  aaArc(cx, cy, 0, 12, 0, 360, C_PANEL2);
  zoneCard(cx - 80, cy + 20, 160, 80);
  txtFit(h.delta, cx, cy + 76, 150, F52, h.deltaC, AL_C);
  txt("DELTA", cx, cy + 82, F9, C_LABEL, AL_C);
  gtPod(h);
  if (alertShowing(now)) { alertBanner(258, 54); return; }
  char lap[16]; snprintf(lap, sizeof lap, "LAP %u", h.L.lapNo);
  const char *l[4] = {h.L.timing ? lap : "LAP", "LAST", "BEST", "KM/H"};
  const char *v[4] = {h.lap, h.last, h.best, h.spd};
  const uint16_t c[4] = {(uint16_t)(h.L.timing ? C_WHITE : C_DIM), h.lastC, (uint16_t)(h.L.bestMs ? C_PURPLE : C_DIM), (uint16_t)(h.spdOk ? C_WHITE : C_DIM)};
  gtStrip(l, v, c, 4);
}

// =====================================================================================
// 11 LCD - retro race LCD: drawn 7-segment digits (unlit segments ghosted), bar-graph tach, BIG digits
// =====================================================================================
static void seg7(float x, float y, float w, float h, char ch, uint16_t on, uint16_t off)
{
  static const char *const MAP[] = {"abcdef", "bc", "abged", "abgcd", "fgbc", "afgcd", "afgedc", "abc", "abcdefg", "abcdfg"};
  const char *lit = (ch >= '0' && ch <= '9') ? MAP[ch - '0'] : (ch == '-' ? "g" : (ch == 'N' ? "abcef" : ""));
  const float t = w * 0.18f, g = t * 0.2f, hh = h / 2, sk = 0.10f;
  auto P = [&](float px, float py, float &ox, float &oy) { ox = x + px + (h - py) * sk; oy = y + py; };
  auto seg = [&](const float (&q)[6][2], uint16_t c) {  // each segment = one convex AA hexagon (no seams)
    float px[6], py[6]; for (int i = 0; i < 6; i++) P(q[i][0], q[i][1], px[i], py[i]);
    aaPoly(px, py, 6, c);
  };
  auto hseg = [&](float py, uint16_t c) {
    const float q[6][2] = {{g + t / 2, py}, {g + t, py - t / 2}, {w - g - t, py - t / 2}, {w - g - t / 2, py}, {w - g - t, py + t / 2}, {g + t, py + t / 2}};
    seg(q, c);
  };
  auto vseg = [&](float px, float y0, float y1, uint16_t c) {
    const float q[6][2] = {{px, y0 + g + t / 2}, {px + t / 2, y0 + g + t}, {px + t / 2, y1 - g - t}, {px, y1 - g - t / 2}, {px - t / 2, y1 - g - t}, {px - t / 2, y0 + g + t}};
    seg(q, c);
  };
  auto L = [&](char s) { return strchr(lit, s) ? on : off; };
  hseg(t / 2, L('a')); hseg(hh, L('g')); hseg(h - t / 2, L('d'));
  vseg(t / 2, 0, hh, L('f')); vseg(w - t / 2, 0, hh, L('b')); vseg(t / 2, hh, h, L('e')); vseg(w - t / 2, hh, h, L('c'));
}
// draws s with digit cell w x h; returns the width. align: AL_L / AL_R. '.' ':' are narrow, '+' drawn as a cross.
static int segStr(const char *s, int x, int y, int w, int h, uint16_t on, uint16_t off, Align al)
{
  const int gap = w / 5 + 1, nar = w / 3 + 2;
  int tot = 0; for (const char *p = s; *p; p++) tot += ((*p == '.' || *p == ':') ? nar : w) + gap;
  tot -= gap; if (al == AL_R) x -= tot; else if (al == AL_C) x -= tot / 2;
  zoneGfx(x - 1, y - 1, tot + (int)(h * 0.12f) + 3, h + 3);   // + AA/rounding of the skewed segments
  const int d = w / 5 > 2 ? w / 5 : 2;
  for (const char *p = s; *p; p++) {
    if (*p == '.') { fb.fillRect(x + 1, y + h - d, d, d, on); x += nar + gap; continue; }
    if (*p == ':') { fb.fillRect(x + 3, y + h * 3 / 10, d, d, on); fb.fillRect(x + 1, y + h * 7 / 10, d, d, on); x += nar + gap; continue; }
    if (*p == '+') { const int t = w / 6 + 1; fb.fillRect(x + w / 8, y + h / 2 - t / 2, w * 3 / 4, t, on); fb.fillRect(x + w / 2 - t / 2, y + h / 2 - w * 3 / 8, t, w * 3 / 4, on); x += w + gap; continue; }
    if (*p == ' ') { x += w + gap; continue; }
    seg7(x, y, w, h, *p, on, off); x += w + gap;
  }
  return tot;
}
static void lcdTach(int y, int h, int n, uint32_t now)
{
  zoneGfx(X0, y, CW_FULL, h);
  const float cw = (float)CW_FULL / n;
  for (int i = 0; i < n; i++) {
    const float hh = h * 0.3f + h * 0.7f * powf((float)i / (n - 1), 1.5f);
    uint16_t c = segCol(i, n, now);
    if (c == C_SILVER) c = TH.accent;                     // LCD: lit cells print amber
    fb.fillRect(X0 + (int)(i * cw), y + h - (int)hh, (int)cw - 2, (int)hh, c);
  }
  zoneCard(X0, y + h + 2, CW_FULL, 14);
  for (int k = 0; k <= (int)(RPM_MAX / 1000); k += 1) {
    char b[4]; snprintf(b, sizeof b, "%d", k); const int tx = X0 + (int)(CW_FULL * k * 1000 / RPM_MAX);
    txt(b, k == (int)(RPM_MAX / 1000) ? tx : tx + 1, y + h + 3, F11, k * 1000 >= cfg.shift ? C_RED : C_LABEL, k == (int)(RPM_MAX / 1000) ? AL_R : AL_L);
  }
}
static inline uint16_t lcdOff() { return mix565(C_BG, TH.accent, 28); }
static void mainLcd(uint32_t now)
{
  HV h; hvGet(h);
  const uint16_t on = TH.accent, off = lcdOff();
  lcdTach(6, 38, 40, now);
  segStr(h.gearOk ? h.gear : "-", 22, 66, 96, 156, h.gearOk ? (V.gear <= 0 ? C_GREEN : 0xFFFF) : C_DIM, mix565(C_BG, 0xFFFF, 22), AL_L);
  segStr(h.spdOk ? h.spd : "--", 468, 66, 56, 96, h.spdOk ? on : C_DIM, off, AL_R);
  zoneCard(400, 164, 72, 16); txt("KM/H", 468, 166, F13, C_LABEL, AL_R);
  zoneCard(150, 192, 90, 20); txt("RPM", 236, 196, F13, C_LABEL, AL_R);
  segStr(h.rpmOk ? h.rpm : "--", 468, 186, 26, 40, h.shift ? C_RED : (h.rpmOk ? on : C_DIM), off, AL_R);
  zoneCard(146, 164, 126, 20); statusLine(150, 168, 266, now);
  if (alertShowing(now)) { alertBanner(236, 76); return; }
  zoneGfx(X0, 236, CW_FULL, 1); fb.drawFastHLine(X0, 236, CW_FULL, C_LINE);
  char lp[12]; snprintf(lp, sizeof lp, "LAP %u", h.L.lapNo);
  zoneCard(X0, 240, CW_FULL, 14);
  txt(h.L.timing ? lp : "LAP", 14, 242, F11, C_LABEL); txt("DELTA", 180, 242, F11, C_LABEL);
  txt("CLT", 304, 242, F11, C_LABEL); txt("BAT", 366, 242, F11, C_LABEL);
  segStr(h.lap, 14, 258, 19, 34, h.L.timing ? on : C_DIM, off, AL_L);
  segStr(h.delta, 180, 258, 19, 34, h.deltaC, off, AL_L);
  segStr(h.clt, 304, 258, 19, 34, ectCol() == C_WHITE ? on : ectCol(), off, AL_L);
  segStr(h.bat, 366, 258, 19, 34, batCol() == C_WHITE ? on : batCol(), off, AL_L);
  zoneGfx(X0, 300, CW_FULL, 10);
  for (int i = 0; i < 46; i++) {                        // pedal cells: brake grows left, throttle grows right (from centre)
    const int x = X0 + i * 10; const bool right = i >= 23; const int k = right ? i - 23 : 22 - i;
    const bool lit = right ? k < (int)(smTpsF * 23 + 0.5f) : k < (int)(smBrkF * 23 + 0.5f);
    fb.fillRect(x, 300, 8, 10, lit ? (right ? C_GREEN : C_RED) : off);
  }
}
static void trackLcd(uint32_t now)
{
  HV h; hvGet(h);
  const uint16_t on = TH.accent, off = lcdOff();
  lcdTach(6, 38, 40, now);
  segStr(h.gearOk ? h.gear : "-", 22, 68, 88, 150, h.gearOk ? (V.gear <= 0 ? C_GREEN : 0xFFFF) : C_DIM, mix565(C_BG, 0xFFFF, 22), AL_L);
  zoneCard(140, 64, 332, 16); txt("DELTA", 150, 66, F13, C_LABEL);
  if (h.L.bestMs) { char t[24]; snprintf(t, sizeof t, "BEST %s", h.best); txt(t, 468, 66, F13, C_LABEL, AL_R); }
  segStr(h.delta, 468, 92, 54, 112, h.deltaC == C_WHITE ? on : h.deltaC, off, AL_R);
  if (alertShowing(now)) { alertBanner(236, 76); return; }
  zoneGfx(X0, 232, CW_FULL, 1); fb.drawFastHLine(X0, 232, CW_FULL, C_LINE);
  zoneCard(X0, 238, CW_FULL, 14);
  txt("LAP", 14, 240, F11, C_LABEL); txt("LAST", 180, 240, F11, C_LABEL); txt("KM/H", 350, 240, F11, C_LABEL);
  segStr(h.lap, 14, 258, 21, 44, h.L.timing ? on : C_DIM, off, AL_L);
  segStr(h.last, 180, 258, 21, 44, h.lastC == C_WHITE ? on : h.lastC, off, AL_L);
  segStr(h.spd, 350, 258, 24, 44, h.spdOk ? on : C_DIM, off, AL_L);
}

// ---- dispatch (called by pgMain / pgTrack; false = theme 0 -> the v7 layout) ----
static bool themeMain(uint32_t now)
{
  switch (TH.style) {
    case CS_SKEW: mainReady(now); return true;     case CS_CHAMFER: mainArc(now); return true;
    case CS_TAB: mainWheel(now); return true;      case CS_LINE: mainStealth(now); return true;
    case CS_GLOW: mainNeon(now); return true;      case CS_LIGHT: mainDay(now); return true;
    case CS_BRACKET: mainTelem(now); return true;  case CS_BEZEL: mainGt(now); return true;
    case CS_LCD: mainLcd(now); return true;        default: return false;
  }
}
static bool themeTrack(uint32_t now)
{
  switch (TH.style) {
    case CS_SKEW: trackReady(now); return true;    case CS_CHAMFER: trackArc(now); return true;
    case CS_TAB: trackWheel(now); return true;     case CS_LINE: trackStealth(now); return true;
    case CS_GLOW: trackNeon(now); return true;     case CS_LIGHT: trackDay(now); return true;
    case CS_BRACKET: trackTelem(now); return true; case CS_BEZEL: trackGt(now); return true;
    case CS_LCD: trackLcd(now); return true;       default: return false;
  }
}
