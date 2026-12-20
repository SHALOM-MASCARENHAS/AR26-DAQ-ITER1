// =====================================================================================
// ============ v8.2/v8.3 DATA > GRAPHS: up to 5 selectable live traces =================
// =====================================================================================
// Layout: see p7b_gcore.inc (geometry). v8.3: 48 px chips and no bottom button row -> taller lanes
// (5 traces 36 px, 4 = 46, 3 = 62, 1 = 199), controls moved into the plot's axis row, gear-change markers.
// Controls: knob = walk the chips, the plot, MODE, WINDOW, AI. PUSH on a slot = edit (knob / UP / DOWN pick the
// parameter, used ones are skipped, OFF frees the slot). PUSH on the plot = FREEZE (knob / UP / DOWN move the
// cursor, PUSH again = live). Touch: tap a slot = next parameter, tap the plot = freeze / live, drag on the
// frozen plot = cursor, tap MODE / WINDOW / AI = next value. Saved in NVS (g9p0..4, g9win, g9mode, g9pred).
//
// Drawing (why it looks steady while it moves):
//  * Samples are put into 1-px time buckets on an ABSOLUTE time grid (bucket = t / ms-per-px). A bucket's shape
//    never changes once it is full, so the trace translates by exactly one pixel per bucket instead of
//    re-aliasing every frame (no shimmer). Dense data draws the min..max envelope of each column; sparse data
//    (5 Hz) draws straight AA segments between real samples.
//  * A gap (sensor invalid, link lost, paused by FREEZE) breaks the line, never bridged.
//  * ROLL: newest at the right edge of the history, history scrolls left. SWEEP: fixed positions, a cursor writes
//    left to right over the oldest data: ~10x less SPI traffic on this 18-bit SPI panel (no TE line).
//  * The page redraws at the fastest selected parameter's own update interval, or at the 1-px scroll step if
//    that is shorter, within 16..100 ms; frozen = 100 ms (input kicks an immediate redraw).
//  * AI prediction (p7b): a violet hatched FUTURE ZONE right of a white NOW line, the white dashed forecast with
//    a violet +-1.5 sd cone, a ring at +2 s and the value in a violet tag beside the lane. Violet is used for
//    nothing else, so it always means "forecast". No text is ever drawn over a trace (host harness checks it).
static constexpr int GSLOTS = 5;
static uint16_t graphCol(int slot)                                // fixed colour per slot (legend = trace)
{
  static constexpr uint16_t K[GSLOTS] = {RGB(0, 200, 255), RGB(0, 224, 96), RGB(255, 176, 0), RGB(236, 64, 214), RGB(225, 228, 235)};
  uint16_t c = K[slot % GSLOTS];
  if (slot == 4) c = C_WHITE;                                     // 5th = theme foreground (dark on DAYLIGHT)
  else if ((TH.bg >> 11) > 16) c = mix565(c, 0x0000, 90);         // light theme: deepen for contrast
  return c;
}
static int graphActive(uint8_t out[GSLOTS])                       // active slots in order
{
  int n = 0; for (int i = 0; i < GSLOTS; i++) if (cfg.gp[i] > GP_OFF && cfg.gp[i] < GP_COUNT) out[n++] = (uint8_t)i;
  return n;
}
// EVENT CONTEXT: next / previous parameter for a slot, skipping parameters other slots already show
static void graphSlotStep(int slot, int dir)
{
  if (slot < 0 || slot >= GSLOTS || !dir) return;
  int p = cfg.gp[slot];
  const int st = dir > 0 ? 1 : -1, n = dir > 0 ? dir : -dir;
  for (int k = 0; k < n; k++) {
    for (int guard = 0; guard < GP_COUNT; guard++) {
      p = (p + st + GP_COUNT) % GP_COUNT;
      bool used = false; for (int j = 0; j < GSLOTS; j++) used |= j != slot && p != GP_OFF && cfg.gp[j] == p;
      if (!used) break;
    }
  }
  if (p != cfg.gp[slot]) { cfg.gp[slot] = (uint8_t)p; prefsTouch(); }
}
static uint32_t graphPeriodMs(uint32_t now)                       // GRAPHS page frame period (see header)
{
  if (gGrFrz.on) return 100u;                                     // frozen: nothing moves (input redraws at once)
  uint8_t a[GSLOTS]; const int n = graphActive(a);
  float per = 100.0f;
  for (int i = 0; i < n; i++) {
    const GRing &r = gGr[GDEF[cfg.gp[a[i]]].src];
    if (graphHz(GDEF[cfg.gp[a[i]]].src, now) > 0 && r.perMs < per) per = r.perMs;
  }
  const float step = graphWinMs() / (float)graphHistW();          // ms per pixel of scroll / sweep
  if (n && step < per) per = step;
  return per < 16.0f ? 16u : (per > 100.0f ? 100u : (uint32_t)per);       // 16 ms = FRAME_MS (60 fps cap)
}

// ---- per-slot scale: fixed, or auto with "nice" steps; widens at once, narrows only after 2 s (no jumping) ----
struct GRange { uint8_t p; bool ok; float lo, hi; uint32_t narrowSince, gen; };
static GRange gRange[GSLOTS] = {};
static float niceStep(float x)
{
  if (x <= 0) return 1;
  const float e = powf(10.0f, floorf(log10f(x))), m = x / e;
  return (m <= 1 ? 1 : (m <= 2 ? 2 : (m <= 2.5f ? 2.5f : (m <= 5 ? 5 : 10)))) * e;
}
static void graphRange(int slot, uint8_t p, bool have, float mn, float mx, uint32_t now)
{
  const GDef &d = GDEF[p]; GRange &g = gRange[slot];
  if (g.p != p || g.gen != gGrGen) { g = GRange{p, false, d.lo, d.hi, 0, gGrGen}; }   // new parameter / history cleared
  if (d.rf & GR_FIX) { g.lo = d.lo; g.hi = d.hi; g.ok = true; return; }
  if (!have) { if (!g.ok) { g.lo = d.lo; g.hi = d.hi; } return; }
  if (d.rf & GR_ZERO) { if (mn > 0) mn = 0; }
  if (d.rf & GR_SYM) { const float m = fmaxf(fabsf(mn), fabsf(mx)); mn = -m; mx = m; }
  // target = the "nice" range of what is visible now
  const float st = niceStep(fmaxf(mx - mn, d.minSpan) / 4.0f);
  float lo = floorf(mn / st) * st, hi = ceilf(mx / st) * st;
  if (hi - lo < d.minSpan) { const float c = (lo + hi) * 0.5f; lo = c - d.minSpan * 0.5f; hi = lo + d.minSpan; lo = floorf(lo / st) * st; hi = ceilf(hi / st) * st; }
  if (d.rf & GR_ZERO) lo = 0;
  if (d.rf & GR_SYM) { const float m = fmaxf(fabsf(lo), fabsf(hi)); lo = -m; hi = m; }
  if (hi - lo < 1e-6f) hi = lo + 1;
  const bool out = !g.ok || mn < g.lo || mx > g.hi;               // data leaves the scale: widen now
  const bool narrower = (hi - lo) < 0.7f * (g.hi - g.lo);         // much tighter scale possible: wait 2 s first
  if (narrower && !out) { if (!g.narrowSince) g.narrowSince = now ? now : 1; } else g.narrowSince = 0;
  if (!out && !(narrower && msSince(now, g.narrowSince) >= 2000)) return;
  g.lo = lo; g.hi = hi; g.ok = true; g.narrowSince = 0;
}

static void graphFmt(uint8_t p, float v, char *b, size_t n)        // value text for chips
{
  if (p == GP_GEAR) { const int g = (int)lroundf(v); if (g <= 0) snprintf(b, n, "N"); else snprintf(b, n, "%d", g); return; }
  if (p == GP_DELTA) { snprintf(b, n, "%+.2f", v); return; }
  snprintf(b, n, "%.*f", GDEF[p].dec, v);
}
static void graphTick(uint8_t p, float v, float span, char *b, size_t n)   // scale label: short, decimals from the span
{
  const float a = fabsf(v);
  int dec = span < 2.0f ? 2 : (span < 20.0f ? 1 : 0); if (dec > GDEF[p].dec) dec = GDEF[p].dec;
  if (a >= 1000.0f) { if (fmodf(a, 1000.0f) < 0.5f) snprintf(b, n, "%.0fK", v / 1000.0f); else snprintf(b, n, "%.1fK", v / 1000.0f); }
  else snprintf(b, n, "%.*f", dec, v);
}

// one trace into lane (x, y, w, h). Returns false when the window holds no valid sample.
struct GLane { int x, y, w, h; };
static bool graphTrace(const GLane &L, int slot, uint8_t p, uint16_t col, uint32_t now, bool sweep, bool scan, float &mn, float &mx)
{
  const GDef &d = GDEF[p]; const GRing &r = gGr[d.src]; const int N = GP_N[d.src];
  const int16_t *val = r.v + (size_t)d.slot * N;
  const uint32_t win = graphWinMs();
  const double msPx = (double)win / L.w;
  const int64_t bNow = (int64_t)((double)now / msPx);
  const uint32_t gapMs = r.perMs > 0 ? (uint32_t)fmaxf(250.0f, r.perMs * 3.0f) : 250u;
  const int SWEEP_GAP = 10;                                       // px erased ahead of the sweep cursor
  int i0 = r.count;                                               // oldest sample needed (+1 older for the left edge)
  for (int k = 0; k < r.count; k++) {
    const int idx = (r.head - 1 - k + 2 * N) % N; const int32_t age = (int32_t)(now - r.t[idx]);
    if (age > (int32_t)win) { i0 = k + 1; break; }
  }
  if (i0 > r.count) i0 = r.count;
  if (scan) {                                                     // pass 1: min / max for the scale
    bool have = false; mn = 1e9f; mx = -1e9f;
    for (int k = i0 - 1; k >= 0; k--) {
      const int16_t q = val[(r.head - 1 - k + 2 * N) % N]; if (q == GP_INV) continue;
      const float v = q / d.k; have = true; if (v < mn) mn = v; if (v > mx) mx = v;
    }
    return have;
  }
  const GRange &g = gRange[slot];
  const float sy = (L.h - 1) / (g.hi - g.lo), yb = L.y + L.h - 1;
  auto Y = [&](int16_t q) { const float y = yb - (q / d.k - g.lo) * sy; return y < L.y ? (float)L.y : (y > yb ? yb : y); };
  fb.setClipRect(L.x, L.y, L.w, L.h);
  const AAClip K = aaClip();
  // column span [ya, yb] (pixel-row coordinates, centre = +0.5) with coverage-blended ends: a 1.2 px "Wu" stroke.
  // Dense data is drawn this way (one solid run + 2 blended pixels per column) instead of polygon AA lines:
  // same look, ~10x less CPU (5 x 50 Hz traces stay well under the frame budget).
  auto vspan = [&](int x, float ya, float yb2) {
    if (ya > yb2) { const float t = ya; ya = yb2; yb2 = t; }
    const float a = ya + 0.5f - 0.6f, e = yb2 + 0.5f + 0.6f; const int ia = (int)floorf(a), ie = (int)floorf(e);
    if (ia == ie) { aaPx(K, x, ia, col, e - a); AA_COUNT(1); return; }
    aaPx(K, x, ia, col, ia + 1 - a);
    if (ie - ia > 1 && x >= K.x0 && x < K.x1) { const uint16_t sc = sw16(col); for (int y = ia + 1 < K.y0 ? K.y0 : ia + 1; y < ie && y < K.y1; y++) K.buf[y * K.w + x] = sc; }
    aaPx(K, x, ie, col, e - ie); AA_COUNT(2);
  };
  bool any = false, prevOk = false; int pxi = 0; float py = 0; uint32_t pt = 0;
  bool bOpen = false; int64_t bb = 0; int16_t bMin = 0, bMax = 0, bFirst = 0, bLast = 0; uint32_t bT = 0, bT0 = 0;
  auto bx = [&](int64_t b) -> int {
    if (!sweep) return (int)(L.x + L.w - 1 - (bNow - b));
    return L.x + (int)(((b % L.w) + L.w) % L.w);
  };
  auto flush = [&]() {
    if (!bOpen) return;
    const int x = bx(bb); float lo = fminf(Y(bMin), Y(bMax)), hi = fmaxf(Y(bMin), Y(bMax));   // screen y: lo = top
    const bool join = prevOk && (uint32_t)(bT0 - pt) <= gapMs && (!sweep || x > pxi);
    if (join && x - pxi <= 1) { lo = fminf(lo, py); hi = fmaxf(hi, py); }          // neighbour column: one span
    else if (join) aaLineF(pxi + 0.5f, py + 0.5f, x + 0.5f, Y(bFirst) + 0.5f, 1.3f, col);   // sparse: AA segment
    vspan(x, lo, hi);
    prevOk = true; pxi = x; py = Y(bLast); pt = bT; bOpen = false;
  };
  for (int k = i0 - 1; k >= 0; k--) {
    const int idx = (r.head - 1 - k + 2 * N) % N; const uint32_t t = r.t[idx]; const int16_t q = val[idx];
    const int64_t b = (int64_t)((double)t / msPx);
    if (sweep && bNow - b > L.w - SWEEP_GAP) continue;            // overwritten by the sweep (and the erase gap)
    if (q == GP_INV) { flush(); prevOk = false; continue; }
    if (bOpen && b == bb) { if (q < bMin) bMin = q; if (q > bMax) bMax = q; bLast = q; bT = t; continue; }
    flush();
    bOpen = true; bb = b; bMin = bMax = bFirst = bLast = q; bT = bT0 = t; any = true;
  }
  flush();
  if (any && prevOk && msSince(now, pt) <= gapMs) aaCircle(pxi, (int)lroundf(py), 2, col);   // live end
  if (sweep) {                                                    // cursor
    const int cx = bx(bNow);
    fb.drawFastVLine(cx + 1 < L.x + L.w ? cx + 1 : cx, L.y, L.h, C_LINE);
  }
  fb.clearClipRect();
  return any;
}

// lanes inside (x, y, w, h); gutter = scale labels on the left (GRAPHS page), none on the compact ENGINE card
static void graphLanes(int x, int y, int w, int h, bool gutter, uint32_t now)
{
  uint8_t a[GSLOTS]; const int n = graphActive(a);
  const bool sweep = cfg.gmode == 1;
  const int gap = n > 3 ? 4 : 6, lh = n ? (h - gap * (n - 1)) / n : h;
  const int lx = gutter ? x + 44 : x, lw = gutter ? w - 44 : w;
  const uint16_t laneBg = TH.style == CS_LIGHT ? C_PANEL2 : mix565(C_PANEL, C_PANEL2, 120), grid = mix565(laneBg, C_LINE, 80);
  for (int i = 0; i < n; i++) {
    const int s = a[i]; const uint8_t p = cfg.gp[s]; const uint16_t col = graphCol(s);
    const GLane L{lx, y + i * (lh + gap), lw, lh};
    float mn = 0, mx = 0;
    const bool have = gGrOk && graphTrace(L, s, p, col, now, sweep, true, mn, mx);
    graphRange(s, p, have, mn, mx, now);
    fb.fillRect(L.x, L.y, L.w, L.h, laneBg);
    for (int q = 1; q < 4; q++) fb.drawFastVLine(L.x + L.w * q / 4, L.y, L.h, grid);   // window / 4 time grid
    const GRange &g = gRange[s];
    if (g.lo < 0 && g.hi > 0) fb.drawFastHLine(L.x, (int)lroundf(L.y + L.h - 1 - (0 - g.lo) * (L.h - 1) / (g.hi - g.lo)), L.w, C_LINE);   // zero line
    if (gutter) {
      fb.fillRect(x, L.y, 3, L.h, col);                             // slot colour = chip colour
      char t[12]; graphTick(p, g.hi, g.hi - g.lo, t, sizeof t); txt(t, lx - 6, L.y, F11, C_LABEL, AL_R);
      if (L.h >= 26) { graphTick(p, g.lo, g.hi - g.lo, t, sizeof t); txt(t, lx - 6, L.y + L.h - capOf(F11), F11, C_LABEL, AL_R); }
      if (L.h >= 60) {                                              // the parameter's own update rate, measured (1-2 lanes)
        const float hz = graphHz(GDEF[p].src, now);
        if (hz > 0) snprintf(t, sizeof t, "%dHZ", (int)lroundf(hz)); else strcpy(t, "--HZ");
        txtM(t, lx - 6, L.y + L.h / 2, F11, hz > 0 ? col : C_DIM, AL_R);
      }
    }
    if (!have) { txtM(gGrOk ? "NO DATA" : "NO MEMORY", L.x + L.w / 2, L.y + L.h / 2, L.h >= 30 ? F13 : F11, C_DIM, AL_C); continue; }
    zoneGfx(L.x, L.y, L.w, L.h);
    graphTrace(L, s, p, col, now, sweep, false, mn, mx);
  }
}


// =====================================================================================
// v8.3 GRAPHS page: chips, plot (gear strip, lanes, AI future zone, freeze cursor), axis row
// =====================================================================================
static bool graphLightBg() { return (TH.bg >> 11) > 16; }
static uint16_t graphPredCol() { return graphLightBg() ? RGB(104, 52, 196) : RGB(190, 140, 255); }   // forecast violet
static uint16_t graphPredInk() { return graphLightBg() ? RGB(255, 255, 255) : RGB(18, 10, 30); }      // text on it
static uint32_t graphTickMs() { static constexpr uint16_t T[4] = {2, 5, 10, 15}; return T[cfg.gwin < 4 ? cfg.gwin : 1] * 1000u; }

// label placement: a label is drawn only where it touches no other label (so texts can never overlap)
struct GBox { int16_t x, y, w, h; };
struct GPlace { uint8_t n; GBox b[24]; };
static bool graphPlace(GPlace &P, int x, int y, int w, int h, int pad)
{
  for (int i = 0; i < P.n; i++) {
    const GBox &b = P.b[i];
    if (x < b.x + b.w + pad && b.x < x + w + pad && y < b.y + b.h + pad && b.y < y + h + pad) return false;
  }
  if (P.n < 24) P.b[P.n++] = GBox{(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h};
  return true;
}
static void graphPill(int x, int y, int w, int h, const char *t, uint16_t fill, uint16_t fg)
{
  aaRRect(x, y, w, h, h / 2 < 6 ? h / 2 : 6, fill);
  txtM(t, x + w / 2, y + h / 2, F11, fg, AL_C);
}
static void graphDash(float x0, float y0, float x1, float y1, uint16_t c, float wd, float &ph)   // 5 on, 3 off
{
  const float L = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)); if (L < 0.01f) return;
  for (float s = 0; s < L;) {
    const float m = fmodf(ph, 8.0f); const bool on = m < 5.0f;
    const float st = fminf(on ? 5.0f - m : 8.0f - m, L - s);
    if (on) aaLineF(x0 + (x1 - x0) * s / L, y0 + (y1 - y0) * s / L, x0 + (x1 - x0) * (s + st) / L, y0 + (y1 - y0) * (s + st) / L, wd, c);
    s += st; ph += st;
  }
}

// gear changes (up or down into a gear > N) in the shown history, x on the same bucket grid as the traces
struct GMark { int16_t x; int8_t g; };
static int graphGearMarks(uint32_t tEnd, int hx, int hw, GMark *m, int maxN)
{
  const GDef &d = GDEF[GP_GEAR]; const GRing &r = gGr[d.src]; const int N = GP_N[d.src];
  if (!gGrOk || r.count < 2) return 0;
  const int16_t *val = r.v + (size_t)d.slot * N; const uint32_t win = graphWinMs();
  const double msPx = (double)win / hw; const int64_t bNow = (int64_t)((double)tEnd / msPx);
  int k0 = r.count - 1;                                           // oldest sample still needed (one before the window)
  for (int k = 0; k < r.count; k++) { const int32_t age = (int32_t)(tEnd - r.t[(r.head - 1 - k + 2 * N) % N]); if (age > (int32_t)win) { k0 = k; break; } }
  int n = 0; int16_t prev = GP_INV;
  for (int k = k0; k >= 0; k--) {
    const int i = (r.head - 1 - k + 2 * N) % N; const int32_t age = (int32_t)(tEnd - r.t[i]); const int16_t q = val[i];
    if (age < 0) break;
    if (age <= (int32_t)win && q != GP_INV && prev != GP_INV && q != prev && q > 0) {
      const int x = (int)(hx + hw - 1 - (bNow - (int64_t)((double)r.t[i] / msPx)));
      if (x >= hx && x < hx + hw) {
        if (n == maxN) { memmove(m, m + 1, sizeof(GMark) * (maxN - 1)); n--; }   // keep the newest
        m[n++] = GMark{(int16_t)x, (int8_t)q};
      }
    }
    prev = q;
  }
  return n;
}

static void graphPlot(uint32_t now)
{
  uint8_t a[GSLOTS]; const int n = graphActive(a);
  const bool frz = gGrFrz.on, fut = graphFut(), sweep = cfg.gmode == 1 && !frz;
  const uint32_t tEnd = frz ? gGrFrz.tF : now, tCur = tEnd - gGrFrz.off, win = graphWinMs();
  const int hx = GLX, hw = graphHistW(), gw = fut ? GHW_P + GFUT_W : GLW, xn = hx + hw - 1;
  const float msPx = (float)win / hw;
  const GPred &PF = frz ? gPredHold : gPredLive;
  const bool predF = fut && PF.ok, predC = frz && cfg.gpred && gPredCur.ok;
  const int cx = frz ? (int)lroundf(xn - gGrFrz.off / msPx) : -1;
  const uint16_t pc = graphPredCol(), laneBg = TH.style == CS_LIGHT ? C_PANEL2 : mix565(C_PANEL, C_PANEL2, 120);
  const uint16_t grid = mix565(laneBg, C_LINE, 80), fz = mix565(laneBg, pc, 34), hatch = mix565(laneBg, pc, 60), cone = mix565(fz, pc, 110);
  GMark gm[32]; const int ngm = sweep ? 0 : graphGearMarks(tEnd, hx, hw, gm, 32);
  const int gap = n > 3 ? 4 : 6, lh = (GLN_H - gap * (n - 1)) / n;
  for (int li = 0; li < n; li++) {
    const int s = a[li]; const uint8_t p = cfg.gp[s]; const uint16_t col = graphCol(s);
    const GLane L{hx, GLN_Y + li * (lh + gap), hw, lh};
    float mn = 0, mx = 0;
    const bool have = gGrOk && graphTrace(L, s, p, col, tEnd, sweep, true, mn, mx);
    graphRange(s, p, have, mn, mx, now);
    const GRange &g = gRange[s];
    auto Y = [&](float v) { const float y = L.y + L.h - 1 - (v - g.lo) * (L.h - 1) / (g.hi - g.lo); return y < L.y ? (float)L.y : (y > L.y + L.h - 1 ? (float)(L.y + L.h - 1) : y); };
    fb.fillRect(hx, L.y, gw, L.h, laneBg);
    if (fut) {                                                    // future zone: violet tint + diagonal hatch (screen-anchored)
      fb.fillRect(GFUT_X, L.y, GFUT_W, L.h, fz);
      fb.setClipRect(GFUT_X, L.y, GFUT_W, L.h);
      for (int c = ((GFUT_X + L.y) / 7) * 7; c < GFUT_X + GFUT_W + L.y + L.h; c += 7) fb.drawLine(c - (L.y + L.h - 1), L.y + L.h - 1, c - L.y, L.y, hatch);
      fb.clearClipRect();
    }
    if (sweep) for (int q = 1; q < 4; q++) fb.drawFastVLine(hx + hw * q / 4, L.y, L.h, grid);
    else for (uint32_t q = graphTickMs(); q < win; q += graphTickMs()) fb.drawFastVLine((int)lroundf(xn - q / msPx), L.y, L.h, grid);
    if (g.lo < 0 && g.hi > 0) fb.drawFastHLine(hx, (int)lroundf(Y(0)), gw, C_LINE);   // zero line
    for (int k = 0; k < ngm; k++) for (int yy = L.y + 1; yy < L.y + L.h - 1; yy += 4) fb.drawFastVLine(gm[k].x, yy, 2, mix565(laneBg, C_WHITE, 70));
    fb.fillRect(GIN_X, L.y, 3, L.h, col);                         // slot colour = chip colour
    char t[12]; graphTick(p, g.hi, g.hi - g.lo, t, sizeof t); txt(t, hx - 6, L.y, F11, C_LABEL, AL_R);
    if (L.h >= 26) { graphTick(p, g.lo, g.hi - g.lo, t, sizeof t); txt(t, hx - 6, L.y + L.h - capOf(F11), F11, C_LABEL, AL_R); }
    if (L.h >= 60) {                                              // the parameter's own update rate, measured (1-3 lanes)
      const float hz = graphHz(GDEF[p].src, now);
      if (hz > 0) snprintf(t, sizeof t, "%dHZ", (int)lroundf(hz)); else strcpy(t, "--HZ");
      txtM(t, hx - 6, L.y + L.h / 2, F11, hz > 0 ? col : C_DIM, AL_R);
    }
    if (fut && !frz) fb.fillRect(GFUT_X - 1, L.y, 2, L.h, C_WHITE);          // NOW line
    if (!have) { txtM(gGrOk ? "NO DATA" : "NO MEMORY", hx + hw / 2, L.y + L.h / 2, L.h >= 30 ? F13 : F11, C_DIM, AL_C); continue; }
    zoneGfx(hx, L.y, gw, L.h);                                    // the harness: no text may cross this
    graphTrace(L, s, p, col, tEnd, sweep, false, mn, mx);
    const int c = predCh(p);
    // forecast: cone + dashed median + end ring; xs = horizon x, P = which prediction
    auto forecast = [&](const GPred &P, float x0, float pxPerMs, int clipX, int clipW) {
      float ux[PR_H + 1], uy[PR_H + 1], dy[PR_H + 1]; ux[0] = x0; uy[0] = dy[0] = Y(P.v0[c]);
      for (int k = 0; k < PR_H; k++) {
        ux[k + 1] = x0 + (k + 1) * 250.0f * pxPerMs;
        uy[k + 1] = Y(P.v[c][k] + 1.5f * P.sd[c][k]); dy[k + 1] = Y(P.v[c][k] - 1.5f * P.sd[c][k]);
      }
      fb.setClipRect(clipX, L.y, clipW, L.h);
      for (int k = 0; k < PR_H; k++) aaQuad(ux[k], uy[k], ux[k + 1], uy[k + 1], ux[k + 1], dy[k + 1], ux[k], dy[k], cone);
      float ph = 0, lx = ux[0], ly = uy[0];
      for (int k = 0; k < PR_H; k++) { const float nx = ux[k + 1], ny = Y(P.v[c][k]); graphDash(lx, ly, nx, ny, C_WHITE, 2.0f, ph); lx = nx; ly = ny; }
      if (lx < clipX + clipW) { aaCircle((int)lroundf(lx), (int)lroundf(ly), 3, C_WHITE); aaRing((int)lroundf(lx), (int)lroundf(ly), 5, pc); }
      fb.clearClipRect();
      return ly;
    };
    if (c >= 0 && predF) {
      const float ye = forecast(PF, (float)(GFUT_X - 1), (GFUT_W - 7) / 2000.0f, GFUT_X - 1, GFUT_W + 1);
      char v[12]; graphFmt(p, PF.v[c][PR_H - 1], v, sizeof v);     // value at +2 s: violet tag beside the lane
      const int tw = txtW(v, F11) + 10, th = 15;
      if (tw <= GTAG_W - 3 && L.h >= th) {
        int ty = (int)lroundf(ye) - th / 2; if (ty < L.y) ty = L.y; if (ty > L.y + L.h - th) ty = L.y + L.h - th;
        graphPill(GIN_R - tw, ty, tw, th, v, pc, graphPredInk());
      }
    }
    if (frz) {                                                    // cursor: what the model said there vs what happened
      if (c >= 0 && predC) forecast(gPredCur, (float)cx, 1.0f / msPx, hx, hw);
      fb.fillRect(cx, L.y, 2, L.h, C_AMBER);
      float v; if (graphValAt(p, tCur, v)) aaCircle(cx, (int)lroundf(Y(v)), 3, C_AMBER);
    }
  }
  // gear numbers in the strip above the lanes (newest first; one that would touch another is left out)
  GPlace P{};
  for (int k = ngm - 1; k >= 0; k--) {
    char t[6]; snprintf(t, sizeof t, "%d", (int)gm[k].g);
    const int w = txtW(t, F11) + 10, x = gm[k].x - w / 2;
    if (x < hx || x + w > hx + hw || !graphPlace(P, x, GGR_Y, w, GGR_H, 3)) continue;
    graphPill(x, GGR_Y, w, GGR_H, t, C_PANEL2, C_WHITE);
  }
}

// axis row: MODE, WINDOW, time labels, NOW / cursor, AI. Pills first, then time labels where they fit.
static void graphAxis(uint32_t now)
{
  const bool frz = gGrFrz.on, fut = graphFut(), sweep = cfg.gmode == 1 && !frz;
  const int hw = graphHistW(), xn = GLX + hw - 1; const uint32_t win = graphWinMs(); const float msPx = (float)win / hw;
  const int y = GAX_Y, h = GAX_H, cy = y + h / 2; const uint16_t pc = graphPredCol();
  GPlace P{}; char b[20];
  auto prs = [&](int wi, uint16_t c) { return gPressIdx == wi ? mix565(c, C_WHITE, 60) : c; };
  // MODE (widget 6)
  const char *mt = frz ? (txtW("FROZEN", F11) <= R_GMODE.w - 6 ? "FROZEN" : "HOLD") : (cfg.gmode ? "SWEEP" : "ROLL");
  graphPill(R_GMODE.x, y, R_GMODE.w, h, mt, prs(6, frz ? C_AMBER : C_PANEL2), frz ? C_INK : C_WHITE);
  graphPlace(P, R_GMODE.x, y, R_GMODE.w, h, 0);
  // WINDOW (widget 7)
  snprintf(b, sizeof b, "%u S", (unsigned)(win / 1000u));
  graphPill(R_GWIN.x, y, R_GWIN.w, h, b, prs(7, C_PANEL2), C_WHITE); graphPlace(P, R_GWIN.x, y, R_GWIN.w, h, 0);
  // AI (widget 8)
  const GPred &PF = frz ? gPredHold : gPredLive;
  if (!cfg.gpred) graphPill(R_GPRED.x, y, R_GPRED.w, h, "AI OFF", prs(8, C_PANEL2), C_LABEL);
  else if (cfg.gmode == 1 && !frz) graphPill(R_GPRED.x, y, R_GPRED.w, h, "AI: ROLL ONLY", prs(8, C_PANEL2), C_LABEL);
  else if (fut && !PF.ok) graphPill(R_GPRED.x, y, R_GPRED.w, h, "AI: NO DATA", prs(8, mix565(C_PANEL, pc, 70)), C_WHITE);
  else graphPill(R_GPRED.x, y, R_GPRED.w, h, "AI  +2 S", prs(8, pc), graphPredInk());
  graphPlace(P, R_GPRED.x, y, R_GPRED.w, h, 0);
  if (fut && !frz) {                                              // NOW, just left of the NOW line
    const int w = txtW("NOW", F11) + 12;
    graphPill(GFUT_X - 3 - w, y + 2, w, h - 4, "NOW", C_WHITE, C_BG);   // fg pill, bg text: every theme graphPlace(P, GFUT_X - 3 - w, y, w, h, 0);
  }
  if (frz) {                                                      // cursor time, below the cursor (clamped between the pills)
    const int cx = (int)lroundf(xn - gGrFrz.off / msPx);
    snprintf(b, sizeof b, "-%u.%uS", (unsigned)(gGrFrz.off / 1000u), (unsigned)(gGrFrz.off / 100u % 10u));
    const int w = txtW(b, F11) + 12, lo = R_GWIN.x + R_GWIN.w + 3, hi = GFUT_X - 3 - w;
    int x = cx - w / 2; if (x > hi) x = hi; if (x < lo) x = lo;
    graphPill(x, y + 2, w, h - 4, b, C_AMBER, C_INK); graphPlace(P, x, y, w, h, 0);
  }
  if (!sweep)                                                     // time labels at the grid lines
    for (uint32_t q = graphTickMs(); q < win; q += graphTickMs()) {
      snprintf(b, sizeof b, "-%uS", (unsigned)(q / 1000u));
      const int w = txtW(b, F11), x = (int)lroundf(xn - q / msPx) - w / 2;
      if (x < GLX || x + w > GFUT_X - 3 || !graphPlace(P, x, y, w, h, 4)) continue;
      txtM(b, x, cy, F11, C_DIM);
    }
  (void)now;
}

static void graphChip(int i, uint32_t now)
{
  const Rect r = GCHIP_R(i); const uint8_t p = cfg.gp[i];
  const bool edit = nav.edit && nav.focus[PG_GRAPH] == i, pr = gPressIdx == i, frz = gGrFrz.on;
  const uint16_t col = graphCol(i);
  uint16_t fill = edit ? mix565(C_PANEL, col, 70) : C_PANEL; if (pr) fill = mix565(fill, C_WHITE, 50);
  card(r.x, r.y, r.w, r.h, fill);
  if (p == GP_OFF || p >= GP_COUNT) { txtM("+ ADD", r.x + r.w / 2, r.y + r.h / 2 + 1, F16, edit ? C_WHITE : C_DIM, AL_C); return; }
  const GDef &d = GDEF[p];
  fb.fillRect(r.x + 9, r.y + 4, r.w - 18, edit ? 4 : 3, col);
  if (pr && gSlotHoldMs) {                                        // v8.3.1: press-and-hold progress (full = cleared)
    const float f = fminf(1.0f, msSince(now, gSlotHoldMs) / (float)GSLOT_HOLD_MS); const int bw = (int)((r.w - 18) * f);
    if (bw > 0) { fb.fillRect(r.x + 9, r.y + r.h - 4, bw, 2, C_AMBER); zoneGfx(r.x + 9, r.y + r.h - 4, bw, 2); }
  }
  const int nx = r.x + 9, rr = r.x + r.w - 9, ny = r.y + 11, yb = r.y + r.h - 6;
  const int nw = txt(d.name, nx, ny, F11, edit ? C_WHITE : C_LABEL);
  // value: live, or at the cursor when frozen (amber = "this is the frozen moment, not now")
  char b[12]; bool ok; float v = 0;
  if (frz) ok = graphValAt(p, gGrFrz.tF - gGrFrz.off, v);
  else { const int16_t q = graphNow(p); ok = q != GP_INV; v = ok ? q / d.k : 0; }
  if (ok) graphFmt(p, v, b, sizeof b); else strcpy(b, "--");
  char wc[12]; graphFmt(p, d.hi, wc, sizeof wc);                  // widest normal value: layout does not jump
  // name row, right: violet trend arrow = where the model says this goes in 2 s (the number is in the lane tag;
  // name + arrow + number do not fit 87 px at a readable size without touching, so the number is not repeated here)
  const int c = predCh(p); const GPred &P = frz ? gPredCur : gPredLive;
  bool nameRowUsed = false;
  if (cfg.gpred && c >= 0 && P.ok && ok && (frz || graphFut()) && nw + 6 + 8 <= rr - nx) {
    const uint16_t pc = graphPredCol(); const int ax = rr - 8, acy = ny + capOf(F11) / 2;
    zoneGfx(ax, acy - 5, 9, 11);                                  // harness: no text may touch the arrow
    const float dv = P.v[c][PR_H - 1] - v, eps = (d.hi - d.lo) * 0.02f;
    if (dv > eps) aaTri(ax, acy + 4, ax + 8, acy + 4, ax + 4, acy - 5, pc);
    else if (dv < -eps) aaTri(ax, acy - 4, ax + 8, acy - 4, ax + 4, acy + 5, pc);
    else fb.fillRect(ax, acy - 1, 8, 3, pc);
    nameRowUsed = true;
  }
  const int uw = d.unit[0] ? txtW(d.unit, F11) + 4 : 0, room = rr - nx;
  const int vw = txtW(b, F20) > txtW(wc, F20) ? txtW(b, F20) : txtW(wc, F20);
  const uint16_t vc = !ok ? C_DIM : (frz ? C_AMBER : C_WHITE);
  if (uw && ok && vw + uw <= room) {                              // unit beside the value
    txt(d.unit, rr, yb - capOf(F11), F11, C_LABEL, AL_R);
    txtFit(b, rr - uw, yb, room - uw, F20, vc, AL_R);
  } else {
    if (uw && !nameRowUsed && nw + 6 + uw <= room) txt(d.unit, rr, ny, F11, C_LABEL, AL_R);
    txtFit(b, rr, yb, room, F20, vc, AL_R);
  }
  (void)now;
}

static void pgGraph(uint32_t now)
{
  graphPredTick(now);
  for (int i = 0; i < GSLOTS; i++) graphChip(i, now);
  card(X0, GPL_Y, CW_FULL, GPL_H);
  uint8_t a[GSLOTS];
  if (!graphActive(a)) {
    txtM("NO PARAMETERS", X0 + CW_FULL / 2, GLN_Y + GLN_H / 2 - 14, F25, C_DIM, AL_C);
    txtM("PUSH A SLOT, TURN TO PICK", X0 + CW_FULL / 2, GLN_Y + GLN_H / 2 + 22, F16, C_LABEL, AL_C);
  } else graphPlot(now);
  graphAxis(now);
}

// ENGINE: the old fixed "LAST 45 S" RPM/THROTTLE/SPEED graph is now the same selectable graph (compact)
static void graphEngineCard(int x, int y, int w, int h, uint32_t now)
{
  card(x, y, w, h);
  char b[16]; snprintf(b, sizeof b, "LAST %u S", (unsigned)GWIN_S[cfg.gwin < 4 ? cfg.gwin : 1]); cardLabel(b, x, y);
  uint8_t a[GSLOTS]; const int n = graphActive(a);
  int lx = x + w - 12;
  for (int i = n - 1; i >= 0; i--) {
    const char *nm = GDEF[cfg.gp[a[i]]].name;
    if (lx - txtW(nm, F13) < x + 12 + txtW(b, F13) + 12) break;   // legend never runs into the title
    lx -= txt(nm, lx, y + 11, F13, graphCol(a[i]), AL_R) + 12;
  }
  if (!n) { txtM("PICK PARAMETERS ON DATA > GRAPHS", x + w / 2, y + 34 + (h - 34) / 2, F13, C_DIM, AL_C); return; }
  graphLanes(x + 12, y + 34, w - 24, h - 34 - 10, false, now);
}
