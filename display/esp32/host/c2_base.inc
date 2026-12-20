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

