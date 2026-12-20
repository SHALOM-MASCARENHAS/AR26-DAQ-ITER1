
// =====================================================================================
// ===================== shared drawing: mode edge, alerts ==============================
// =====================================================================================
static MedSnapshot gSnap; static bool gLink = false, gDaq = false;

static bool themeMain(uint32_t now); static bool themeTrack(uint32_t now);   // v8: p10b_themes
static bool shiftNow() { return isOk(VB_RPM) && V.rpm >= cfg.shift; }

// The only navigation chrome: a 5 px bar on the left edge in the mode colour, one segment per screen
// of the mode, the current one bright. Peripheral vision gets the mode, nothing sits on top.
static void drawEdge()
{
  const uint8_t m = gPageMode[uiPage]; const ModeDef &md = MODES[m];
  const int n = md.n, gap = 4, segH = (SCR_H - (n - 1) * gap) / n;
  fb.fillRect(0, 0, EDGE_W + 3, SCR_H, C_BG);
  for (int i = 0; i < n; i++) {
    const int y = i * (segH + gap), h = (i == n - 1) ? SCR_H - y : segH;
    fb.fillRect(0, y, EDGE_W, h, i == gPageScr[uiPage] ? md.col : mix565(C_BG, md.col, 70));
  }
}

// critical alerts (MAIN only, PUSH / tap acknowledges, repeats every 30 s until acknowledged)
static void alertsEvaluate(uint32_t now)
{
  uint8_t a = AL_NONE;
  const float btMax = fmaxf(isOk(VB_BTFL) ? V.btFL : 0, isOk(VB_BTFR) ? V.btFR : 0);
  const uint8_t al7 = gV7Live ? gV7.slow.alerts : 0;
  if (!gV7Live && gLink && (gSnap.frame.sys_flags & FLAG_FAULT_ACTIVE)) { a = AL_FAULT; snprintf(gAlertTxt, sizeof gAlertTxt, "FAULT ACTIVE"); }
  else if ((isOk(VB_ECT) && V.ect >= cfg.cltAlert) || (al7 & AL7_ECT_HOT)) {
    a = AL_ENGINE; if (isOk(VB_ECT)) snprintf(gAlertTxt, sizeof gAlertTxt, "ENGINE HOT %dC", (int)V.ect); else snprintf(gAlertTxt, sizeof gAlertTxt, "ENGINE HOT"); }
  else if (btMax >= cfg.btAlert) { a = AL_BRAKES; snprintf(gAlertTxt, sizeof gAlertTxt, "BRAKES HOT %dC", (int)btMax); }
  else if (isOk(VB_VBAT) && V.vbat * 10 < cfg.vbatAlert10) { a = AL_BATT; snprintf(gAlertTxt, sizeof gAlertTxt, "LOW BATTERY %.1fV", V.vbat); }
  else if (V.sdLog && ((al7 & AL7_SD_ERR) || (!gV7Live && gLink && gSnap.frame.sd.state == SDST_WRITE_ERR))) { a = AL_SDERR; snprintf(gAlertTxt, sizeof gAlertTxt, "SD WRITE ERROR"); }
  if (!cfg.alerts) a = AL_NONE;
  if (a != gAlert) {
    gAlert = a; gAlertAcked = false;
    if (a != AL_NONE) { gAlertUntil = now + ALERT_SHOW_MS; gAlertNext = now + ALERT_REPEAT_MS; } else gAlertUntil = 0;
  } else if (a != AL_NONE && !gAlertAcked && (int32_t)(now - gAlertNext) >= 0) {
    gAlertUntil = now + ALERT_SHOW_MS; gAlertNext = now + ALERT_REPEAT_MS;
  }
}

// label (cap 11) above a value (cap <= 32, fitted), unit in grey after the value
static void miniCard(int x, int y, int w, int h, const char *lbl, const char *val, const char *unit, uint16_t col, int capMax = F32)
{
  card(x, y, w, h);
  txt(lbl, x + 10, y + 9, F11, C_LABEL);
  const int yb = y + h - 9;
  int uw = 0;
  if (unit && unit[0]) { uw = txtW(unit, F13) + 4; txt(unit, x + w - 10, yb - F13, F13, C_LABEL, AL_R); }
  int cap = capMax; while (cap > F13 && capOf(cap) > h - 9 - 9 - F11 - 5) cap = capOf(cap) - 1;
  txtFit(val, x + w - 10 - uw, yb, w - 20 - uw, cap, col, AL_R);
}

// full-width bar card: the card itself fills like a level meter; label left, value right on top
static void levelBar(int x, int y, int w, int h, const char *lbl, float frac, uint16_t fill, const char *val, uint16_t valCol,
                     float marker = -1, float peak = -1)
{
  card(x, y, w, h);
  const float fwf = clampf(frac, 0, 1) * w; const int fw = (int)fwf;
  if (fw > 0) {
    fb.setClipRect(x, y, fw, h); shape(x, y, w, h, fill, false); fb.clearClipRect();
  }
  if (fw > 12 && fw < w - 12 && fwf - fw > 0.004f) {   // v8.1: sub-pixel end column -> the bar glides, no 1 px steps
    fb.setClipRect(x + fw, y, 1, h); const uint16_t ec = mix565(C_PANEL, fill, (uint8_t)((fwf - fw) * 255)); shape(x, y, w, h, ec, false); fb.clearClipRect();
  }
  for (int q = 1; q < 4; q++) fb.drawFastVLine(x + w * q / 4, y + h - 6, 6, fw > w * q / 4 ? mix565(fill, C_BG, 90) : C_LINE);   // scale ticks
  if (peak > 0.01f) { const int px = x + (int)(clampf(peak, 0, 1) * (w - 3)); fb.fillRect(px, y + 3, 3, h - 6, C_SILVER); }
  if (marker >= 0) { const int mx = x + (int)(clampf(marker, 0, 1) * (w - 4)); fb.fillRect(mx, y, 4, h, C_WHITE); }
  const int cap = h >= 44 ? F25 : (h >= 30 ? F20 : F16), lcap = h >= 44 ? F16 : F13;
  txtM(lbl, x + 12, y + h / 2, lcap, fw > 40 ? C_WHITE : C_LABEL);
  txtM(val, x + w - 12, y + h / 2, cap, valCol, AL_R);
}

static const char *gearStr(char *g)
{
  g[1] = 0;
  if (!isOk(VB_GEAR)) g[0] = '-'; else g[0] = V.gear <= 0 ? 'N' : (char)('0' + (V.gear > 9 ? 9 : V.gear));
  return g;
}
static uint16_t tempCol(float t) { return t < BT_COLD ? C_CYAN : (t < BT_AMBER ? C_WHITE : (t < BT_RED ? C_AMBER : C_RED)); }
static uint16_t ectCol() { return !isOk(VB_ECT) ? C_DIM : (V.ect >= cfg.cltAlert ? C_RED : (V.ect >= cfg.cltAlert - 10 ? C_AMBER : (V.ect < 60 ? C_CYAN : C_WHITE))); }
static uint16_t batCol() { return !isOk(VB_VBAT) ? C_DIM : (V.vbat * 10 < cfg.vbatAlert10 ? C_RED : (V.vbat * 10 < cfg.vbatAlert10 + 5 ? C_AMBER : C_WHITE)); }
static uint16_t deltaCol(int32_t d) { return d <= -20 ? C_GREEN : (d >= 20 ? C_RED : C_WHITE); }

// =====================================================================================
// ===================== shift bar (shared by MAIN, TRACK and the SHIFT LIGHT setup) ======
// =====================================================================================
// A segmented "LED" bar over 0..RPM_MAX. Segments inside the LED zone (LEDS START .. SHIFT POINT) use the
// SAME shift_led() as the STM32 strip, so the screen shows exactly what the LEDs do; unlit zone segments
// are faintly tinted so the driver sees where the lights begin. At the shift point the whole bar runs the
// style's SHIFT NOW pattern (strobe / chase / flash).
static inline uint16_t c888(uint32_t c) { return RGB((uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c); }
static float gDispRpm = 0;                     // rpm the bars show (live, or the LED TEST sweep)
static bool gDispRpmOk = false;
// v8: colour of segment k of nseg spread over 0..RPM_MAX (same maths the v7 bar used, now shared by every theme's
// RPM graphic: ladders, ramps, dials, dot rows, LCD cells). Inside the LED zone it IS the strip (shift_led).
static uint16_t segCol(int k, int nseg, uint32_t now)
{
  const float rpm = gDispRpm; const bool ok = gDispRpmOk;
  const uint16_t lo = cfg.ledStart, hi = cfg.shift; const uint8_t st = cfg.ledStyle;
  const int k0 = (int)ceilf(lo * nseg / RPM_MAX), k1 = (int)ceilf(hi * nseg / RPM_MAX), nz = k1 - k0 > 0 ? k1 - k0 : 1;
  const bool shift = ok && rpm >= hi;
  const uint16_t r16 = (uint16_t)clampf(rpm, 0, 65535);
  const float segLo = k * RPM_MAX / nseg, segF = ok ? clampf((rpm - segLo) / (RPM_MAX / nseg), 0, 1) : 0;
  const bool lit = segF > 0.02f, zone = k >= k0 && k < k1;
  uint16_t col;
  if (shift) {
    if (st >= SLS_OFF) col = C_RED;
    else { const uint32_t c = shift_led(st, r16, lo, hi, (unsigned)k, (unsigned)nseg, now); col = c ? c888(c) : C_TRACK; }
  } else if (zone && st < SLS_OFF) {
    const uint32_t c = shift_led(st, r16, lo, hi, (unsigned)(k - k0), (unsigned)nz, now);
    if (c) col = c888(c);
    else if (lit) col = C_SILVER;
    else { const uint32_t z = shift_zone_col(st, (unsigned)(k - k0), (unsigned)nz); col = z ? mix565(C_TRACK, c888(z), 60) : C_TRACK; }
  } else col = lit ? (k >= k1 ? C_RED : C_SILVER) : C_TRACK;
  // the leading (partly reached) segment fades in, in 4 steps: the bar moves smoothly between segments
  // without repainting every frame. Never applied to the SHIFT NOW pattern or the LED-mirrored zone colours.
  if (!shift && lit && segF < 0.98f && !(zone && st < SLS_OFF && col != C_SILVER)) col = mix565(C_TRACK, col, (uint8_t)(64 + 64 * (int)(segF * 3.0f)));
  return col;
}
static bool segLit(int k, int nseg) { return gDispRpmOk && gDispRpm > k * RPM_MAX / nseg + (RPM_MAX / nseg) * 0.02f; }
static void shiftBar(int x, int y, int w, int h, int nseg, uint32_t now)
{
  const int gap = 3, sw = (w - (nseg - 1) * gap) / nseg, x0 = x + (w - (nseg * sw + (nseg - 1) * gap)) / 2;
#ifdef HOST_PREVIEW
  hostGfx(x, y, w, h);
#endif
  for (int k = 0; k < nseg; k++) aaRRect(x0 + k * (sw + gap), y, sw, h, 2, segCol(k, nseg, now));
}

// =====================================================================================
// ===================== MAIN ===========================================================
// =====================================================================================
//  y   8..52   segmented RPM bar (shift-light style) | RPM number (cap 32)
//  y  60..188  GEAR (cap 116, never red) | SPEED (cap 88) + status | COOLANT / BATTERY
//  y 196..240  LAP TIME | LIVE DELTA (the card fills from its centre: green = gaining, red = losing)
//  y 248..276  THROTTLE level bar      y 284..312  BRAKE level bar (front line pressure)
static void rpmRow(int y, int h, uint32_t now)
{
  const int bw = 340;
  shiftBar(X0, y, bw, h, 34, now);
  char b[12]; const bool ok = gDispRpmOk, sh = ok && gDispRpm >= cfg.shift;
  if (ok) snprintf(b, sizeof b, "%d", gLedTestUntil ? ((int)(gDispRpm + 25) / 50) * 50 : gRpmShown); else snprintf(b, sizeof b, "--");
  const int cx = X0 + bw + GAP;
  card(cx, y, X1 - cx, h);
  txtFit(b, X1 - 10, y + (h + F32) / 2, X1 - cx - 20, F32, ok ? (sh ? C_RED : C_WHITE) : C_DIM, AL_R);
}

static void statusLine(int x, int y, int maxX, uint32_t now)     // only what is abnormal (or recording); y = cap top
{
  int stx = x;
  if (V.sdLog) { aaCircle(stx + 6, y + 6, 6, ((now / 500) & 1) ? C_RED : C_DKRED); stx += 16; stx += txt("REC", stx, y, F13, C_RED) + 10; }
  if (simEnabled) { txt("SIM", stx, y, F13, C_AMBER); return; }
  if (!gLink) { txt("NO LINK", stx, y, F13, C_RED); return; }
  if (!gDaq && stx + 50 < maxX) stx += txt("NO DAQ", stx, y, F13, C_AMBER) + 10;
  if (!V.fix && stx + 50 < maxX) txt("NO GPS", stx, y, F13, C_AMBER);
}

// delta card: the whole card glows green (gaining) / red (losing), stronger the bigger the gap (full at 2 s),
// and a strip along the bottom grows from the centre (+-2 s full scale) for a finer read.
static void deltaCard(int x, int y, int w, int h, const LapView &L, int capMax, bool bigLabel)
{
  char b[16];
  const int sh = h >= 100 ? 6 : 3, sy = y + h - sh - (h >= 100 ? 8 : 4), sx = x + 12, swd = w - 24;
  if (L.hasDelta) {
    // Glow in 5 steps with hysteresis: a recolour repaints the WHOLE card (up to ~190 tiles = 29 ms of SPI, a
    // tear risk), so the colour/level only changes when the delta clearly moves, never when it hovers at a boundary.
    static int8_t sgn = 0; static int lvl = 0;
    if (L.deltaMs > 60) sgn = 1; else if (L.deltaMs < -60) sgn = -1; else if (abs(L.deltaMs) < 10) sgn = 0;
    const float lf = clampf(fabsf(L.deltaMs) / 2000.0f, 0, 1) * 4.0f;
    if (fabsf(lf - lvl) > 0.7f) lvl = (int)(lf + 0.5f);
    const float m = lvl / 4.0f;
    const uint16_t base = sgn > 0 ? C_RED : (sgn < 0 ? C_GREEN : C_PANEL);
    card(x, y, w, h, base == C_PANEL ? C_PANEL : mix565(C_PANEL, base, (uint8_t)(28 + m * 60)));
    const int cx = sx + swd / 2, dw = (int)(clampf(L.deltaMs / 2000.0f, -1, 1) * (swd / 2));
    if (h >= 100) {                          // strip only where there is room under the number
#ifdef HOST_PREVIEW
    hostGfx(sx, sy, swd, sh);
#endif
    fb.fillRect(sx, sy, swd, sh, mix565(C_BG, C_TRACK, 200));
    if (dw > 0) fb.fillRect(cx, sy, dw, sh, C_RED); else if (dw < 0) fb.fillRect(cx + dw, sy, -dw, sh, C_GREEN);
    fb.fillRect(cx - 1, sy - 2, 2, sh + 4, C_WHITE);
    }
    fmtDelta(L.deltaMs, b, sizeof b);
  } else { card(x, y, w, h); snprintf(b, sizeof b, "--"); }
  const uint16_t col = L.hasDelta ? deltaCol(L.deltaMs) : C_DIM;
  if (bigLabel) {
    txt("DELTA", x + 12, y + 10, F13, C_LABEL);
    txtFit(b, x + w - 14, y + h / 2 + capMax / 2 + 6, w - 28, capMax, col, AL_R);
  } else {
    txtM("DELTA", x + 12, y + h / 2, F13, C_LABEL);
    txtFit(b, x + w - 12, y + (h + capMax) / 2, w - 90, capMax, col, AL_R);
  }
}

static void alertBanner(int y, int h)
{
  aaRRect(X0, y, CW_FULL, h, RAD, C_RED);
#ifdef HOST_PREVIEW
  hostCard(X0, y, CW_FULL, h);
#endif
  const int cy = y + h / 2;
  aaTri(X0 + 40, cy - 22, X0 + 16, cy + 20, X0 + 64, cy + 20, C_WHITE);
  fb.fillRect(X0 + 38, cy - 10, 4, 18, C_RED); fb.fillRect(X0 + 38, cy + 11, 4, 4, C_RED);
  txtFit(gAlertTxt, X0 + 82, cy + 20, CW_FULL - 98, F40, C_WHITE, AL_L);
}
static bool alertShowing(uint32_t now) { return gAlert != AL_NONE && (int32_t)(gAlertUntil - now) > 0; }

static void pgMain(uint32_t now)
{
  if (themeMain(now)) return;              // v8: theme layouts (theme 0 = this v7 page)
  char b[24], g[2];
  rpmRow(8, 44, now);

  // GEAR: white, N green, '-' unknown. Deliberately NOT tied to the rev limit (the RPM bar does that).
  card(X0, 60, 120, 128);
  gearStr(g);
  if (isOk(VB_GEAR)) txt(g, X0 + 60, 66, F116, V.gear <= 0 ? C_GREEN : C_WHITE, AL_C);
  else txt(g, X0 + 60, 108, F32, C_DIM, AL_C);

  // SPEED + status
  const int sx = 141, sw = 200;
  card(sx, 60, sw, 128);
  const bool sok = speedValid();
  if (sok) snprintf(b, sizeof b, "%d", (int)(smSpd + 0.5f)); else snprintf(b, sizeof b, "--");
  txtFit(b, sx + sw - 12, 156, sw - 24, F88, sok ? C_WHITE : C_DIM, AL_R);
  txt("KM/H", sx + sw - 12, 166, F13, C_LABEL, AL_R);
  statusLine(sx + 12, 166, sx + sw - 60, now);

  // COOLANT / BATTERY
  if (isOk(VB_ECT)) snprintf(b, sizeof b, "%d", (int)lroundf(V.ect)); else snprintf(b, sizeof b, "--");
  miniCard(349, 60, 123, 60, "COOLANT", b, "C", ectCol());
  if (isOk(VB_VBAT)) snprintf(b, sizeof b, "%.1f", V.vbat); else snprintf(b, sizeof b, "--");
  miniCard(349, 128, 123, 60, "BATTERY", b, "V", batCol());

  // critical alert (solid, no flashing) replaces the lower half; PUSH or tap acknowledges
  if (alertShowing(now)) { alertBanner(196, 116); return; }

  // LAP TIME / DELTA
  LapView L; lapViewGet(L);
  card(X0, 196, HW, 44);
  snprintf(b, sizeof b, "LAP %u", L.lapNo);
  txtM(L.timing ? b : "LAP", X0 + 12, 218, F13, C_LABEL);
  if (L.timing) fmtLap((uint32_t)L.lapMs, b, sizeof b); else snprintf(b, sizeof b, "--");
  txtFit(b, X0 + HW - 12, 196 + (44 + F32) / 2, HW - 80, F32, L.timing ? C_WHITE : C_DIM, AL_R);
  deltaCard(XR, 196, X1 - XR, 44, L, F32, false);

  // THROTTLE / BRAKE: full-width level bars
  const bool t = isOk(VB_TPS);
  if (t) snprintf(b, sizeof b, "%d%%", (int)(V.tps + 0.5f)); else snprintf(b, sizeof b, "--");
  levelBar(X0, 248, CW_FULL, 28, "THROTTLE", smTpsF, RGB(0, 170, 76), b, t ? C_WHITE : C_DIM);
  const bool bf = isOk(VB_BF);
  if (bf) snprintf(b, sizeof b, "%.0f BAR", V.brkF); else snprintf(b, sizeof b, "--");
  levelBar(X0, 284, CW_FULL, 28, "BRAKE", smBrkF, RGB(214, 28, 28), b, bf ? C_WHITE : C_DIM);
}

// =====================================================================================
// ===================== TRACK: racing-only home screen ================================
// =====================================================================================
// Only what matters at speed: shift light, gear, delta, lap / last lap, speed. Nothing else.
//  y   8..64   full-width segmented shift bar (no number: the lights ARE the rpm)
//  y  72..232  GEAR (cap 116) | DELTA (cap 88, the card fills green / red from its centre)
//  y 240..312  LAP | LAST (purple = new best) | SPEED       (critical alert replaces this row)
static void pgTrack(uint32_t now)
{
  if (themeTrack(now)) return;
  char b[24], g[2];
  shiftBar(X0, 8, CW_FULL, 56, 40, now);

  card(X0, 72, 150, 160);
  gearStr(g);
  if (isOk(VB_GEAR)) txt(g, X0 + 75, 72 + 22, F116, V.gear <= 0 ? C_GREEN : C_WHITE, AL_C);
  else txt(g, X0 + 75, 136, F32, C_DIM, AL_C);

  LapView L; lapViewGet(L);
  const int dx = X0 + 150 + GAP;
  deltaCard(dx, 72, X1 - dx, 160, L, F88, true);
  if (L.bestMs) { fmtLap(L.bestMs, b, sizeof b); char t[32]; snprintf(t, sizeof t, "BEST %s", b); txt(t, X1 - 14, 82, F13, C_LABEL, AL_R); }
  statusLine(dx + 12 + txtW("DELTA", F13) + 14, 82, X1 - 110, now);

  if (alertShowing(now)) { alertBanner(240, 72); return; }

  const int w3 = TW3, w3r = X1 - (X0 + 2 * (TW3 + GAP));
  if (L.timing) fmtLap((uint32_t)L.lapMs, b, sizeof b); else snprintf(b, sizeof b, "--");
  miniCard(X0, 240, w3, 72, L.timing ? "LAP" : "LAP", b, "", L.timing ? C_WHITE : C_DIM, F40);
  if (L.lastMs) fmtLap(L.lastMs, b, sizeof b); else snprintf(b, sizeof b, "--");
  miniCard(X0 + w3 + GAP, 240, w3, 72, "LAST", b, "", L.lastMs ? (L.lastBest ? C_PURPLE : C_WHITE) : C_DIM, F40);
  const bool sok = speedValid();
  if (sok) snprintf(b, sizeof b, "%d", (int)(smSpd + 0.5f)); else snprintf(b, sizeof b, "--");
  miniCard(X0 + 2 * (w3 + GAP), 240, w3r, 72, "SPEED", b, "KM/H", sok ? C_WHITE : C_DIM, F40);
}

// =====================================================================================
// ===================== RACE: TIMER / MAP / PERF ======================================
// =====================================================================================
static void pgTimer(uint32_t now)
{
  (void)now; char b[24];
  LapView L; lapViewGet(L);
  // live lap
  card(X0, Y0, 268, 96);
  snprintf(b, sizeof b, "LAP %u", L.lapNo); cardLabel(L.timing ? b : "LAP", X0, Y0);
  if (L.timing) fmtLap((uint32_t)L.lapMs, b, sizeof b); else snprintf(b, sizeof b, "--");
  txtFit(b, X0 + 268 - 14, Y0 + 84, 240, F52, L.timing ? C_WHITE : C_DIM, AL_R);
  // live delta
  const int dx = X0 + 276, dw = X1 - dx;
  card(dx, Y0, dw, 96); cardLabel("DELTA", dx, Y0);
  if (L.hasDelta) {
    fmtDelta(L.deltaMs, b, sizeof b);
    txtFit(b, X1 - 14, Y0 + 76, dw - 28, F40, deltaCol(L.deltaMs), AL_R);
    const int cx = dx + dw / 2, half = (dw - 28) / 2, by = Y0 + 84;
    fb.fillRect(dx + 14, by, dw - 28, 4, C_TRACK);
    const int d = (int)(clampf(L.deltaMs / 2000.0f, -1, 1) * half);
    if (d > 0) fb.fillRect(cx, by, d, 4, C_RED); else if (d < 0) fb.fillRect(cx + d, by, -d, 4, C_GREEN);
    fb.fillRect(cx - 1, by - 3, 2, 10, C_WHITE);
  } else txtFit("--", X1 - 14, Y0 + 76, dw - 28, F40, C_DIM, AL_R);

  // sectors: purple = best ever, yellow = slower than best, outlined = running, dim = not reached
  const int sy = 112, sh = 72;
  if (L.nSec >= 2) {
    const int n = L.nSec, tw = (CW_FULL - (n - 1) * GAP) / n;
    int running = -1; for (int i = 0; i < n; i++) if (!L.sec[i]) { running = L.timing ? i : -1; break; }
    for (int i = 0; i < n; i++) {
      const int x = X0 + i * (tw + GAP), w = (i == n - 1) ? X1 - x : tw;
      card(x, sy, w, sh);
      snprintf(b, sizeof b, "S%d", i + 1); txt(b, x + 10, sy + 10, F13, C_LABEL);
      uint16_t col = C_DIM; const uint32_t s = L.sec[i];
      if (s) { col = (L.bestSec[i] && s <= L.bestSec[i]) ? C_PURPLE : C_YELLOW; fmtSec(s, b, sizeof b); }
      else if (L.bestSec[i]) { col = C_DIM; fmtSec(L.bestSec[i], b, sizeof b); }
      else snprintf(b, sizeof b, "--");
      txtFit(b, x + w - 10, sy + sh - 12, w - 20, F25, col, AL_R);
      if (s) fb.fillRect(x + 10, sy + sh - 6, w - 20, 3, col);
      if (i == running) for (int k = 0; k < 2; k++) aaRRectLine(x + k, sy + k, w - 2 * k, sh - 2 * k, RAD, C_WHITE);
    }
  } else {
    card(X0, sy, CW_FULL, sh); cardLabel("SECTORS", X0, sy);
    txtFit(L.v7 ? "SET SECTOR GATES" : "--", X1 - 14, sy + sh - 16, CW_FULL - 120, F25, C_DIM, AL_R);
  }

  // last / best / predicted / ideal
  const int ry = 192, rh = 62, w4 = (CW_FULL - 3 * GAP) / 4;
  const char *lb[4] = {"LAST", "BEST", "PREDICTED", "IDEAL"};
  const uint32_t v[4] = {L.lastMs, L.bestMs, L.predMs, L.theoMs};
  for (int i = 0; i < 4; i++) {
    const int x = X0 + i * (w4 + GAP), w = (i == 3) ? X1 - x : w4;
    uint16_t c = v[i] ? C_WHITE : C_DIM;
    if (i == 0 && v[i] && L.lastBest) c = C_PURPLE;
    if (i == 1 && v[i]) c = C_PURPLE;
    if (v[i]) fmtLap(v[i], b, sizeof b); else snprintf(b, sizeof b, "--");
    miniCard(x, ry, w, rh, lb[i], b, "", c, F25);
  }
}

static void pgMap(uint32_t now)
{
  char b[24];
  const int mx = X0, my = Y0, mw = 307, mh = Y1 - Y0;
  card(mx, my, mw, mh);
  if (trCount > 2) {
    float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
    for (int i = 0; i < trCount; i++) { minx = fminf(minx, trX[i]); maxx = fmaxf(maxx, trX[i]); miny = fminf(miny, trY[i]); maxy = fmaxf(maxy, trY[i]); }
    const float dx = fmaxf(maxx - minx, 30.0f), dy = fmaxf(maxy - miny, 30.0f);
    const float sc = fminf((mw - 40) / dx, (mh - 40) / dy);
    const float ox = mx + mw / 2 - (minx + maxx) * 0.5f * sc, oy = my + mh / 2 + (miny + maxy) * 0.5f * sc;
    const int start = (trCount < TN) ? 0 : trHead;
    for (int i = 1; i < trCount; i++) {
      const int a = (start + i - 1) % TN, c = (start + i) % TN;
      fb.drawWideLine(ox + trX[a] * sc, oy - trY[a] * sc, ox + trX[c] * sc, oy - trY[c] * sc, 2.0f, C_SILVER);
    }
    if (trSf) {                                               // start / finish gate
      const int fx = (int)(ox + trSfX * sc), fy = (int)(oy - trSfY * sc);
      fb.fillRect(fx - 7, fy - 7, 14, 14, C_WHITE); fb.fillRect(fx - 7, fy - 7, 7, 7, C_BG); fb.fillRect(fx, fy, 7, 7, C_BG);
    }
    const int last = (start + trCount - 1) % TN;
    const int lx = (int)(ox + trX[last] * sc), ly = (int)(oy - trY[last] * sc);
    aaCircle(lx, ly, 9, C_RED); aaRing(lx, ly, 11, C_WHITE);
  } else {
    txt("NO TRACK YET", mx + mw / 2, my + mh / 2 - 10, F20, C_DIM, AL_C);
  }
  (void)now;
  LapView L; lapViewGet(L);
  const int rx = 328, rw = X1 - rx;
  if (L.hasDelta) fmtDelta(L.deltaMs, b, sizeof b); else snprintf(b, sizeof b, "--");
  miniCard(rx, Y0, rw, 76, "DELTA", b, "", L.hasDelta ? deltaCol(L.deltaMs) : C_DIM);
  if (speedValid()) snprintf(b, sizeof b, "%d", (int)(smSpd + 0.5f)); else snprintf(b, sizeof b, "--");
  miniCard(rx, Y0 + 84, rw, 76, "SPEED", b, "KM/H", speedValid() ? C_WHITE : C_DIM);
  if (L.v7 && L.timing) snprintf(b, sizeof b, "%u", L.distM); else snprintf(b, sizeof b, "--");
  miniCard(rx, Y0 + 168, rw, 78, "LAP DISTANCE", b, "M", (L.v7 && L.timing) ? C_WHITE : C_DIM);
}

static void perfRow(int x, int y, int w, const char *lbl, const char *val, const char *unit, uint16_t col)
{
  txt(lbl, x, y + 19, F13, C_LABEL);
  int uw = 0; if (unit[0]) { uw = txtW(unit, F13) + 5; txt(unit, x + w, y + 19, F13, C_LABEL, AL_R); }
  txtFit(val, x + w - uw, y + 40, w - uw - txtW(lbl, F13) - 12, F32, col, AL_R);
  fb.drawFastHLine(x, y + 47, w, C_LINE);
}
static void pgPerf(uint32_t now)
{
  char b[24]; PerfView P; perfViewGet(P);
  const bool armed = gPerfArmMs && (uint32_t)(now - gPerfArmMs) < 30000;
  // acceleration
  card(X0, Y0, HW, 246); cardLabel("ACCELERATION", X0, Y0);
  if (P.accRun) { snprintf(b, sizeof b, "RUN %u", P.accRun); txt(b, X0 + HW - 12, Y0 + 11, F13, C_LABEL, AL_R); }
  else if (armed) txt("ARMED", X0 + HW - 12, Y0 + 11, F13, C_GREEN, AL_R);
  const int ax = X0 + 12, aw = HW - 24;
  auto tval = [&](uint32_t ms, char *o, size_t n) { if (ms) snprintf(o, n, "%lu.%02lu", (unsigned long)(ms / 1000), (unsigned long)(ms / 10 % 100)); else snprintf(o, n, "--"); };
  tval(P.t40, b, sizeof b);  perfRow(ax, Y0 + 32, aw, "0-40 KM/H", b, "S", P.t40 ? C_WHITE : C_DIM);
  tval(P.t60, b, sizeof b);  perfRow(ax, Y0 + 84, aw, "0-60 KM/H", b, "S", P.t60 ? C_WHITE : C_DIM);
  tval(P.t100, b, sizeof b); perfRow(ax, Y0 + 136, aw, "0-100 KM/H", b, "S", P.t100 ? C_WHITE : C_DIM);
  tval(P.t75, b, sizeof b);  perfRow(ax, Y0 + 188, aw, "75 M", b, "S", P.t75 ? C_WHITE : C_DIM);
  // braking
  card(XR, Y0, HW + 1, 246); cardLabel("BRAKING", XR, Y0);
  if (P.brkRun) { snprintf(b, sizeof b, "FROM %d KM/H", (int)(P.v0 + 0.5f)); txt(b, X1 - 12, Y0 + 11, F13, C_LABEL, AL_R); }
  const int bx = XR + 12, bw = HW - 23; const bool bo = P.brkOk;
  if (bo) snprintf(b, sizeof b, "%.1f", P.brkDist); else snprintf(b, sizeof b, "--");
  perfRow(bx, Y0 + 32, bw, "DISTANCE", b, "M", bo ? C_WHITE : C_DIM);
  if (bo) snprintf(b, sizeof b, "%.2f", P.brkTime); else snprintf(b, sizeof b, "--");
  perfRow(bx, Y0 + 84, bw, "TIME", b, "S", bo ? C_WHITE : C_DIM);
  if (bo && P.peakDecel > 0) snprintf(b, sizeof b, "%.2f", P.peakDecel); else if (bo && P.meanDecel > 0) snprintf(b, sizeof b, "%.2f", P.meanDecel); else snprintf(b, sizeof b, "--");
  perfRow(bx, Y0 + 136, bw, P.peakDecel > 0 ? "PEAK DECEL" : "MEAN DECEL", b, "G", (bo && (P.peakDecel > 0 || P.meanDecel > 0)) ? C_WHITE : C_DIM);
  if (bo && P.d60 > 0) snprintf(b, sizeof b, "%.1f", P.d60); else snprintf(b, sizeof b, "--");
  perfRow(bx, Y0 + 188, bw, "60-0 KM/H", b, "M", (bo && P.d60 > 0) ? C_WHITE : C_DIM);
}

// =====================================================================================
// ===================== DATA: ENGINE / BRAKES / DYNAMICS / GPS / DAQ / SYSTEM ==========
// =====================================================================================
static void graphEngineCard(int x, int y, int w, int h, uint32_t now);   // p10c_graph
static void pgEngine()
{
  char b[24];
  const int w3 = TW3;
  if (isOk(VB_RPM)) snprintf(b, sizeof b, "%d", (int)V.rpm); else snprintf(b, sizeof b, "--");
  valueCard(X0, Y0, w3, 88, "RPM", b, "", isOk(VB_RPM) ? (shiftNow() ? C_RED : C_WHITE) : C_DIM, F40);
  if (isOk(VB_ECT)) snprintf(b, sizeof b, "%d", (int)lroundf(V.ect)); else snprintf(b, sizeof b, "--");
  valueCard(X0 + w3 + GAP, Y0, w3, 88, "COOLANT", b, "C", ectCol(), F40);
  if (isOk(VB_VBAT)) snprintf(b, sizeof b, "%.1f", V.vbat); else snprintf(b, sizeof b, "--");
  valueCard(X0 + 2 * (w3 + GAP), Y0, X1 - (X0 + 2 * (w3 + GAP)), 88, "BATTERY", b, "V", batCol(), F40);
  const bool t = isOk(VB_TPS);
  if (t) snprintf(b, sizeof b, "%d%%", (int)(V.tps + 0.5f)); else snprintf(b, sizeof b, "--");
  levelBar(X0, 104, CW_FULL, 36, "THROTTLE", smTpsF, RGB(0, 170, 76), b, t ? C_WHITE : C_DIM);

  graphEngineCard(X0, 148, CW_FULL, Y1 - 148, millis());   // v8.2: the DATA > GRAPHS selection (compact)
}

// BRAKES (front line pressure only: the car has ONE pressure sensor, on the front circuit)
//  y   8..80   FRONT PRESSURE level bar (peak marker)
//  y  88..176  PEAK PRESSURE | LAST STOP (braking distance + time from the PERF engine)
//  y 184..312  DISC TEMP FL | DISC TEMP FR (value, then a temperature bar BELOW it, never through it)
static void discCard(int x, int y, int w, int h, const char *lbl, bool ok, float t)
{
  char b[12];
  card(x, y, w, h); cardLabel(lbl, x, y);
  if (ok) snprintf(b, sizeof b, "%d", (int)t); else snprintf(b, sizeof b, "--");
  const uint16_t col = ok ? tempCol(t) : C_DIM;
  const int uw = txtW("C", F16) + 6, yb = y + h - 30;
  txt("C", x + w - 12, yb - F16, F16, C_LABEL, AL_R);
  txtFit(b, x + w - 12 - uw, yb, w - 24 - uw, h - 30 - 34 >= F68 ? F68 : F52, col, AL_R);
  hbar(x + 12, y + h - 18, w - 24, 8, ok ? t / BT_MAX : 0, col);
}

static void pgBrakes()
{
  char b[24];
  const bool f = isOk(VB_BF);
  if (f) snprintf(b, sizeof b, "%.1f BAR", V.brkF); else snprintf(b, sizeof b, "--");
  levelBar(X0, Y0, CW_FULL, 72, "FRONT PRESSURE", smBrkF, RGB(214, 28, 28), b, f ? C_WHITE : C_DIM, -1, f ? peakF / BRAKE_MAX_BAR : -1);
  if (peakF > 0) snprintf(b, sizeof b, "%.1f", peakF); else snprintf(b, sizeof b, "--");
  valueCard(X0, 88, HW, 88, "PEAK PRESSURE", b, "BAR", peakF > 0 ? C_WHITE : C_DIM, F40);
  PerfView P; perfViewGet(P);
  if (P.brkOk) snprintf(b, sizeof b, "%.1f M  %.2f S", P.brkDist, P.brkTime); else snprintf(b, sizeof b, "--");
  valueCard(XR, 88, X1 - XR, 88, "LAST STOP", b, "", P.brkOk ? C_WHITE : C_DIM, F32);
  discCard(X0, 184, HW, Y1 - 184, "DISC TEMP FL", isOk(VB_BTFL), V.btFL);
  discCard(XR, 184, X1 - XR, Y1 - 184, "DISC TEMP FR", isOk(VB_BTFR), V.btFR);
}

// DYNAMICS: G-G diagram sized to its card (1.5 g = ring radius), trail clipped to the plot circle.
static void pgDynamics()
{
  char b[24];
  const int ch = Y1 - Y0;
  card(X0, Y0, HW, ch); cardLabel("G-G", X0, Y0);
  const int cx = X0 + HW / 2, cy = Y0 + 30 + (ch - 30) / 2, R = (HW - 28) / 2 < (ch - 46) / 2 ? (HW - 28) / 2 : (ch - 46) / 2;
  const float pxg = R / 1.5f;                                        // ring radius = 1.5 g
  fb.drawFastHLine(cx - R, cy, 2 * R + 1, C_TRACK); fb.drawFastVLine(cx, cy - R, 2 * R + 1, C_TRACK);
  for (int i = 1; i <= 3; i++) aaRing(cx, cy, (int)(pxg * 0.5f * i + 0.5f), i == 2 ? C_LINE : C_TRACK);
  txt("1G", cx + (int)(pxg * 0.71f) + 3, cy - (int)(pxg * 0.71f) - 13, F11, C_LABEL);
  auto clampG = [&](float gx, float gy, int &px, int &py) {
    const float m = sqrtf(gx * gx + gy * gy), k = m > 1.45f ? 1.45f / m : 1.0f;
    px = cx + (int)lroundf(gx * k * pxg); py = cy - (int)lroundf(gy * k * pxg);
  };
  for (int i = 0; i < GN; i++) {                                      // trail: oldest faint, newest bright
    const int idx = (gHead + i) % GN; const float fr = (float)i / GN; int px, py;
    clampG(gLatH[idx], gLongH[idx], px, py);
    aaCircle(px, py, fr > 0.7f ? 2 : 1, mix565(C_PANEL, C_CYAN, (uint8_t)(40 + fr * 170)));
  }
  const bool o = isOk(VB_IMU);
  if (o) { int px, py; clampG(V.gLat, V.gLong, px, py); aaCircle(px, py, 7, C_WHITE); aaRing(px, py, 9, C_CYAN); }

  card(XR, Y0, X1 - XR, 246);
  const int rx = XR + 12, rw = X1 - XR - 24;
  if (o) snprintf(b, sizeof b, "%+.2f G", V.gLat); else snprintf(b, sizeof b, "--");    statRow(rx, Y0 + 6, rw, "LATERAL", b, o ? C_WHITE : C_DIM);
  if (o) snprintf(b, sizeof b, "%+.2f G", V.gLong); else snprintf(b, sizeof b, "--");   statRow(rx, Y0 + 44, rw, "LONGITUDINAL", b, o ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%.2f G", peakG);                                               statRow(rx, Y0 + 82, rw, "PEAK", b, peakG > 0 ? C_AMBER : C_DIM);
  const bool rh = isOk(VB_RIDE);
  if (rh) snprintf(b, sizeof b, "%.1f MM", V.ride); else snprintf(b, sizeof b, "--");   statRow(rx, Y0 + 120, rw, "RIDE HEIGHT", b, rh ? C_WHITE : C_DIM);
  if (gV7Live) {
    // v7.3: the STM32 sends the FUSED speed (wheels + GPS + IMU), not single wheel speeds: show that and
    // its quality instead of two rows that could only ever read '--'
    const bool sp = isOk(VB_SPD), deg = gV7.fast.flags & VF_SPEED_DEGRADED;
    if (sp) snprintf(b, sizeof b, "%d KM/H", (int)lroundf(V.spdF)); else snprintf(b, sizeof b, "--");
    statRow(rx, Y0 + 158, rw, "SPEED", b, sp ? C_WHITE : C_DIM);
    statRow(rx, Y0 + 196, rw, "SPEED SOURCE", sp ? (deg ? "DEGRADED" : "FUSED") : "--", sp ? (deg ? C_AMBER : C_GREEN) : C_DIM);
  } else {
    const bool w1 = isOk(VB_WFL), w2 = isOk(VB_WFR);
    if (w1) snprintf(b, sizeof b, "%d KM/H", (int)V.wFL); else snprintf(b, sizeof b, "--");  statRow(rx, Y0 + 158, rw, "WHEEL FL", b, w1 ? C_WHITE : C_DIM);
    if (w2) snprintf(b, sizeof b, "%d KM/H", (int)V.wFR); else snprintf(b, sizeof b, "--");  statRow(rx, Y0 + 196, rw, "WHEEL FR", b, w2 ? C_WHITE : C_DIM);
  }
}

static void fmtClock(char *b, size_t n)     // local time from VEH_SLOW utc_hhmm (v7) or $TLM utc (v6)
{
  int hhmm = -1;
  if (gV7Live && gV7.slow.utc_hhmm != INV_U16) hhmm = gV7.slow.utc_hhmm;
  else if (gLink && gSnap.frame.gps.utc_hhmmss) hhmm = (int)(gSnap.frame.gps.utc_hhmmss / 100);
  if (hhmm < 0) { snprintf(b, n, "--"); return; }
  int m = (hhmm / 100) * 60 + hhmm % 100 + UI_TZ_OFFSET_MIN; m = ((m % 1440) + 1440) % 1440;
  snprintf(b, n, "%02d:%02d", m / 60, m % 60);
}

static void pgGps()
{
  char b[32];
  card(X0, Y0, HW, Y1 - Y0);
  const bool live = gLink || simEnabled;
  chip(X0 + 12, Y0 + 12, HW - 24, 52, !live ? "NO LINK" : (V.fix ? "GPS FIX" : "NO FIX"), !live ? C_PANEL2 : (V.fix ? C_GREEN : C_RED), !live ? C_DIM : C_INK);
  const int x = X0 + 12, w = HW - 24; const uint16_t vc = live ? C_WHITE : C_DIM;
  snprintf(b, sizeof b, "%d", V.sats);                                    statRow(x, 80, w, "SATELLITES", live ? b : "--", vc);
  if (V.hacc > 0) snprintf(b, sizeof b, "%.1f M", V.hacc); else snprintf(b, sizeof b, "--");
  statRow(x, 118, w, "ACCURACY", live ? b : "--", V.hacc > 0 ? (V.hacc < 2.5f ? C_GREEN : (V.hacc < 5 ? C_AMBER : C_RED)) : C_DIM);
  if (V.gpsHz > 0) snprintf(b, sizeof b, "%.1f HZ", V.gpsHz); else snprintf(b, sizeof b, "--");
  statRow(x, 156, w, "UPDATE RATE", live ? b : "--", V.gpsHz >= 9.5f ? C_GREEN : (V.gpsHz > 0 ? C_AMBER : C_DIM));
  snprintf(b, sizeof b, "%d KM/H", (int)(dispSpeed() + 0.5f));            statRow(x, 194, w, "SPEED", speedValid() ? b : "--", speedValid() ? C_WHITE : C_DIM);
  fmtClock(b, sizeof b);                                                  statRow(x, 232, w, "LOCAL TIME", b, b[0] != '-' ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%.0f M", V.alt);                                 statRow(x, 270, w, "ALTITUDE", (!gV7Live && live && V.fix) ? b : "--", (!gV7Live && live && V.fix) ? C_WHITE : C_DIM);

  card(XR, Y0, X1 - XR, Y1 - Y0);
  const int rx = XR + 12, rw = X1 - XR - 24;
  txt("LATITUDE", rx, Y0 + 14, F13, C_LABEL);
  snprintf(b, sizeof b, "%.6f", V.lat);  txtFit(V.fix ? b : "--", X1 - 12, Y0 + 64, rw, F32, V.fix ? C_WHITE : C_DIM, AL_R);
  txt("LONGITUDE", rx, Y0 + 82, F13, C_LABEL);
  snprintf(b, sizeof b, "%.6f", V.lon);  txtFit(V.fix ? b : "--", X1 - 12, Y0 + 132, rw, F32, V.fix ? C_WHITE : C_DIM, AL_R);
  const bool s7 = gV7Live && gV7.slowCnt;
  snprintf(b, sizeof b, "%u", s7 ? gV7.slow.session_no : 0);              statRow(rx, 156, rw, "SESSION", s7 ? b : "--", s7 ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%.1f KM", s7 ? gV7.slow.odo_m / 1000.0f : 0.0f); statRow(rx, 194, rw, "ODOMETER", s7 ? b : "--", s7 ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%u MM", s7 ? gV7.slow.wheel_circ_mm : 0);       statRow(rx, 232, rw, "TYRE CIRCUMF.", s7 ? b : "--", s7 ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%d KM/H", s7 ? (int)(gV7.slow.vmax_lap_x100 / 100) : 0); statRow(rx, 270, rw, "VMAX THIS LAP", s7 ? b : "--", s7 ? C_WHITE : C_DIM);
}

static void pill(int x, int y, int w, int h, const char *t, bool ok, bool known)
{
  const uint16_t c = !known ? C_DIM : (ok ? C_GREEN : C_RED);
  aaRRect(x, y, w, h, 6, C_PANEL2);
  aaCircle(x + 13, y + h / 2, 5, c);
  txtM(t, x + 25, y + h / 2, F13, known ? C_WHITE : C_DIM);
}

static void fmtUp(uint32_t s, char *b, size_t n)
{ snprintf(b, n, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60)); }

static void pgDaq(uint32_t now)
{
  char b[32];
  const bool have = gV7.daqCnt && msSince(now, gV7.daqMs) < 3000 && !simEnabled;
  const DaqDiagPkt &d = gV7.daq;
  card(X0, Y0, HW, Y1 - Y0);
  const char *ls = !have ? "NO DATA" : (d.link == 1 ? "DAQ ONLINE" : (d.link == 2 ? "DAQ LOST" : "NEVER SEEN"));
  chip(X0 + 12, Y0 + 12, HW - 24, 52, ls, !have ? C_PANEL2 : (d.link == 1 ? C_GREEN : C_RED), !have ? C_DIM : C_INK);
  const int x = X0 + 12, w = HW - 24; const uint16_t vc = have ? C_WHITE : C_DIM;
  snprintf(b, sizeof b, "%lu", (unsigned long)d.frames_ok);                      statRow(x, 80, w, "FRAMES OK", have ? b : "--", vc);
  snprintf(b, sizeof b, "%lu / %lu", (unsigned long)d.crc_err, (unsigned long)d.seq_gaps);
  statRow(x, 118, w, "CRC / GAPS", have ? b : "--", have && (d.crc_err || d.seq_gaps) ? C_AMBER : vc);
  snprintf(b, sizeof b, "%u / %u HZ", d.fast_hz, d.slow_hz);                     statRow(x, 156, w, "FAST / SLOW", have ? b : "--", vc);
  fmtUp(d.st.uptime_s, b, sizeof b);                                             statRow(x, 194, w, "DAQ UPTIME", have ? b : "--", vc);
  snprintf(b, sizeof b, "%u.%u", d.st.fw_major, d.st.fw_minor);                  statRow(x, 232, w, "DAQ FIRMWARE", have ? b : "--", vc);
  if (d.last_test_id) snprintf(b, sizeof b, "#%u %s", d.last_test_id, d.last_test_result == 0 ? "PASS" : "FAIL"); else snprintf(b, sizeof b, "--");
  statRow(x, 270, w, "LAST TEST", have ? b : "--", !have || !d.last_test_id ? C_DIM : (d.last_test_result == 0 ? C_GREEN : C_RED));

  card(XR, Y0, X1 - XR, 246); cardLabel("DAQ SENSORS", XR, Y0);
  static const char *const SN[11] = {"IMU", "I2C MUX", "TEMP 1", "TEMP 2", "RIDE HT", "TPS", "BPS FRONT", "BPS REAR", "WHEEL FL", "WHEEL FR", "RPM"};
  const int pw = (X1 - XR - 24 - GAP) / 2;
  for (int i = 0; i < 11; i++) {
    const int px = XR + 12 + (i % 2) * (pw + GAP), py = Y0 + 34 + (i / 2) * 34;
    pill(px, py, pw, 28, SN[i], (d.st.sensor_ok >> i) & 1, have);
  }
}

static void pgSystem(uint32_t now)
{
  char b[32]; (void)now;
  card(X0, Y0, HW, 246);
  const char *st = !V.sdOk ? "NO SD CARD" : (V.sdLog ? "RECORDING" : "SD READY");
  chip(X0 + 12, Y0 + 12, HW - 24, 52, st, !V.sdOk ? C_RED : (V.sdLog ? C_RED : C_GREEN), C_INK);
  const int x = X0 + 12, w = HW - 24;
  snprintf(b, sizeof b, "%lu", (unsigned long)V.rows);                    statRow(x, 80, w, "ROWS LOGGED", b, V.sdOk ? C_WHITE : C_DIM);
  const char *lk = simEnabled ? "SIM" : (gV7Live ? "STM32 V7" : (gLink ? "STM32 V6" : "LOST"));
  statRow(x, 118, w, "LINK", lk, simEnabled ? C_AMBER : (gLink ? C_GREEN : C_RED));
  snprintf(b, sizeof b, "%lu", (unsigned long)uartBaud());                statRow(x, 156, w, "LINK BAUD", b, C_WHITE);
  snprintf(b, sizeof b, "%lu / %lu", (unsigned long)gUiLines, (unsigned long)gUiBad); statRow(x, 194, w, "NAV OK / BAD", b, gUiBad ? C_AMBER : C_WHITE);

  card(XR, Y0, X1 - XR, 246); cardLabel("SENSORS", XR, Y0);
  static const struct { const char *n; uint32_t m; } items[12] = {
    {"RPM", VB_RPM}, {"THROTTLE", VB_TPS}, {"BRAKE", VB_BF}, {"WHEEL FL", VB_WFL}, {"GEAR", VB_GEAR}, {"BATTERY", VB_VBAT},
    {"COOLANT", VB_ECT}, {"SPEED", VB_SPD}, {"DISC FL", VB_BTFL}, {"DISC FR", VB_BTFR}, {"RIDE HT", VB_RIDE}, {"IMU", VB_IMU}};
  const int pw = (X1 - XR - 24 - GAP) / 2;
  for (int i = 0; i < 12; i++)
  {
    bool ok = isOk(items[i].m);
    // v7.3: v7 has no per-wheel speeds; wheel sensor health comes from the DAQ self-check (DAQ_DIAG bit 8 = FL)
    if (items[i].m == VB_WFL && gV7Live) ok = gV7.daqCnt && msSince(millis(), gV7.daqMs) < 3000 && (gV7.daq.st.sensor_ok & (1u << 8));
    pill(XR + 12 + (i % 2) * (pw + GAP), Y0 + 34 + (i / 2) * 34, pw, 28, items[i].n, ok, gLink || simEnabled);
  }
}

// =====================================================================================
// ===================== PIT: PIT SYNC / SD CARD / EVENTS ==============================
// =====================================================================================
static void fmtBytes(uint32_t b, char *o, size_t n)
{ if (b < 1048576UL) snprintf(o, n, "%.1f KB", b / 1024.0f); else snprintf(o, n, "%.2f MB", b / 1048576.0f); }

static void pgPitSync()
{
  const PitStatus p = pitSyncStatus(); char b[40];
  static const char *const nm[] = {"WI-FI OFF", "STARTING", "SYNC ACTIVE", "STOPPING", "SYNC FAILED"};
  const uint16_t cl[] = {C_PANEL2, C_AMBER, C_GREEN, C_AMBER, C_RED};
  const bool on = p.state == PIT_ACTIVE;
  card(X0, Y0, HW, 238);
  chip(X0 + 12, Y0 + 12, HW - 24, 52, nm[p.state], cl[p.state], p.state == PIT_IDLE ? C_LABEL : C_INK);
  const int x = X0 + 12, w = HW - 24;
  statRow(x, 80, w, "NETWORK", PIT_SSID, on ? C_WHITE : C_DIM);
  statRow(x, 118, w, "PASSWORD", PIT_PASS, on ? C_WHITE : C_DIM);
  statRow(x, 156, w, "ADDRESS", PIT_IP_STR, on ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%u", p.clients); statRow(x, 194, w, "CONNECTED", on ? b : "--", on ? (p.clients ? C_GREEN : C_WHITE) : C_DIM);

  card(XR, Y0, X1 - XR, 238); cardLabel("TRANSFER", XR, Y0);
  const PitXfer &t = p.xfer; const int rx = XR + 12, rw = X1 - XR - 24;
  txtFit(t.active ? t.name : (on ? "WAITING FOR APP" : "--"), rx, Y0 + 58, rw, F20, t.active ? C_WHITE : C_DIM);
  const float frac = t.total ? (float)t.done / t.total : 0;
  hbar(rx, Y0 + 68, rw, 12, t.active ? frac : 0, C_AMBER);
  snprintf(b, sizeof b, "%.0f", t.kbps);
  txt("SPEED", rx, Y0 + 104, F13, C_LABEL);
  txtFit(t.active ? b : "--", X1 - 12 - txtW("KB/S", F13) - 6, Y0 + 132, rw - txtW("KB/S", F13) - txtW("SPEED", F13) - 24, F40, t.active ? C_WHITE : C_DIM, AL_R);
  txt("KB/S", X1 - 12, Y0 + 119, F13, C_LABEL, AL_R);
  char d1[16], d2[16]; fmtBytes(t.done, d1, sizeof d1); fmtBytes(t.total, d2, sizeof d2); snprintf(b, sizeof b, "%s / %s", d1, d2);
  statRow(rx, Y0 + 142, rw, "DONE", t.active ? b : "--", t.active ? C_WHITE : C_DIM, F16);
  if (p.baud >= 1000000) snprintf(b, sizeof b, "%.1f MBAUD", p.baud / 1e6f); else snprintf(b, sizeof b, "%lu KBAUD", (unsigned long)(p.baud / 1000));
  statRow(rx, Y0 + 172, rw, "LINK", on ? b : "--", on ? (p.baud > MED_UART_BAUD ? C_GREEN : C_AMBER) : C_DIM, F16);
  snprintf(b, sizeof b, "%lu", (unsigned long)p.files); statRow(rx, Y0 + 202, rw, "FILES SENT", on ? b : "--", on ? C_WHITE : C_DIM, F16);
}

static void pgSd(uint32_t now)
{
  char b[32];
  const bool s7 = gV7Live && gV7.slowCnt; const DisplayFramePkt &f = gSnap.frame;
  const int st = s7 ? gV7.slow.sd_state : (gLink ? f.sd.state : -1);
  static const char *const sn[] = {"NO CARD", "INIT ERROR", "READY", "RECORDING", "PIT SYNC", "WRITE ERROR"};
  const uint16_t sc[] = {C_RED, C_RED, C_GREEN, C_RED, C_AMBER, C_RED};
  card(X0, Y0, HW, Y1 - Y0); cardLabel("DISPLAY PCB SD", X0, Y0);
  chip(X0 + 12, Y0 + 30, HW - 24, 52, st < 0 ? "NO LINK" : sn[st > 5 ? 5 : st], st < 0 ? C_PANEL2 : sc[st > 5 ? 5 : st], st < 0 ? C_DIM : C_INK);
  const int x = X0 + 12, w = HW - 24; const uint16_t vc = st >= 0 ? C_WHITE : C_DIM;
  snprintf(b, sizeof b, "%lu", (unsigned long)V.rows);                                         statRow(x, 98, w, "ROWS", st >= 0 ? b : "--", vc);
  // rows per second (1 s window)
  static uint32_t r0 = 0, t0 = 0; static float rps = 0;
  if ((uint32_t)(now - t0) >= 1000) { rps = t0 && V.rows >= r0 ? (V.rows - r0) * 1000.0f / (now - t0) : 0; r0 = V.rows; t0 = now; }
  snprintf(b, sizeof b, "%.0f /S", rps);                                                        statRow(x, 136, w, "LOG RATE", st >= 0 ? b : "--", V.sdLog ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%u MB", s7 ? gV7.slow.sd_free_mb : (unsigned)f.sd.free_mb);           statRow(x, 174, w, "FREE", st >= 0 ? b : "--", vc);
  snprintf(b, sizeof b, "%u", s7 ? gV7.slow.session_no : 0);                                    statRow(x, 212, w, "SESSION", s7 ? b : "--", s7 ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%u", f.sd.fatfs_err);                                                  statRow(x, 250, w, "FATFS ERROR", (!s7 && gLink) ? b : "--", (!s7 && gLink && f.sd.fatfs_err) ? C_RED : C_DIM);

  const bool dq = gV7.daqCnt && msSince(now, gV7.daqMs) < 3000 && !simEnabled; const DaqStatusPkt &ds = gV7.daq.st;
  card(XR, Y0, X1 - XR, Y1 - Y0); cardLabel("DAQ PCB SD", XR, Y0);
  static const char *const dn[] = {"NO CARD", "INIT ERROR", "READY", "RECORDING", "WRITE ERROR", "CARD FULL"};
  const uint16_t dc[] = {C_RED, C_RED, C_GREEN, C_RED, C_RED, C_AMBER};
  const int ds_ = ds.sd_state > 5 ? 5 : ds.sd_state;
  chip(XR + 12, Y0 + 30, X1 - XR - 24, 52, dq ? dn[ds_] : "NO DATA", dq ? dc[ds_] : C_PANEL2, dq ? C_INK : C_DIM);
  const int rx = XR + 12, rw = X1 - XR - 24;
  snprintf(b, sizeof b, "%u MB", ds.sd_free_mb);  statRow(rx, 98, rw, "FREE", dq ? b : "--", dq ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%u", ds.log_file_no);    statRow(rx, 136, rw, "LOG FILE", dq ? b : "--", dq ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%u", ds.loop_overruns);  statRow(rx, 174, rw, "LOOP OVERRUNS", dq ? b : "--", dq && ds.loop_overruns ? C_AMBER : (dq ? C_WHITE : C_DIM));
  snprintf(b, sizeof b, "%u", ds.tx_frames_dropped); statRow(rx, 212, rw, "TX DROPPED", dq ? b : "--", dq && ds.tx_frames_dropped ? C_AMBER : (dq ? C_WHITE : C_DIM));
}

static void pgEvents()
{
  const MedSnapshot &m = gSnap; char b[24];
  card(X0, Y0, CW_FULL, Y1 - Y0); cardLabel("EVENTS", X0, Y0);
  snprintf(b, sizeof b, "CRC ERR %lu", (unsigned long)m.espCrcErr); txt(b, X1 - 12, Y0 + 11, F13, m.espCrcErr ? C_AMBER : C_LABEL, AL_R);
  if (!m.eventCount) { txt("NO EVENTS", X0 + CW_FULL / 2, 150, F20, C_DIM, AL_C); return; }
  for (int i = 0; i < m.eventCount && i < 9; i++) {
    const MedEvent &e = m.events[i]; const int y = Y0 + 36 + i * 30;
    const uint16_t c = e.severity >= SEV_ERROR ? C_RED : (e.severity == SEV_WARN ? C_AMBER : C_CYAN);
    aaRRect(X0 + 12, y + 2, 4, 18, 2, c);
    fmtUp(e.ts_ms / 1000, b, sizeof b); txt(b, X0 + 26, y + 4, F13, C_LABEL);
    char msg[40]; strncpy(msg, e.msg, sizeof msg - 1); msg[sizeof msg - 1] = 0;
    txtFit(msg, X0 + 110, y + 20, CW_FULL - 110, F16, e.severity == SEV_INFO ? C_WHITE : c);
  }
}
