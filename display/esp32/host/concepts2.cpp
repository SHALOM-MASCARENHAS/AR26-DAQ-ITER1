// Concept 2 mockups: bigger GRAPHS layout, TinyML 2 s prediction, freeze + scrub, overlay, alarm bands + trend.
// Host only, NOT firmware. Real drawing primitives, real SIM data, real model output (trained on SIM laps).
#include "c2_base.inc"
#ifdef HAVE_MODEL
#include "pred_model.h"     // PM_NI, PM_NH, PM_NO, pm_w1[NI*NH], pm_b1[NH], pm_w2[NH*NO], pm_b2[NO], pm_sd[NO]
#endif

// ---------- ring access by time ----------
static float valAt(uint8_t p, uint32_t tq, bool *ok = nullptr)    // newest sample at or before tq
{
  const GDef &d = GDEF[p]; const GRing &r = gGr[d.src]; const int N = GP_N[d.src]; const int16_t *val = r.v + (size_t)d.slot * N;
  for (int k = 0; k < r.count; k++) { const int idx = (r.head - 1 - k + 2 * N) % N;
    if ((int32_t)(r.t[idx] - tq) <= 0) { if (ok) *ok = val[idx] != GP_INV; return val[idx] == GP_INV ? 0 : val[idx] / d.k; } }
  if (ok) *ok = false; return 0;
}
// model channels (normalised)
static const uint8_t MCH[6] = {GP_SPEED, GP_TPS, GP_BRAKE, GP_RPM, GP_GLAT, GP_GLONG};
static const float MSC[6] = {150, 100, 100, 12000, 1.5f, 1.5f};
static constexpr int NH_STEPS = 8;                                 // horizons 0.25 .. 2.0 s
struct Pred { float v[4][NH_STEPS], sd[4][NH_STEPS]; bool ok; };
static Pred predictAt(uint32_t tq)
{
  Pred P{}; P.ok = false;
#ifdef HAVE_MODEL
  float x[PM_NI]; int n = 0;
  for (int s = 9; s >= 0; s--) for (int c = 0; c < 6; c++) x[n++] = valAt(MCH[c], tq - s * 100) / MSC[c];
  float h[PM_NH];
  for (int j = 0; j < PM_NH; j++) { float a = pm_b1[j]; for (int i = 0; i < PM_NI; i++) a += x[i] * pm_w1[i * PM_NH + j]; h[j] = a > 0 ? a : 0; }
  for (int o = 0; o < PM_NO; o++) { float a = pm_b2[o]; for (int j = 0; j < PM_NH; j++) a += h[j] * pm_w2[j * PM_NO + o];
    const int c = o / NH_STEPS, k = o % NH_STEPS; const float cur = x[(9) * 6 + c];
    P.v[c][k] = (cur + a) * MSC[c]; P.sd[c][k] = pm_sd[o] * MSC[c]; }
  P.ok = true;
#else
  (void)tq;
#endif
  return P;
}
static int modelCh(uint8_t p) { for (int c = 0; c < 4; c++) if (MCH[c] == p) return c; return -1; }

// ---------- bigger layout ----------
static constexpr uint16_t C_PRED = RGB(190, 140, 255);           // one accent = "this is a forecast"
static constexpr float FUT_F = 0.75f;                               // future zone = right 25 % of the plot
static constexpr int NCH_H = 48, NPL_Y = Y0 + NCH_H + 6, NPL_H = Y1 - NPL_Y;   // chips 48, plot 62..312 (250 px)
static constexpr int NGUT = 44, NAX_H = 18;
static void chipN(int i, uint8_t p, const char *val, uint16_t vc, bool hl = false)
{
  const int w = GCH_W, x = X0 + i * GCH_DX, ww = i == 4 ? X1 - x : w;
  card(x, Y0, ww, NCH_H, hl ? mix565(C_PANEL, graphCol(i), 60) : C_PANEL);
  if (!p) { txtM("+ ADD", x + ww / 2, Y0 + NCH_H / 2, F13, C_DIM, AL_C); return; }
  fb.fillRect(x + 8, Y0 + 4, ww - 16, 3, graphCol(i));
  txt(GDEF[p].name, x + 9, Y0 + 11, F11, C_LABEL);
  txtFit(val, x + ww - 8, Y0 + NCH_H - 7, ww - 16, F20, vc, AL_R);
}
static void chipPred(int i, uint8_t p)                          // violet "arrow + value in 2 s" in the chip's name row
{
  const int c = modelCh(p); if (c < 0) return; const Pred P = predictAt(g_host_ms); if (!P.ok) return;
  const float now = valAt(p, g_host_ms), f = P.v[c][NH_STEPS - 1]; char t[12]; graphFmt(p, f, t, sizeof t);
  const int x = X0 + i * GCH_DX, ww = i == 4 ? X1 - x : GCH_W, r = x + ww - 8, cy = Y0 + 11 + capOf(F11) / 2;
  if (txtW(GDEF[p].name, F11) + txtW(t, F11) + 14 > ww - 16) return;
  const int tx1 = r - txtW(t, F11) - 3; const float d = f - now, eps = (GDEF[p].hi - GDEF[p].lo) * 0.02f;
  if (d > eps) aaTri(tx1 - 8, cy + 3, tx1, cy + 3, tx1 - 4, cy - 4, C_PRED);
  else if (d < -eps) aaTri(tx1 - 8, cy - 3, tx1, cy - 3, tx1 - 4, cy + 4, C_PRED);
  else fb.fillRect(tx1 - 8, cy - 1, 8, 3, C_PRED);
  txtM(t, r, cy, F11, C_PRED, AL_R);
}
static void chipAI(int i, const char *val)                      // AI badge chip
{
  const int x = X0 + i * GCH_DX, ww = i == 4 ? X1 - x : GCH_W;
  card(x, Y0, ww, NCH_H, mix565(C_PANEL, C_PRED, 40)); fb.fillRect(x + 8, Y0 + 4, ww - 16, 3, C_PRED);
  txt("AI PREDICT", x + 9, Y0 + 11, F11, C_PRED);
  txtFit(val, x + ww - 8, Y0 + NCH_H - 7, ww - 16, F20, C_WHITE, AL_R);
}
static void chipLive(int i, uint8_t p) { char b[12]; if (!p) { chipN(i, 0, "", 0); return; } bool ok; const float v = valAt(p, g_host_ms, &ok); if (ok) graphFmt(p, v, b, sizeof b); else strcpy(b, "--"); chipN(i, p, b, ok ? C_WHITE : C_DIM); chipPred(i, p); }

struct View { uint32_t win, fc, tNow, tCur; bool freeze, pred; };   // shown span: tNow-win .. tNow+fc
static float tx(const View &v, uint32_t t, int x, int w)       // past: linear; future (+fc) gets the right 20 % (2x zoom)
{
  if (!v.fc) return x + (float)((int32_t)(t - (v.tNow - v.win))) * (w - 1) / v.win;
  const float xn = x + FUT_F * (w - 1); const int32_t d = (int32_t)(t - v.tNow);
  return d <= 0 ? xn + d * (xn - x) / (float)v.win : xn + d * (x + w - 1 - xn) / (float)v.fc;
}
static void dashed(float x0, float y0, float x1, float y1, uint16_t c, float wid, float &ph)
{
  const float L = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)); if (L < 0.01f) return;
  for (float s = 0; s < L; ) { const float on = fmodf(ph, 8.0f) < 5.0f; const float step = fminf(on ? 5.0f - fmodf(ph, 8.0f) : 8.0f - fmodf(ph, 8.0f), L - s);
    if (on) aaLineF(x0 + (x1 - x0) * s / L, y0 + (y1 - y0) * s / L, x0 + (x1 - x0) * (s + step) / L, y0 + (y1 - y0) * (s + step) / L, wid, c);
    s += step; ph += step; }
}
// one lane: history (to tNow), cursor (freeze), prediction cone from tCur
static void laneN(const View &v, int slot, uint8_t p, int x, int y, int w, int h, float lo, float hi, bool gutter = true,
                  float thrA = 1e9f, float thrR = 1e9f, bool below = false)
{
  const uint16_t bg = mix565(C_PANEL, C_PANEL2, 120), col = graphCol(slot);
  fb.fillRect(x, y, w, h, bg);
  const int xn = (int)tx(v, v.tNow, x, w);
  const uint16_t fz = mix565(bg, C_PRED, 30);
  if (v.fc) {                                                                      // future zone: violet tint + diagonal hatch
    fb.fillRect(xn, y, x + w - xn, h, fz);
    fb.setClipRect(xn, y, x + w - xn, h);
    for (int k = -h; k < x + w - xn; k += 7) fb.drawLine(xn + k, y + h - 1, xn + k + h, y - 1, mix565(bg, C_PRED, 52));
    fb.clearClipRect();
  }
  for (int q = 1; q <= (int)(v.win / 5000); q++) { const int gx = (int)tx(v, v.tNow - q * 5000, x, w); if (gx > x) fb.drawFastVLine(gx, y, h, mix565(bg, C_LINE, 80)); }
  auto Y = [&](float val) { return y + h - 1 - clampf((val - lo) / (hi - lo), 0, 1) * (h - 1); };
  if (thrA < 1e8f) {                                                               // alarm bands
    const uint16_t ba = mix565(bg, C_AMBER, 38), br = mix565(bg, C_RED, 52);
    if (!below) { fb.fillRect(x, (int)Y(thrR), w, (int)(Y(thrA) - Y(thrR)), ba); fb.fillRect(x, y, w, (int)(Y(thrR) - y), br); }
    else { fb.fillRect(x, (int)Y(thrA), w, (int)(Y(thrR) - Y(thrA)), ba); fb.fillRect(x, (int)Y(thrR), w, (int)(y + h - Y(thrR)), br); }
    fb.drawFastHLine(x, (int)Y(thrA), w, C_AMBER); fb.drawFastHLine(x, (int)Y(thrR), w, C_RED);
  }
  fb.setClipRect(x, y, w, h);
  bool have = false; float px = 0, py = 0, pv = 0;
  forEach(p, v.win + 200, v.tNow, [&](uint32_t t, float val) {
    const float X = tx(v, t, x, w), Yy = Y(val);
    if (have && X - px >= 0.7f) { const float m = below ? fminf(val, pv) : fmaxf(val, pv);
      const uint16_t c = thrA > 1e8f ? col : (below ? (m <= thrR ? C_RED : (m <= thrA ? C_AMBER : col)) : (m >= thrR ? C_RED : (m >= thrA ? C_AMBER : col)));
      aaLineF(px + 0.5f, py + 0.5f, X + 0.5f, Yy + 0.5f, 1.6f, c); px = X; py = Yy; pv = val; }
    else if (!have) { px = X; py = Yy; pv = val; have = true; }
  });
  // prediction cone + dashed median from the cursor (live: now; frozen: the cursor time)
  const int c = modelCh(p);
  if (v.pred && c >= 0) {
    const Pred P = predictAt(v.tCur);
    if (P.ok) {
      const float x0 = tx(v, v.tCur, x, w), y0 = Y(valAt(p, v.tCur));
      float ux[NH_STEPS + 1], uy[NH_STEPS + 1], dy[NH_STEPS + 1]; ux[0] = x0; uy[0] = dy[0] = y0;
      for (int k = 0; k < NH_STEPS; k++) { ux[k + 1] = tx(v, v.tCur + (k + 1) * 250, x, w); uy[k + 1] = Y(P.v[c][k] + 1.5f * P.sd[c][k]); dy[k + 1] = Y(P.v[c][k] - 1.5f * P.sd[c][k]); }
      const uint16_t cone = mix565(v.fc ? fz : bg, C_PRED, 120);
      for (int k = 0; k < NH_STEPS; k++) aaQuad(ux[k], uy[k], ux[k + 1], uy[k + 1], ux[k + 1], dy[k + 1], ux[k], dy[k], cone);
      float ph = 0, lx = x0, ly = y0;
      for (int k = 0; k < NH_STEPS; k++) { const float nx = ux[k + 1], ny = Y(P.v[c][k]); dashed(lx, ly, nx, ny, C_WHITE, 2.0f, ph); lx = nx; ly = ny; }
      aaCircle((int)lx, (int)ly, 3, C_WHITE); aaRing((int)lx, (int)ly, 5, C_PRED);
      if (v.fc && h >= 30) {                                                       // predicted value at +2 s, as a violet tag
        char t[12]; graphFmt(p, P.v[c][NH_STEPS - 1], t, sizeof t);
        const int tw = txtW(t, F11) + 10, th = 15, tx0 = x + w - tw - 2;
        int ty = ly - y > h / 2 ? (int)ly - th - 7 : (int)ly + 7; ty = ty < y + 1 ? y + 1 : (ty > y + h - th - 1 ? y + h - th - 1 : ty);
        aaRRect(tx0, ty, tw, th, 4, C_PRED); txtM(t, tx0 + tw / 2, ty + th / 2, F11, C_INK, AL_C);
      }
    }
  }
  if (!v.freeze) aaCircle(xn, (int)Y(valAt(p, v.tNow)), 3, col);
  fb.drawFastVLine(xn, y, h, mix565(bg, C_WHITE, 70));                            // NOW line
  if (v.freeze) { const int cx = (int)tx(v, v.tCur, x, w); fb.fillRect(cx, y, 2, h, C_AMBER); }
  fb.clearClipRect();
  if (gutter) {
    fb.fillRect(X0 + 8, y, 3, h, col);
    char t[12]; graphTick(p, hi, hi - lo, t, sizeof t); txt(t, x - 6, y, F11, C_LABEL, AL_R);
    if (h >= 26) { graphTick(p, lo, hi - lo, t, sizeof t); txt(t, x - 6, y + h - capOf(F11), F11, C_LABEL, AL_R); }
  }
}
static void axisRow(const View &v, int x, int w, int y, const char *tagL, uint16_t tagCol, const char *tagR)
{
  for (int q = (int)(v.win / 5000); q >= 1; q--) { char b[8]; snprintf(b, sizeof b, "-%dS", q * 5); const int gx = (int)tx(v, v.tNow - q * 5000, x, w); if (gx - 12 > x) txtM(b, gx, y + NAX_H / 2, F11, C_DIM, AL_C); }
  const int xn = (int)tx(v, v.tNow, x, w);
  if (v.fc) { aaRRect(xn + 3, y + 1, x + w - xn - 3, NAX_H - 2, 4, C_PRED); txtM(tagR, xn + 3 + (x + w - xn - 3) / 2, y + NAX_H / 2, F11, C_INK, AL_C);
              const int nw = txtW("NOW", F11) + 10; aaRRect(xn - nw - 1, y + 1, nw, NAX_H - 2, 4, C_WHITE); txtM("NOW", xn - 1 - nw / 2, y + NAX_H / 2, F11, C_INK, AL_C); }
  else txtM("NOW", xn, y + NAX_H / 2, F11, C_WHITE, AL_C);
  aaRRect(X0 + 8, y + 1, NGUT - 4, NAX_H - 2, 4, tagCol); txtM(tagL, X0 + 8 + (NGUT - 4) / 2, y + NAX_H / 2, F11, C_INK, AL_C);
}
struct LaneSpec { uint8_t p; float lo, hi; };
static void plotN(const View &v, const LaneSpec *ls, int n, const char *tagL, uint16_t tagCol, const char *tagR)
{
  card(X0, NPL_Y, CW_FULL, NPL_H);
  const int x = X0 + 8 + NGUT, w = X1 - 8 - x, top = NPL_Y + 8, hh = NPL_H - 16 - NAX_H - 4;
  const int gap = n > 3 ? 4 : 6, lh = (hh - gap * (n - 1)) / n;
  for (int i = 0; i < n; i++) laneN(v, i, ls[i].p, x, top + i * (lh + gap), w, lh, ls[i].lo, ls[i].hi);
  if (v.fc) { const int xn = (int)tx(v, v.tNow, x, w); fb.fillRect(xn, top, 2, hh, C_WHITE); }
  axisRow(v, x, w, NPL_Y + NPL_H - 8 - NAX_H, tagL, tagCol, tagR);
}
static const LaneSpec L_RPM{GP_RPM, 0, 12000}, L_SPD{GP_SPEED, 0, 150}, L_TPS{GP_TPS, 0, 100}, L_BRK{GP_BRAKE, 0, 100}, L_GLAT{GP_GLAT, -1.5f, 1.5f};

// N1: live prediction on 4 traces
static void n1()
{
  frameStart(); const LaneSpec ls[4] = {L_RPM, L_SPD, L_TPS, L_BRK};
  for (int i = 0; i < 4; i++) chipLive(i, ls[i].p);
  chipAI(4, "2.0 S");
  View v{20000, 2000, g_host_ms, g_host_ms, false, true};
  plotN(v, ls, 4, "ROLL", C_SILVER, "AI  +2 S");
}
// N2: freeze + scrub; what the model predicted at the cursor vs what happened
static void n2()
{
  frameStart(); const LaneSpec ls[4] = {L_RPM, L_SPD, L_TPS, L_BRK};
  const uint32_t tq = g_host_ms - 4500;
  for (int i = 0; i < 4; i++) { char b[12]; graphFmt(ls[i].p, valAt(ls[i].p, tq), b, sizeof b); chipN(i, ls[i].p, b, C_AMBER); }
  { const int x = X0 + 4 * GCH_DX; card(x, Y0, X1 - x, NCH_H, C_RED); txtM("FROZEN", x + (X1 - x) / 2, Y0 + 15, F13, C_WHITE, AL_C); txtM("-4.5 S", x + (X1 - x) / 2, Y0 + 34, F16, C_WHITE, AL_C); }
  View v{12000, 0, g_host_ms, tq, true, true};
  plotN(v, ls, 4, "FREEZE", C_AMBER, "");
}
// N3: overlay (one axis, normalised) + prediction
static void n3()
{
  frameStart(); const LaneSpec ls[3] = {L_SPD, L_TPS, L_BRK};
  for (int i = 0; i < 3; i++) chipLive(i, ls[i].p); chipN(3, 0, "", 0); chipN(4, 0, "", 0);
  card(X0, NPL_Y, CW_FULL, NPL_H);
  View v{20000, 2000, g_host_ms, g_host_ms, false, true};
  const int x = X0 + 8 + NGUT, w = X1 - 8 - x, y = NPL_Y + 8, h = NPL_H - 16 - NAX_H - 4;
  // draw lane 0 with background, then the others over it without background (same box, own 0..100 % scale)
  laneN(v, 0, ls[0].p, x, y, w, h, ls[0].lo, ls[0].hi, false);
  for (int i = 1; i < 3; i++) {                                   // traces only
    fb.setClipRect(x, y, w, h); bool have = false; float px = 0, py = 0;
    forEach(ls[i].p, v.win + 200, v.tNow, [&](uint32_t t, float val) { const float X = tx(v, t, x, w), Yy = y + h - 1 - clampf((val - ls[i].lo) / (ls[i].hi - ls[i].lo), 0, 1) * (h - 1);
      if (have && X - px >= 0.7f) { aaLineF(px + .5f, py + .5f, X + .5f, Yy + .5f, 1.6f, graphCol(i)); px = X; py = Yy; } else if (!have) { px = X; py = Yy; have = true; } });
    const Pred P = predictAt(g_host_ms); const int c = modelCh(ls[i].p); float ph = 0, lx = tx(v, g_host_ms, x, w), ly = y + h - 1 - clampf(valAt(ls[i].p, g_host_ms) / ls[i].hi, 0, 1) * (h - 1);
    for (int k = 0; k < NH_STEPS && P.ok; k++) { const float nx = tx(v, g_host_ms + (k + 1) * 250, x, w), ny = y + h - 1 - clampf(P.v[c][k] / ls[i].hi, 0, 1) * (h - 1); dashed(lx, ly, nx, ny, mix565(graphCol(i), C_WHITE, 140), 2.0f, ph); lx = nx; ly = ny; }
    fb.clearClipRect();
  }
  txt("100%", x - 6, y, F11, C_LABEL, AL_R); txtM("50%", x - 6, y + h / 2, F11, C_LABEL, AL_R); txt("0", x - 6, y + h - 11, F11, C_LABEL, AL_R);
  axisRow(v, x, w, NPL_Y + NPL_H - 8 - NAX_H, "1 AXIS", C_SILVER, "AI  +2 S");
}
// N4: alarm bands + trend ETA (linear fit of the last 30 s, slow channels)
static void n4()
{
  frameStart();
  struct A { uint8_t p; float lo, hi, a, r; bool below; } as[4] = {{GP_BTFL, 100, 260, 200, 230, false}, {GP_BTFR, 100, 260, 200, 230, false}, {GP_ECT, 80, 100, 90, 94, false}, {GP_VBAT, 12, 15, 13.4f, 12.8f, true}};
  for (int i = 0; i < 4; i++) chipLive(i, as[i].p); chipN(4, 0, "", 0);
  card(X0, NPL_Y, CW_FULL, NPL_H);
  View v{60000, 0, g_host_ms, g_host_ms, false, false};
  const int x = X0 + 8 + NGUT, w = X1 - 8 - x, top = NPL_Y + 8, hh = NPL_H - 16 - NAX_H - 4, gap = 6, lh = (hh - 3 * gap) / 4;
  for (int i = 0; i < 4; i++) {
    const A &a = as[i]; const int y = top + i * (lh + gap);
    laneN(v, i, a.p, x, y, w, lh, a.lo, a.hi, true, a.a, a.r, a.below);
    // trend: least squares over 30 s -> time to the red limit
    double sx = 0, sy = 0, sxx = 0, sxy = 0; int n = 0;
    forEach(a.p, 30000, g_host_ms, [&](uint32_t t, float val) { const double tt = ((int32_t)(t - g_host_ms)) / 1000.0; sx += tt; sy += val; sxx += tt * tt; sxy += tt * val; n++; });
    const double sl = n > 2 ? (n * sxy - sx * sy) / (n * sxx - sx * sx) : 0, b0 = n ? (sy - sl * sx) / n : 0;
    char e[24]; const double eta = (a.r - b0) / sl;
    if ((!a.below && sl > 0.01) || (a.below && sl < -0.0005)) { if (eta > 0 && eta < 3600) snprintf(e, sizeof e, "RED IN %d:%02d", (int)eta / 60, (int)eta % 60); else strcpy(e, "STABLE"); } else strcpy(e, "STABLE");
    const bool warn = strncmp(e, "RED", 3) == 0; const int tw = txtW(e, F11) + 12;
    aaRRect(x + w - tw - 4, y + 3, tw, 15, 4, warn ? C_AMBER : mix565(C_PANEL, C_PANEL2, 230)); txtM(e, x + w - 10, y + 10, F11, warn ? C_INK : C_LABEL, AL_R);
  }
  axisRow(v, x, w, NPL_Y + NPL_H - 8 - NAX_H, "ROLL", C_SILVER, "");
}
// N5: 5 traces, markers on the axis, prediction on the model channels
static void n5()
{
  frameStart(); const LaneSpec ls[5] = {L_RPM, L_SPD, L_TPS, L_BRK, L_GLAT};
  for (int i = 0; i < 5; i++) chipLive(i, ls[i].p);
  View v{20000, 2000, g_host_ms, g_host_ms, false, true};
  plotN(v, ls, 5, "ROLL", C_SILVER, "AI  +2 S");
  const int x = X0 + 8 + NGUT, w = X1 - 8 - x, top = NPL_Y + 8, hh = NPL_H - 16 - NAX_H - 4;
  for (auto &s : gShifts) { if (g_host_ms - s.first > v.win) continue; const int mx = (int)tx(v, s.first, x, w);
    for (int yy = top; yy < top + hh; yy += 4) fb.drawFastVLine(mx, yy, 2, mix565(C_PANEL, C_WHITE, 90));
    char b[4]; snprintf(b, sizeof b, "%d", s.second); aaRRect(mx - 6, top, 12, 13, 3, C_PANEL2); txtM(b, mx, top + 6, F11, C_WHITE, AL_C); }
}

int main(int argc, char **argv)
{
  inputStart(); uiInputInit();
  fb.setColorDepth(16); fb.setPsram(false); fb.createSprite(SCR_W, SCR_H);
  gFbOk = true; gFbDouble = false;
  for (int m = 0; m < MD_COUNT; m++) { gModeScr[m] = 0; for (int i = 0; i < MODES[m].n; i++) { gPageMode[MODES[m].pg[i]] = (uint8_t)m; gPageScr[MODES[m].pg[i]] = (uint8_t)i; } }
  for (int i = 0; i < PG_COUNT; i++) nav.focus[i] = -1;
  gUiMtx = xSemaphoreCreateMutex(); gRespQ = xQueueCreate(2, sizeof(RespMsg)); gTxMutex = xSemaphoreCreateMutex();
  vehicleInit(); cfg = CFG_DEFAULT; themeApply();
  uiGoPage(PG_GRAPH, 1); nav.ring = false;
  setSource(true);
  if (argc > 1 && !strcmp(argv[1], "dump")) {                     // 50 Hz CSV for training
    FILE *f = fopen("/tmp/cc2/sim.csv", "w"); fprintf(f, "t,spd,tps,brk,rpm,glat,glong\n");
    logic(5000);
    for (int i = 0; i < 1500 * 50; i++) { logic(20); fprintf(f, "%u,%.2f,%.2f,%.2f,%.0f,%.3f,%.3f\n", g_host_ms, V.spdF, V.tps, V.brkF, V.rpm, V.gLat, V.gLong); }
    fclose(f); return 0;
  }
  logic(200000);
  while (!(lastFrac > 0.30f && lastFrac < 0.34f)) logic(20);     // a braking zone ahead: prediction has work to do
  struct C { const char *n; void (*f)(); } cs[] = {{"n1_predict", n1}, {"n2_freeze_check", n2}, {"n3_overlay_predict", n3}, {"n5_five_markers", n5}};
  for (auto &c : cs) { c.f(); savePng(c.n); }
  for (int g = 0; g < 200000; g++) { const float e0 = V.ect; logic(1000); if (V.ect > e0 + 0.15f && V.ect > 89.0f && V.ect < 90.5f) break; }   // coolant climbing
  n4(); savePng("n4_alarms_trend");
  return 0;
}
