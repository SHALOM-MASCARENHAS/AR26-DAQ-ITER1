// Host test harness for the v7 display sketch.
// Compiles the REAL DISPLAYCODE.ino with -DHOST_PREVIEW (LovyanGFX sprite on Linux, FreeRTOS/Arduino stubs) and:
//  1. renders every screen in four data scenarios (v7 normal, v7 extreme, no data, v6 legacy / sim) to PNG;
//  2. checks each frame's layout: every text inside the screen and inside a card, no two texts overlapping,
//     no glyph missing from the chosen font size;
//  3. measures redraw load: 16x16 tiles that change between two frames 40 ms apart -> SPI ms at 40 MHz;
//  4. checks the navigation model (modes, screens, focus, confirm, home) and the binary link parser.
#include "../DISPLAYCODE/DISPLAYCODE.ino"
#include <string>
#include <vector>

uint32_t g_host_ms = 1000; HostSerial Serial, Serial1; HostESP ESP;
extern PitStatus gPitHost;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

// ---------------- layout recorder ----------------
struct TRec { std::string s; int x, y, w, h; int cx, cy, cw, ch; };
struct CRec { int x, y, w, h; };
static std::vector<TRec> gT; static std::vector<CRec> gC, gG; static bool gRec = false;
void hostGfx(int x, int y, int w, int h) { if (gRec) gG.push_back({x, y, w, h}); }
void hostText(const char *s, int x, int y, int w, int h)
{
  if (!gRec) return;
  int32_t cx, cy, cw, ch; fb.getClipRect(&cx, &cy, &cw, &ch);
  gT.push_back({s, x, y, w, h, (int)cx, (int)cy, (int)cw, (int)ch});
}
void hostCard(int x, int y, int w, int h) { if (gRec) gC.push_back({x, y, w, h}); }

static void savePng(const std::string &name)
{
  const uint8_t *b = (const uint8_t *)fb.getBuffer();
  std::string path = "/tmp/v8esp/host/out/" + name + ".ppm";
  FILE *f = fopen(path.c_str(), "wb"); fprintf(f, "P6\n%d %d\n255\n", SCR_W, SCR_H);
  for (int i = 0; i < SCR_W * SCR_H; i++) {
    const uint16_t v = (uint16_t)((b[2 * i] << 8) | b[2 * i + 1]);
    const uint8_t rgb[3] = {(uint8_t)(((v >> 11) & 31) * 255 / 31), (uint8_t)(((v >> 5) & 63) * 255 / 63), (uint8_t)((v & 31) * 255 / 31)};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}

// ---------------- time / logic / render ----------------
static void logic(uint32_t ms)                    // logic task at 5 ms steps, model at 16 ms (as on the device)
{
  static uint32_t lastSim = g_host_ms;
  for (uint32_t t = 0; t < ms; t += 5) {
    g_host_ms += 5;
    medApplyToVehicle();
    Ev e; while (inputPoll(e)) uiHandle(e);
    UiCmd c; while (uiCmdPoll(c)) uiCommand(c, g_host_ms);
    uiService(g_host_ms);
    const uint32_t el = g_host_ms - lastSim;
    if (el >= 16) { const float dt = el > 100 ? 0.1f : el * 0.001f; lastSim = g_host_ms; vehicleTick(dt); timingUpdate(g_host_ms, dt); historyUpdate(g_host_ms, dt); }
  }
}
static void render() { int a, b; uiRenderLocked(g_host_ms, a, b); }

// ---------------- tile diff (redraw load) ----------------
static uint32_t tileHashes[FB_TY][FB_TX];
static void hashTiles(uint32_t out[FB_TY][FB_TX]) { const uint16_t *b = (const uint16_t *)fb.getBuffer(); for (int y = 0; y < FB_TY; y++) for (int x = 0; x < FB_TX; x++) out[y][x] = tileHash(b, x, y); }
static int dirtyTiles()
{
  uint32_t now_[FB_TY][FB_TX]; hashTiles(now_); int n = 0;
  for (int y = 0; y < FB_TY; y++) for (int x = 0; x < FB_TX; x++) n += now_[y][x] != tileHashes[y][x];
  return n;
}
static float spiMs(int tiles) { return tiles * 256.0f * 24.0f / 40e6f * 1000.0f; }   // 18-bit pixels as 3 bytes at 40 MHz

// ---------------- layout checks on one frame ----------------
static bool inside(const TRec &t, const CRec &c, int m) { return t.x >= c.x + m && t.y >= c.y + m && t.x + t.w <= c.x + c.w - m && t.y + t.h <= c.y + c.h - m; }
static void layoutCheck(const std::string &tag)
{
  // fully visible texts only (rows half scrolled out of the SETTINGS view are clipped by design)
  std::vector<const TRec *> vis;
  for (const TRec &t : gT) {
    if (!t.s.size()) continue;
    const bool inClip = t.x >= t.cx && t.y >= t.cy && t.x + t.w <= t.cx + t.cw && t.y + t.h <= t.cy + t.ch;
    const bool outClip = t.x + t.w <= t.cx || t.x >= t.cx + t.cw || t.y + t.h <= t.cy || t.y >= t.cy + t.ch;
    if (outClip) continue;
    vis.push_back(&t);
    CHECK(t.x >= EDGE_W + 2 && t.y >= 0 && t.x + t.w <= SCR_W && t.y + t.h <= SCR_H, "%s: text '%s' off screen (%d,%d %dx%d)", tag.c_str(), t.s.c_str(), t.x, t.y, t.w, t.h);
    (void)inClip;
    bool in = false; for (const CRec &c : gC) if (inside(t, c, 2)) { in = true; break; }
    CHECK(in, "%s: text '%s' not inside a card (%d,%d %dx%d)", tag.c_str(), t.s.c_str(), t.x, t.y, t.w, t.h);
    for (const CRec &g : gG) {                              // v7.1: no bar / graphic through a text
      const int ox = std::min(t.x + t.w, g.x + g.w) - std::max(t.x, g.x), oy = std::min(t.y + t.h, g.y + g.h) - std::max(t.y, g.y);
      CHECK(!(ox > 0 && oy > 0), "%s: text '%s' crosses a bar/graphic at (%d,%d %dx%d)", tag.c_str(), t.s.c_str(), g.x, g.y, g.w, g.h);
    }
  }
  // v7.1: nothing is drawn outside the cards / bars (catches plots and markers spilling out). The focus
  // ring sits 4 px around a widget, so cards are inflated by 5 px; the mode edge bar is allowed.
  {
    const uint16_t *b = (const uint16_t *)fb.getBuffer(); int stray = 0, sx = -1, sy = -1;
    const uint16_t bgRaw = (uint16_t)((C_BG >> 8) | (C_BG << 8));   // sprite holds RGB565 byte-swapped (SPI order)
    for (int y = 0; y < SCR_H; y++)
      for (int x = EDGE_W + 3; x < SCR_W; x++) {
        if (b[y * SCR_W + x] == bgRaw) continue;
        bool ok = false;
        for (const CRec &c : gC) if (x >= c.x - 5 && x < c.x + c.w + 5 && y >= c.y - 5 && y < c.y + c.h + 5) { ok = true; break; }
        if (!ok) for (const CRec &c : gG) if (x >= c.x && x < c.x + c.w && y >= c.y && y < c.y + c.h) { ok = true; break; }
        if (!ok) { if (!stray) { sx = x; sy = y; } stray++; }
      }
    CHECK(stray == 0, "%s: %d px drawn outside any card (first at %d,%d)", tag.c_str(), stray, sx, sy);
  }
  for (size_t i = 0; i < vis.size(); i++)
    for (size_t j = i + 1; j < vis.size(); j++) {
      const TRec &a = *vis[i], &b = *vis[j];
      const int ox = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x), oy = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
      CHECK(!(ox > 1 && oy > 1), "%s: text '%s' overlaps '%s'", tag.c_str(), a.s.c_str(), b.s.c_str());
    }
}
static void shot(const std::string &tag, bool check = true)
{
  gRec = true; gT.clear(); gC.clear(); gG.clear(); gGlyphMiss = 0;
  render();
  gRec = false;
  if (check) {
    layoutCheck(tag);
    CHECK(gGlyphMiss == 0, "%s: %u glyph(s) drawn from a smaller size", tag.c_str(), (unsigned)gGlyphMiss);
  }
  savePng(tag);
}

// ---------------- link injection (through the real parser) ----------------
static void sendFrame(uint8_t id, const void *p, uint16_t n)
{
  static uint8_t buf[5000];
  buf[0] = 0xAA; buf[1] = 0x55; buf[2] = id; buf[3] = (uint8_t)n; buf[4] = (uint8_t)(n >> 8); memcpy(buf + 5, p, n);
  const uint16_t crc = crc16_ccitt(buf + 2, 3 + n); buf[5 + n] = (uint8_t)crc; buf[6 + n] = (uint8_t)(crc >> 8);
  rxBytes(buf, n + 7, g_host_ms);
}
static void feedLine(const char *body)
{
  uint8_t cs = 0; for (const char *p = body; *p; p++) cs ^= (uint8_t)*p;
  char line[200]; const int n = snprintf(line, sizeof line, "$%s*%02X\n", body, cs);
  rxBytes((const uint8_t *)line, n, g_host_ms);
}

enum Scn { SC_NORMAL, SC_EXTREME, SC_NONE, SC_LEGACY, SC_SIM };
static const char *const SCN_NAME[] = {"normal", "extreme", "nodata", "legacy", "sim"};
static Scn gScn = SC_NONE;
static VehFastPkt F; static TimingPkt T; static VehSlowPkt S; static PerfPkt PA, PB; static DaqDiagPkt D;

static void buildV7(bool ext)
{
  memset(&F, 0, sizeof F); memset(&T, 0, sizeof T); memset(&S, 0, sizeof S); memset(&PA, 0, sizeof PA); memset(&PB, 0, sizeof PB); memset(&D, 0, sizeof D);
  F.speed_x100 = ext ? 28890 : 14250; F.rpm = ext ? 12000 : 9850; F.gear = ext ? 6 : 4;
  F.flags = VF_DAQ_OK | VF_GPS_FIX | VF_LOGGING | VF_TIMING | VF_DELTA;
  F.tps_x10 = ext ? 1000 : 870; F.bps_f_kpa = ext ? 6553 : 2100; F.bps_r_kpa = ext ? 6000 : 900;
  F.ax_mg = ext ? -1900 : -450; F.ay_mg = ext ? 2100 : 820;
  F.lap_ms = ext ? 599990 : 63450; F.delta_ms = ext ? -99999 : -320; F.lap_no = ext ? 999 : 7; F.brake_bias_x10 = ext ? 1000 : 680;
  T.lap_no = ext ? 998 : 6; T.n_sectors = ext ? 6 : 3; T.last_flags = ext ? 0 : 1;
  T.last_ms = ext ? 659990 : 83650; T.best_ms = ext ? 659990 : 83650; T.theo_best_ms = ext ? 599990 : 82990; T.predicted_ms = ext ? 659990 : 83330;
  const uint32_t secN[3] = {27950, 28120, 0}, bestN[3] = {27890, 28300, 26800};
  for (int i = 0; i < 6; i++) {
    T.sector_ms[i] = ext ? (i < 5 ? 109990u : 0u) : (i < 3 ? secN[i] : 0);
    T.best_sector_ms[i] = ext ? 109990u : (i < 3 ? bestN[i] : 0);
  }
  T.track_id = 1; T.lap_dist_m = ext ? 65000 : 1234;
  S.ect_c_x10 = ext ? 1250 : 924; S.bat_mv = ext ? 16000 : 13800;
  S.temp_c_x10[0] = ext ? 9990 : 3120; S.temp_c_x10[1] = ext ? 9990 : 2980; S.temp_c_x10[2] = INV_I16; S.temp_c_x10[3] = INV_I16;
  S.ride_mm[0] = ext ? 250 : 38; S.ride_mm[1] = ext ? 250 : 40;
  S.lat_e7 = 129716000; S.lon_e7 = 775946000; S.gps_fix = 3; S.sats = ext ? 99 : 14; S.hacc_dm = ext ? 999 : 9; S.gps_rate_x10 = ext ? 250 : 100;
  S.sd_state = SDST_LOGGING; S.sd_free_mb = ext ? 65535 : 28750; S.rows = ext ? 4000000000u : 123456; S.session_no = ext ? 65535 : 12;
  S.daq_state = 1; S.alerts = 0; S.vmax_lap_x100 = ext ? 28890 : 15620; S.utc_hhmm = 1032; S.odo_m = ext ? 4000000000u : 12450; S.wheel_circ_mm = 1720; S.mode = 0;
  PA.kind = PERF_ACCEL; PA.flags = 15; PA.run_no = ext ? 65535 : 3; PA.t40_ms = ext ? 99990 : 2410; PA.t60_ms = ext ? 99990 : 3980; PA.t100_ms = ext ? 99990 : 8120; PA.t75m_ms = ext ? 99990 : 5230; PA.v75m_x100 = 9100;
  PB.kind = PERF_BRAKE; PB.flags = 1; PB.run_no = ext ? 65535 : 2; PB.v0_x100 = ext ? 28890 : 8420; PB.peak_decel_mg = ext ? 2500 : 1120; PB.mean_decel_mg = 870;
  PB.brake_dist_cm = ext ? 99999 : 1843; PB.brake_time_ms = ext ? 99990 : 2210; PB.brake_60_0_cm = ext ? 99999 : 1520;
  D.st.fw_major = 1; D.st.fw_minor = 2; D.st.uptime_s = ext ? 999999 : 3725; D.st.sd_state = 3; D.st.sd_free_mb = ext ? 65535 : 14210; D.st.log_file_no = ext ? 65535 : 42;
  D.st.sensor_ok = ext ? 0x0000 : 0x07EF; D.link = 1; D.frames_ok = ext ? 4000000000u : 452311; D.crc_err = ext ? 99999 : 3; D.seq_gaps = ext ? 99999 : 1;
  D.fast_hz = ext ? 1000 : 100; D.slow_hz = ext ? 100 : 10; D.last_test_id = 2; D.last_test_result = ext ? 1 : 0; D.tps_diff_x10 = INV_I16;
}
static void feedV7(uint32_t ms)                   // 25 Hz fast, 10 Hz track, 5 Hz slow, 2 Hz timing, 1 Hz diag
{
  static float ang = 0;
  for (uint32_t t = 0; t < ms; t += 40) {
    sendFrame(MSG_VEH_FAST, &F, sizeof F);
    if ((t / 40) % 4 == 0) {
      TrackPkt k{}; ang += 0.05f;
      k.x_dm = (int32_t)(3000 * cosf(ang) + 1200 * cosf(2 * ang)); k.y_dm = (int32_t)(1800 * sinf(ang)); k.valid = 1; k.track_seq = 1;
      k.sf_x_dm = 4200; k.sf_y_dm = 0;
      sendFrame(MSG_TRACK, &k, sizeof k);
    }
    if ((t / 40) % 5 == 0) sendFrame(MSG_VEH_SLOW, &S, sizeof S);
    if ((t / 40) % 12 == 0) sendFrame(MSG_TIMING, &T, sizeof T);
    if ((t / 40) % 25 == 0) { sendFrame(MSG_DAQ_DIAG, &D, sizeof D); sendFrame(MSG_PERF, &PA, sizeof PA); sendFrame(MSG_PERF, &PB, sizeof PB); }
    logic(40);
  }
}
static void diagFeed(int t, bool ext)
{
  char l[200];
  if (ext) snprintf(l, sizeof l, "DIO,31,31,-99999,63,3300,3300,3300,99999,99999,99999,7,16500,3600");
  else snprintf(l, sizeof l, "DIO,%u,0,%d,%u,%u,%u,%u,%u,%u,%u,0,%u,%u", (t / 7) % 2 ? 16u : 0u, 40 + t % 9, 4u,
                612 + t % 40, 1840 + (t * 13) % 300, 1290, 120 + (t * 3) % 40, 118 + (t * 5) % 40, 160 + (t * 7) % 30, 12480 + t % 60, 3301);
  feedLine(l);
  if (t % 5 == 0) {
    if (ext) snprintf(l, sizeof l, "DST,999999,4,99999,999999,99999,4,255,99999,99999,999999,99999,3,5,99999,99999,999999");
    else snprintf(l, sizeof l, "DST,%u,1,480,%u,2,1,0,38,21,15193,92,1,1,0,0,%u", 1200 + t / 5, 3000 + t, 214 + t / 9);
    feedLine(l);
  }
}
static void tlmFeed() { feedLine("TLM,1,11,42.5,12.971600,77.594600,920.0,1,1,5120,1.20,103245,10,0"); }

// start a scenario from a clean state
static void scenario(Scn s)
{
  gScn = s;
  // reset link stores by letting everything time out, then wipe the counters
  g_host_ms += 5000; logic(10);
  if (simEnabled) setSource(false);
  memset(&gStore, 0, sizeof gStore); gHas = false; gEvCnt = 0; memset(&gV7, 0, sizeof gV7);
  memset(&gDiag, 0, sizeof gDiag); gNavHbCount = 0; gHistCount = 0; gHistHead = 0;
  historyReset(); resetRuns(); gV7Live = false; logic(10);
  gPitHost = PitStatus{PIT_IDLE, 0, {false, "", 0, 0, 0}, MED_UART_BAUD, 0, 0};
  switch (s) {
    case SC_NORMAL: case SC_EXTREME:
      buildV7(s == SC_EXTREME);
      for (int i = 0; i < 40; i++) { feedV7(200); diagFeed(i, s == SC_EXTREME); }
      { SysEventPkt e{}; e.timestamp_ms = 754000; e.severity = SEV_INFO; strcpy(e.message, "LOG START SESSION 12"); sendFrame(MSG_SYS_EVENT, &e, sizeof e);
        e.timestamp_ms = 812000; e.severity = SEV_WARN; strcpy(e.message, "GPS ACCURACY LOW"); sendFrame(MSG_SYS_EVENT, &e, sizeof e);
        e.timestamp_ms = 901000; e.severity = SEV_ERROR; strcpy(e.message, s == SC_EXTREME ? "SD WRITE ERROR 0123456789 ABCDEFGHIJKLMNOPQRSTU" : "DAQ LINK LOST"); sendFrame(MSG_SYS_EVENT, &e, sizeof e); }
      feedV7(100);
      break;
    case SC_LEGACY:
      for (int i = 0; i < 30; i++) { tlmFeed(); diagFeed(i, false); logic(100); }
      break;
    case SC_SIM:
      setSource(true);
      for (int i = 0; i < 2600; i++) logic(40);        // ~104 s = 3+ laps of the sim oval
      break;
    default: break;
  }
}
static void keepAlive();
static void keepAlive()                           // keep the link fresh while rendering
{
  static int k = 0; k++;
  if (gScn != SC_NONE) diagFeed(k, gScn == SC_EXTREME);
  if (gScn == SC_NORMAL || gScn == SC_EXTREME) feedV7(80);
  else if (gScn == SC_LEGACY) { tlmFeed(); logic(80); }
  else logic(80);
}

static void settle() { for (int i = 0; i < 8; i++) { keepAlive(); render(); } gToastUntil = 0; gHudUntil = 0; }
static void key(UiKey k, int8_t v = 1) { UiCmd c = {(uint8_t)k, v, CHK_OK}; uiCommand(c, g_host_ms); logic(20); }

// ---------------- tests ----------------
static void testNavigation()
{
  scenario(SC_NONE);
  uiGoPage(PG_MAIN, 1);
  // RIGHT walks the modes, DOWN walks the screens inside a mode; every page is reachable
  bool seen[PG_COUNT] = {};
  for (int m = 0; m < MD_COUNT; m++) {
    for (int s = 0; s < MODES[gPageMode[uiPage]].n; s++) { seen[uiPage] = true; key(UK_DOWN); }
    key(UK_RIGHT);
  }
  for (int p = 0; p < PG_COUNT; p++) CHECK(seen[p], "nav: page %s not reachable", PAGE_NAMES[p]);
  CHECK(uiPage == PG_MAIN, "nav: 5x RIGHT should return to MAIN, at %s", PAGE_NAMES[uiPage]);
  key(UK_LPUSH); CHECK(uiPage == PG_SETTINGS, "nav: hold PUSH on MAIN -> SETTINGS");
  key(UK_LPUSH); CHECK(uiPage == PG_MAIN, "nav: hold PUSH on SETTINGS -> MAIN");
  key(UK_UP); CHECK(uiPage == PG_PERF, "nav: UP on MAIN wraps to the last RACE screen (%s)", PAGE_NAMES[uiPage]);
  // focus ring + confirm: TIMER RESET BEST needs two pushes and is disabled without the v7 STM32
  uiGoPage(PG_TIMER, 1);
  key(UK_ENC, 2); CHECK(nav.focus[PG_TIMER] == 2, "nav: knob +2 -> focus 3 on TIMER (got %d)", nav.focus[PG_TIMER]);
  key(UK_PUSH); CHECK(nav.armedId < 0, "nav: disabled RESET BEST must not arm");
  // settings slider edit
  uiGoPage(PG_SETTINGS, 1); nav.focus[PG_SETTINGS] = 0;
  const int b0 = cfg.brt; key(UK_PUSH); key(UK_ENC, -2); key(UK_PUSH);
  CHECK(cfg.brt == b0 - 10, "nav: brightness edit -2 detents (%d -> %d)", b0, cfg.brt);
  // touch: swipe left = next mode, and the very first frame after it is the finished new page (no animation)
  uiGoPage(PG_MAIN, 1); settle();
  hostTouch({EV_SWIPE_L, 0, 0}); logic(10);
  CHECK(gPageMode[uiPage] == MD_DATA, "touch: swipe left on MAIN -> DATA mode (at %s)", PAGE_NAMES[uiPage]);
  render(); uint32_t h1[FB_TY][FB_TX]; hashTiles(h1); settle(); uint32_t h2[FB_TY][FB_TX]; hashTiles(h2);
  int diff = 0; for (int y = 0; y < FB_TY; y++) for (int x = 0; x < FB_TX; x++) diff += h1[y][x] != h2[y][x];
  CHECK(diff <= 2, "smooth: first frame after a swipe must already be the complete page (%d tiles differ)", diff);
  // SETUP: 3 screens, UP/DOWN pages through them, every item reachable with the knob, no scrolling state
  uiGoPage(PG_SETTINGS, 1);
  key(UK_DOWN); CHECK(uiPage == PG_SET_SHIFT, "nav: DOWN in SETUP -> SHIFT LIGHT screen");
  key(UK_DOWN); CHECK(uiPage == PG_SET_ALERT, "nav: DOWN -> ALERTS screen");
  key(UK_DOWN); CHECK(uiPage == PG_SETTINGS, "nav: DOWN wraps to DISPLAY screen");
  for (int pg = PG_SETTINGS; pg <= PG_SET_ALERT; pg++)
    for (int i = 0; i < setCount(pg); i++) {
      const SetItem *it = setItem(pg, i);
      CHECK(it->r.x >= X0 && it->r.y >= Y0 && it->r.x + it->r.w <= X1 && it->r.y + it->r.h <= Y1, "setup: item %s off the screen", it->label);
      for (int j = i + 1; j < setCount(pg); j++) { const Rect a = it->r, b = setItem(pg, j)->r;
        CHECK(a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y, "setup: %s overlaps %s", it->label, setItem(pg, j)->label); }
    }
  // HOME SCREEN = TRACK: hold PUSH goes home to TRACK, and TRACK <-> SETUP
  {   // v8: THEME (item 1) cycles all themes and wraps; ARC DIAL (item 2) cycles 3 styles
    uiGoPage(PG_SETTINGS, 1);
    CHECK(setItem(PG_SETTINGS, 1)->id == S_THEME && setItem(PG_SETTINGS, 2)->id == S_DIAL && setItem(PG_SETTINGS, 3)->id == S_HOME, "setup: v8 item order");
    nav.focus[PG_SETTINGS] = 1;
    for (int i = 1; i <= TH_COUNT; i++) { key(UK_PUSH); CHECK(cfg.theme == i % TH_COUNT && TH.bg == THEMES[i % TH_COUNT].bg, "setup: THEME push %d -> theme %d", i, cfg.theme); }
    nav.focus[PG_SETTINGS] = 2;
    for (int i = 1; i <= DIAL_COUNT; i++) { key(UK_PUSH); CHECK(cfg.dial == i % DIAL_COUNT && gDial == cfg.dial, "setup: DIAL push %d", i); }
  }
  uiGoPage(PG_SETTINGS, 1); nav.focus[PG_SETTINGS] = 3; key(UK_PUSH);
  CHECK(cfg.home == 1, "setup: HOME SCREEN toggles to TRACK");
  key(UK_LPUSH); CHECK(uiPage == PG_TRACK, "nav: hold PUSH in SETUP -> TRACK when it is home (at %s)", PAGE_NAMES[uiPage]);
  key(UK_LPUSH); CHECK(uiPage == PG_SETTINGS, "nav: hold PUSH on TRACK -> SETUP");
  cfg.home = 0;
  // touch slider drag on the SHIFT screen sets the shift point and a vertical drag does NOT change screen
  uiGoPage(PG_SET_SHIFT, 1);
  { const Rect r = setItem(PG_SET_SHIFT, 1)->r; const int y = r.y + 50;
    hostTouch({EV_PRESS, (int16_t)(r.x + r.w - 22), (int16_t)y}); logic(10);
    hostTouch({EV_MOVE, (int16_t)(r.x + 22), (int16_t)(y + 60)}); hostTouch({EV_SWIPE_D, 0, 0}); hostTouch({EV_RELEASE, 0, 0}); logic(10);
    CHECK(cfg.shift == 6000 && uiPage == PG_SET_SHIFT, "touch: drag SHIFT POINT to min (%u) and stay on the page (%s)", cfg.shift, PAGE_NAMES[uiPage]);
    cfg = CFG_DEFAULT; }
  uiGoPage(PG_MAIN, 1);
}

// shift light: the ESP and STM32 copies of shiftlight.h are the same file (run.sh cmp), and the maths behaves
static void testShiftLight()
{
  for (uint8_t st = 0; st < SLS_OFF; st++) {
    int prev = -1;
    for (int rpm = 6000; rpm < 9500; rpm += 50) {                     // fill is monotonic below the shift point
      int lit = 0; for (unsigned i = 0; i < 8; i++) lit += shift_led(st, (uint16_t)rpm, 7000, 9500, i, 8, 1000) != 0;
      if (st != SLS_FLASH && st != SLS_CHASE) CHECK(lit >= prev, "shift %s: lit LEDs drop %d -> %d at %d rpm", shift_style_name(st), prev, lit, rpm);
      if (st == SLS_FLASH) CHECK(lit == 0, "shift FLASH: dark before the shift point");
      prev = lit;
    }
    CHECK(shift_led(st, 6999, 7000, 9500, 0, 8, 0) == 0, "shift %s: dark below LEDS START", shift_style_name(st));
    int chg = 0; uint32_t last = shift_led(st, 9600, 7000, 9500, 0, 8, 0);
    for (uint32_t t = 10; t < 1000; t += 10) { const uint32_t c = shift_led(st, 9600, 7000, 9500, 0, 8, t); chg += c != last; last = c; }
    if (st != SLS_F1) CHECK(chg >= 6, "shift %s: SHIFT NOW pattern animates (%d changes/s)", shift_style_name(st), chg);
    for (unsigned i = 0; i < 8; i++) { const uint32_t c = shift_led(st, 9600, 7000, 9500, i, 8, 125);
      CHECK((c & 0xFF) <= (c >> 16), "shift %s: no blue at the shift point (0x%06x)", shift_style_name(st), (unsigned)c); }
  }
  for (unsigned i = 0; i < 8; i++) CHECK(shift_led(SLS_OFF, 11000, 7000, 9500, i, 8, 0) == 0, "shift OFF: strip dark");
  CHECK(shift_led(SLS_SPORT, 9499, 7000, 9500, 7, 8, 0) == SL_RED && shift_led(SLS_SPORT, 7100, 7000, 9500, 0, 8, 0) == SL_GREEN, "shift SPORT colours");
  // the setting reaches the STM32: style change -> ESP_CMD SHIFT_CFG (style, start | shift << 16)
  scenario(SC_NORMAL); feedV7(200);
  Serial1.log.clear(); cfg.ledStyle = SLS_CHASE; shiftCfgSend(true); 
  bool seen = false; const std::string &L = Serial1.log;
  for (size_t i = 0; i + 13 <= L.size(); i++)
    if ((uint8_t)L[i] == 0xAA && (uint8_t)L[i + 1] == 0x55 && (uint8_t)L[i + 2] == MSG_ESP_CMD && (uint8_t)L[i + 7] == ECMD_SHIFT_CFG) {
      EspCmdPkt c; memcpy(&c, L.data() + i + 5, sizeof c);
      seen = c.arg8 == SLS_CHASE && (uint32_t)c.arg32 == ((uint32_t)cfg.ledStart | ((uint32_t)cfg.shift << 16));
    }
  CHECK(seen, "shift: style change sent to the STM32 as ESP_CMD SHIFT_CFG");
  cfg = CFG_DEFAULT; scenario(SC_NONE);
}

static void testRefreshRates()
{
  CHECK(pagePeriodMs(PG_MAIN) == FRAME_MS && pagePeriodMs(PG_TRACK) == FRAME_MS, "rates: MAIN/TRACK at 60 fps");
  for (int p = 0; p < PG_COUNT; p++) CHECK(pagePeriodMs(p) >= FRAME_MS && pagePeriodMs(p) <= 200, "rates: %s period %u ms", PAGE_NAMES[p], (unsigned)pagePeriodMs(p));
  CHECK(pagePeriodMs(PG_SETTINGS) == 200 && pagePeriodMs(PG_T_HEALTH) == 200, "rates: static pages 5 fps");
  // anti-tear: a throttle step 0 -> 100 % moves the bar at most 8 widths/s (<= 14 % of the bar per 60 fps frame)
  scenario(SC_NORMAL); uiGoPage(PG_MAIN, 1); F.tps_x10 = 0; feedV7(300); settle();
  F.tps_x10 = 1000; feedV7(40); const float a = smTpsF; render(); const float b = smTpsF;
  CHECK(b - a <= 8.0f * 0.1f + 0.01f && b > a, "anti-tear: bar step per frame %.3f", b - a);
  scenario(SC_NONE);
}

static void testProtocol()
{
  scenario(SC_NONE);
  buildV7(false);
  const uint32_t c0 = gStore.fastCnt, e0 = gCrcErr;
  sendFrame(MSG_VEH_FAST, &F, sizeof F);
  CHECK(gStore.fastCnt == c0 + 1, "proto: VEH_FAST accepted");
  // corrupted CRC -> rejected and counted
  uint8_t bad[64]; bad[0] = 0xAA; bad[1] = 0x55; bad[2] = MSG_VEH_FAST; bad[3] = sizeof F; bad[4] = 0; memcpy(bad + 5, &F, sizeof F);
  const uint16_t crc = crc16_ccitt(bad + 2, 3 + sizeof F) ^ 0x0101; bad[5 + sizeof F] = (uint8_t)crc; bad[6 + sizeof F] = (uint8_t)(crc >> 8);
  rxBytes(bad, 7 + sizeof F, g_host_ms);
  CHECK(gStore.fastCnt == c0 + 1 && gCrcErr == e0 + 1, "proto: bad CRC rejected (cnt %u, crc err %u)", (unsigned)gStore.fastCnt, (unsigned)gCrcErr);
  // wrong length for a known id: dropped at the header, the next frame still parses
  uint8_t wl[8] = {0xAA, 0x55, MSG_VEH_FAST, 0x00, 0x10, 0, 0, 0};   // claims 4096 bytes
  rxBytes(wl, sizeof wl, g_host_ms);
  sendFrame(MSG_VEH_FAST, &F, sizeof F);
  CHECK(gStore.fastCnt == c0 + 2, "proto: implausible length does not swallow the next frame");
  // $UI line between binary frames still works
  const uint32_t l0 = gUiLines; feedLine("UI,DOWN,1");
  CHECK(gUiLines == l0 + 1, "proto: $UI line between frames accepted");
  UiCmd c; while (uiCmdPoll(c)) {}
  // 4 KB file chunk frame fits the parser
  static uint8_t ch[sizeof(FileChunkRespHdr) + FILE_CHUNK_SIZE]; memset(ch, 0x41, sizeof ch);
  FileChunkRespHdr h{7, FILE_CHUNK_SIZE, 0}; memcpy(ch, &h, sizeof h);
  sendFrame(MSG_FILE_CHUNK_RESP, ch, sizeof ch);
  uint8_t rb[sizeof ch]; uint16_t n = 0;
  CHECK(uartBridgeAwait(MSG_FILE_CHUNK_RESP, rb, sizeof rb, &n, 10) && n == sizeof ch, "proto: 4 KB chunk delivered (%u)", n);
  // v7 values reach the vehicle model, INVALID sentinels clear validity
  feedV7(200);
  CHECK(gV7Live && isOk(VB_RPM) && fabsf(V.rpm - 9850) < 1 && fabsf(V.brkF - 21.0f) < 0.01f, "proto: VEH_FAST -> V (rpm %.0f bf %.2f)", V.rpm, V.brkF);
  S.ect_c_x10 = INV_I16; feedV7(400);
  CHECK(!isOk(VB_ECT), "proto: ECT INVALID -> '--'");
  F.flags &= (uint8_t)~VF_DAQ_OK; feedV7(200);
  CHECK(!isOk(VB_RPM) && isOk(VB_SPD), "proto: DAQ down -> engine values invalid, fused speed still valid");
  // link loss -> v7 stale
  logic(600);
  CHECK(!gV7Live, "proto: VEH_FAST older than 400 ms -> stale");
}


// ---------------- cross-link: frames built by the REAL STM32 code (proto.h + frame.c, compiled as C) ----------------
extern "C" {
size_t stm_veh_fast(uint8_t *o, size_t cap); size_t stm_timing(uint8_t *o, size_t cap); size_t stm_perf(uint8_t *o, size_t cap, int brake);
size_t stm_veh_slow(uint8_t *o, size_t cap); size_t stm_track(uint8_t *o, size_t cap); size_t stm_daq_diag(uint8_t *o, size_t cap);
size_t stm_cmd_ack(uint8_t *o, size_t cap, uint16_t seq, uint8_t cmd, uint8_t res); size_t stm_sync_ack(uint8_t *o, size_t cap, uint32_t baud);
size_t stm_sys_event(uint8_t *o, size_t cap);
typedef struct { int n; uint8_t id[32]; uint16_t len[32]; EspCmdPkt cmd; uint32_t sync_baud; int sync_has_baud; } stm_rx_result_t;
void stm_decode(const uint8_t *p, size_t n, stm_rx_result_t *res);
}
static void testCrossLink()
{
  scenario(SC_NONE); simEnabled = false;
  static uint8_t b[256]; size_t n;
  // a stream with every v7 frame, each split into 1..7-byte pieces (UART reads return arbitrary chunks)
  auto feed = [](const uint8_t *p, size_t len) { for (size_t i = 0; i < len;) { const size_t k = std::min<size_t>(1 + (i * 7 + 3) % 7, len - i); rxBytes(p + i, k, g_host_ms); i += k; } };
  const V7Store s0 = gStore;
  n = stm_veh_fast(b, sizeof b); CHECK(n == 7 + 32, "xlink: STM VEH_FAST frame is %u B", (unsigned)n); feed(b, n);
  n = stm_timing(b, sizeof b);   feed(b, n);
  n = stm_perf(b, sizeof b, 0);  feed(b, n);
  n = stm_perf(b, sizeof b, 1);  feed(b, n);
  n = stm_veh_slow(b, sizeof b); feed(b, n);
  n = stm_track(b, sizeof b);    feed(b, n);
  n = stm_daq_diag(b, sizeof b); feed(b, n);
  n = stm_cmd_ack(b, sizeof b, 0x1234, ECMD_SHIFT_CFG, 0); feed(b, n);
  const uint32_t ev0 = gEvSeq; n = stm_sys_event(b, sizeof b); feed(b, n);
  const V7Store &g = gStore;
  CHECK(g.fastCnt == s0.fastCnt + 1 && g.timCnt == s0.timCnt + 1 && g.accCnt == s0.accCnt + 1 && g.brkCnt == s0.brkCnt + 1 &&
        g.slowCnt == s0.slowCnt + 1 && g.trkCnt == s0.trkCnt + 1 && g.daqCnt == s0.daqCnt + 1 && g.ackCnt == s0.ackCnt + 1,
        "xlink: every STM32 frame accepted exactly once");
  CHECK(gEvSeq == ev0 + 1, "xlink: SYS_EVENT accepted");
  const VehFastPkt &f = g.fast;
  CHECK(f.t_ms == 0x11223344u && f.speed_x100 == 14250 && f.rpm == 9850 && f.gear == 4 && f.flags == 0x1F && f.tps_x10 == 873 &&
        f.bps_f_kpa == 2100 && f.bps_r_kpa == INV_U16 && f.ax_mg == -321 && f.ay_mg == 456 && f.lap_ms == 63450 && f.delta_ms == -320 &&
        f.lap_no == 7 && f.brake_bias_x10 == INV_U16, "xlink: VEH_FAST fields match field by field");
  const TimingPkt &t = g.tim;
  CHECK(t.lap_no == 6 && t.n_sectors == 3 && t.last_flags == 1 && t.last_ms == 83650 && t.best_ms == 83650 && t.theo_best_ms == 82900 &&
        t.predicted_ms == 83100 && t.sector_ms[5] == 20005 && t.best_sector_ms[0] == 19000 && t.best_sector_ms[5] == 19005 &&
        t.track_id == 0x1234 && t.lap_dist_m == 1500, "xlink: TIMING fields match");
  CHECK(g.acc.kind == PERF_ACCEL && g.acc.t40_ms == 2100 && g.acc.t60_ms == 3900 && g.acc.t75m_ms == 5600 && g.acc.v75m_x100 == 7600 &&
        g.brk.kind == PERF_BRAKE && g.brk.peak_bpsf_kpa == 3500 && g.brk.peak_decel_mg == -950 && g.brk.mean_decel_mg == -700 &&
        g.brk.brake_dist_cm == 1840 && g.brk.brake_time_ms == 2210 && g.brk.brake_60_0_cm == 1840, "xlink: PERF accel/brake fields match");
  const VehSlowPkt &s = g.slow;
  CHECK(s.ect_c_x10 == 924 && s.bat_mv == 13800 && s.temp_c_x10[1] == 2980 && s.temp_c_x10[2] == INV_I16 && s.ride_mm[0] == 39 &&
        s.lat_e7 == 129716000 && s.lon_e7 == 775946000 && s.gps_fix == 3 && s.sats == 9 && s.hacc_dm == 25 && s.gps_rate_x10 == 100 &&
        s.sd_state == SDST_LOGGING && s.sd_free_mb == 29000 && s.rows == 123456 && s.session_no == 42 && s.vmax_lap_x100 == 15500 &&
        s.utc_hhmm == 1432 && s.odo_m == 98765 && s.wheel_circ_mm == 1610 && s.gear_raw == 0x08 && s.mode == 0, "xlink: VEH_SLOW fields match");
  CHECK(g.trk.x_dm == -1234 && g.trk.y_dm == 5678 && g.trk.heading_cdeg == 27000 && g.trk.valid == 1 && g.trk.track_seq == 3 &&
        g.trk.sf_x_dm == 10 && g.trk.sf_y_dm == -20, "xlink: TRACK fields match");
  CHECK(g.daq.st.fw_minor == 3 && g.daq.st.uptime_s == 3600 && g.daq.st.sensor_ok == 0x07FF && g.daq.last_test_value[7] == -5 &&
        g.daq.frames_ok == 100000 && g.daq.seq_gaps == 4 && g.daq.fast_hz == 100 && g.daq.tps_diff_x10 == -12 && g.daq.rpm_diff == 35,
        "xlink: DAQ_DIAG fields match");
  CHECK(g.ack.seq == 0x1234 && g.ack.cmd == ECMD_SHIFT_CFG && g.ack.result == 0, "xlink: CMD ACK fields match");
  // decoded values -> vehicle model (INVALID rear brake / bias stay invalid, units right)
  medApplyToVehicle();
  CHECK(gV7Live && fabsf(V.spdF - 142.5f) < 0.01f && fabsf(V.rpm - 9850) < 0.5f && fabsf(V.tps - 87.3f) < 0.01f && fabsf(V.brkF - 21.0f) < 0.01f &&
        isOk(VB_BF) && !isOk(VB_BR) && !isOk(VB_BIAS) && fabsf(V.gLong + 0.321f) < 1e-4f && fabsf(V.gLat + 0.456f) < 1e-4f,
        "xlink: VEH_FAST -> vehicle model (spd %.2f rpm %.0f tps %.1f bf %.2f)", V.spdF, V.rpm, V.tps, V.brkF);
  CHECK(isOk(VB_ECT) && fabsf(V.ect - 92.4f) < 0.01f && fabsf(V.vbat - 13.8f) < 0.01f && V.sats == 9 && V.fix && fabsf(V.gpsHz - 10) < 0.01f &&
        fabs(V.lat - 12.9716) < 1e-6 && V.rows == 123456, "xlink: VEH_SLOW -> vehicle model");
  // INVALID speed / rpm while the DAQ link is up -> '--', never 65535 rpm or 655 km/h
  { VehFastPkt x = f; x.speed_x100 = INV_U16; x.rpm = INV_U16; x.tps_x10 = INV_U16; x.ax_mg = INV_I16;
    g_host_ms += 20; sendFrame(MSG_VEH_FAST, &x, sizeof x); medApplyToVehicle();
    CHECK(!isOk(VB_SPD) && !isOk(VB_RPM) && !isOk(VB_TPS) && !isOk(VB_IMU) && isOk(VB_BF), "xlink: INVALID fields -> not valid (no 65535 rpm)"); }
  { VehSlowPkt x = s; x.lat_e7 = INV_I32; x.lon_e7 = INV_I32; x.sats = 0xFF; x.gps_fix = 0xFF; x.hacc_dm = INV_U16; x.gps_rate_x10 = 0xFF;
    const double la = V.lat; sendFrame(MSG_VEH_SLOW, &x, sizeof x); medApplyToVehicle();
    CHECK(V.lat == la && V.sats == 0 && !V.fix && V.hacc == 0 && V.gpsHz == 0, "xlink: INVALID GPS fields -> no fix, position kept"); }
  // noise before a frame, a false SOF inside the noise, and a frame whose header bytes contain AA 55
  { static uint8_t st[400]; size_t k = 0; const uint8_t junk[] = {0x13, 0xAA, 0x55, 0xAA, 0x00, 0xAA, 0x55, 0x99, 0xFF};
    memcpy(st, junk, sizeof junk); k = sizeof junk; k += stm_veh_fast(st + k, sizeof st - k);
    const uint32_t c = gStore.fastCnt; g_host_ms += 20; feed(st, k);
    CHECK(gStore.fastCnt == c + 1, "xlink: frame after noise/false SOF still received"); }
  // a false start whose bogus length byte is followed immediately by a real frame (header rescan)
  { static uint8_t st[400]; size_t k = 0; st[k++] = 0xAA; st[k++] = 0x55; st[k++] = 0xAA; k += stm_track(st + k, sizeof st - k);
    const uint32_t c = gStore.trkCnt; feed(st, k);
    CHECK(gStore.trkCnt == c + 1, "xlink: AA 55 AA <frame> -> frame recovered by header rescan"); }
  // ESP -> STM32: commands and SYNC_ENTER decoded by the STM32's own receiver
  { Serial1.log.clear(); espCmd(ECMD_SHIFT_CFG, SLS_F1, 7000 | (9500 << 16)); espCmd(ECMD_LOG_START); espCmd(ECMD_DAQ, 3, 0x12345 << 8 | 7);
    stm_rx_result_t r; stm_decode((const uint8_t *)Serial1.log.data(), Serial1.log.size(), &r);
    CHECK(r.n == 3 && r.id[0] == MSG_ESP_CMD && r.len[0] == 8 && r.id[2] == MSG_ESP_CMD, "xlink: 3 ESP_CMD frames decoded by the STM32 (%d)", r.n);
    CHECK(r.cmd.cmd == ECMD_DAQ && r.cmd.arg8 == 3 && r.cmd.arg32 == (0x12345 << 8 | 7), "xlink: ESP_CMD fields reach the STM32"); }
  { Serial1.log.clear(); const SyncBaudPkt sb{2000000}; uartBridgeSend(MSG_SYNC_ENTER, &sb, sizeof sb); uartBridgeSend(MSG_SYNC_EXIT, nullptr, 0);
    stm_rx_result_t r; stm_decode((const uint8_t *)Serial1.log.data(), Serial1.log.size(), &r);
    CHECK(r.n == 2 && r.sync_has_baud && r.sync_baud == 2000000 && r.id[1] == MSG_SYNC_EXIT && r.len[1] == 0, "xlink: SYNC_ENTER{2000000} / SYNC_EXIT decoded by the STM32"); }
  // SYNC_ACK with baud from the STM32 reaches the PIT waiter
  { uartBridgeFlushResponses(); n = stm_sync_ack(b, sizeof b, 2000000); feed(b, n);
    SyncBaudPkt a{}; uint16_t ln = 0;
    CHECK(uartBridgeAwait(MSG_SYNC_ACK, &a, sizeof a, &ln, 10) && ln == 4 && a.baud == 2000000, "xlink: SYNC_ACK{baud} delivered to the PIT task"); }
  // v7 DYNAMICS shows the fused speed + its source instead of per-wheel rows (never sent in v7)
  scenario(SC_NORMAL); uiGoPage(PG_DYN, 1); settle();
  gRec = true; gT.clear(); gC.clear(); gG.clear(); render(); gRec = false;
  bool src = false, wheel = false; for (const TRec &r : gT) { src |= r.s == "FUSED"; wheel |= r.s == "WHEEL FL"; }
  CHECK(src && !wheel, "xlink: v7 DYNAMICS shows SPEED SOURCE FUSED, no dead WHEEL rows");
  scenario(SC_NONE);
}

struct PageLoad { const char *name; int tiles, maxTiles, periodMs; };
static std::vector<PageLoad> gLoad;

static void testPages()
{
  for (int sc = SC_NORMAL; sc <= SC_SIM; sc++) {
    scenario((Scn)sc);
    for (int p = 0; p < PG_COUNT; p++) {
      uiGoPage(p, 1); keepAlive(); settle();
      if (p == PG_PIT) {                                       // PIT SYNC states
        const PitState ps[3] = {PIT_IDLE, PIT_ACTIVE, PIT_ERROR};
        for (int k = 0; k < 3; k++) {
          gPitHost.state = ps[k]; gPitHost.clients = k == 1 ? 1 : 0; gPitHost.baud = k == 1 ? 2000000 : MED_UART_BAUD;
          PitXfer x{}; if (k == 1) { x.active = true; strcpy(x.name, sc == SC_EXTREME ? "LOG_65535.CSV" : "LOG_0012.CSV"); x.total = 41943040; x.done = 12582912; x.kbps = sc == SC_EXTREME ? 99999.0f : 171.4f; }
          gPitHost.xfer = x;
          gPitHost.files = k == 1 ? 3 : 0;
          shot(std::string("pit_") + SCN_NAME[sc] + "_" + std::to_string(k));
        }
        gPitHost = PitStatus{PIT_IDLE, 0, {false, "", 0, 0, 0}, MED_UART_BAUD, 0, 0};
        continue;
      }
      char tag[64]; snprintf(tag, sizeof tag, "%02d_%s_%s", p, PAGE_NAMES[p], SCN_NAME[sc]);
      for (char *q = tag; *q; q++) if (*q == ' ') *q = '_';
      shot(tag);
      if (sc == SC_SIM) {                                     // redraw load while driving
        int sum = 0, mx = 0;                                  // 2 s of driving at the page's own frame period
        const uint32_t per = pagePeriodMs(p); const int nf = (int)(2000 / per);
        for (int k = 0; k < nf; k++) { hashTiles(tileHashes); logic(per); render(); const int d = dirtyTiles(); sum += d; if (d > mx) mx = d; }
        gLoad.push_back({PAGE_NAMES[p], sum / nf, mx, (int)per});
      }
    }
  }
  // MAIN extras: alert banner, shift point, neutral, settings scrolled to the bottom
  scenario(SC_NORMAL); uiGoPage(PG_MAIN, 1);
  S.ect_c_x10 = 1180; feedV7(400); settle(); shot("main_alert");
  S.ect_c_x10 = 924; F.rpm = 11000; F.gear = 0; feedV7(400); gAlertUntil = 0; settle(); shot("main_shift_neutral");
  uiGoPage(PG_TRACK, 1); F.rpm = (uint16_t)(cfg.shift + 200); F.gear = 4; feedV7(400); gAlertUntil = 0; settle(); shot("track_shift");
  S.ect_c_x10 = 1180; feedV7(400); settle(); shot("track_alert"); S.ect_c_x10 = 924; feedV7(400); gAlertUntil = 0;
  uiGoPage(PG_SETTINGS, 1); nav.focus[PG_SETTINGS] = 0; nav.edit = true; settle(); shot("settings_edit"); nav.edit = false;
  // every shift-light style, mid-zone and at the shift point, on the SHIFT LIGHT screen and on MAIN
  for (uint8_t st = 0; st < SLS_COUNT; st++) {
    cfg.ledStyle = st;
    uiGoPage(PG_SET_SHIFT, 1); F.rpm = 8600; feedV7(400); settle();
    shot(std::string("shift_") + shift_style_name(st) + "_zone");
    uiGoPage(PG_MAIN, 1); F.rpm = 8600; feedV7(400); settle(); shot(std::string("shift_") + shift_style_name(st) + "_main");
    F.rpm = (uint16_t)(cfg.shift + 300); feedV7(400); settle(); shot(std::string("shift_") + shift_style_name(st) + "_shift");
  }
  cfg = CFG_DEFAULT; F.rpm = 9850; feedV7(400);
  uiGoPage(PG_MAIN, 1); brightnessSet(60, true); render(); shot("overlay_hud", false); gHudUntil = 0;
  toast("START/FINISH SET", C_GREEN); render(); shot("overlay_toast", false); gToastUntil = 0;
}

// ---------------- v8: every theme x every page (+ ARC dials), shift / neutral / alert / no data ----------------
static std::vector<uint32_t> gThAa; static std::vector<PageLoad> gThLoad; static std::vector<std::string> gThName;
static void themeShot(const char *th, const char *what) { char t[96]; snprintf(t, sizeof t, "th_%s_%s", th, what); for (char *q = t; *q; q++) if (*q == ' ') *q = '_'; shot(t); }
static void testThemes()
{
  struct V8 { uint8_t t, dial; const char *name; };
  std::vector<V8> list;
  for (uint8_t t = 0; t < TH_COUNT; t++) {
    if (t == TH_ARC) { list.push_back({t, DIAL_RING, "ARC-RING"}); list.push_back({t, DIAL_SWEEP, "ARC-SWEEP"}); list.push_back({t, DIAL_OFFSET, "ARC-OFFSET"}); }
    else list.push_back({t, 0, THEMES[t].name});
  }
  int idx = 0;
  for (const V8 &v : list) {
    char th[32]; snprintf(th, sizeof th, "%02d_%s", idx++, v.name);
    cfg = CFG_DEFAULT; cfg.theme = v.t; cfg.dial = v.dial; themeApply();
    CHECK(txtW("0", F88) == txtW("8", F88) && txtW("1", F116) == txtW("8", F116) && txtW("4", F52) == txtW("7", F52), "%s: digits tabular", th);
    scenario(SC_NORMAL); cfg.theme = v.t; cfg.dial = v.dial; themeApply();
    for (int p = 0; p < PG_COUNT; p++) {
      if (v.t == TH_ARC && v.dial != DIAL_RING && p != PG_MAIN) continue;   // dials only change MAIN
      uiGoPage(p, 1); keepAlive(); settle();
      char w[40]; snprintf(w, sizeof w, "%02d_%s", p, PAGE_NAMES[p]); themeShot(th, w);
    }
    uiGoPage(PG_MAIN, 1); F.rpm = 7200; F.gear = 3; feedV7(400); settle(); themeShot(th, "main_cruise");
    F.rpm = (uint16_t)(cfg.shift + 200); F.gear = 5; feedV7(400); settle(); themeShot(th, "main_shift");
    F.rpm = 1650; F.gear = 0; F.speed_x100 = 0; feedV7(400); settle(); themeShot(th, "main_neutral");
    F.rpm = 9850; F.gear = 4; F.speed_x100 = 14200; S.ect_c_x10 = 1180; feedV7(400); settle(); themeShot(th, "main_alert");
    uiGoPage(PG_TRACK, 1); settle(); themeShot(th, "track_alert");
    S.ect_c_x10 = 924; feedV7(400); gAlertUntil = 0; gAlert = AL_NONE;
    F.rpm = (uint16_t)(cfg.shift + 200); F.delta_ms = 140; feedV7(400); settle(); themeShot(th, "track_shift_losing");
    F.rpm = 9850; F.delta_ms = -320; feedV7(400);
    scenario(SC_NONE); cfg.theme = v.t; cfg.dial = v.dial; themeApply();
    uiGoPage(PG_MAIN, 1); settle(); themeShot(th, "main_nodata");
    uiGoPage(PG_TRACK, 1); settle(); themeShot(th, "track_nodata");
    scenario(SC_EXTREME); cfg.theme = v.t; cfg.dial = v.dial; themeApply();
    uiGoPage(PG_MAIN, 1); settle(); themeShot(th, "main_extreme");
    uiGoPage(PG_TRACK, 1); settle(); themeShot(th, "track_extreme");
    scenario(SC_SIM); cfg.theme = v.t; cfg.dial = v.dial; themeApply();
    for (int p : {PG_MAIN, PG_TRACK}) {
      uiGoPage(p, 1); keepAlive(); settle();
      int sum = 0, mx = 0; const uint32_t per = pagePeriodMs(p); const int nf = (int)(2000 / per);
      uint32_t aaMax = 0;
      for (int k = 0; k < nf; k++) { hashTiles(tileHashes); logic(per); gAaPx = 0; render(); if (gAaPx > aaMax) aaMax = gAaPx; const int d = dirtyTiles(); sum += d; if (d > mx) mx = d; }
      gThLoad.push_back({p == PG_MAIN ? "MAIN" : "TRACK", sum / nf, mx, (int)per}); gThName.push_back(v.name); gThAa.push_back(aaMax);
      // CPU budget: AA px at a pessimistic 150 cycles each (240 MHz S3) must stay <= half the 16 ms MAIN frame
      CHECK(aaMax * 150.0f / 240e3f < 8.0f, "%s %s AA cost %.1f ms per frame (> 8 ms)", v.name, PAGE_NAMES[p], aaMax * 150.0f / 240e3f);
      CHECK(spiMs(sum / nf) < 30.0f, "%s %s redraw %.1f ms per frame avg (> 30 ms)", v.name, PAGE_NAMES[p], spiMs(sum / nf));
    }
  }
  cfg = CFG_DEFAULT; themeApply(); scenario(SC_NONE);
}


// ---------------- v8.2: DATA > GRAPHS ----------------
static int graphLoad(uint32_t ms, int *mxOut = nullptr)         // avg dirty tiles per frame at the page's own rate
{
  int sum = 0, mx = 0, nf = 0;
  for (uint32_t t = 0; t < ms; ) { const uint32_t per = pagePeriodMs(PG_GRAPH); hashTiles(tileHashes); logic(per); t += per; render(); const int d = dirtyTiles(); sum += d; nf++; if (d > mx) mx = d; }
  if (mxOut) *mxOut = mx; return nf ? sum / nf : 0;
}
static void graphSet(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t e) { cfg.gp[0] = a; cfg.gp[1] = b; cfg.gp[2] = c; cfg.gp[3] = d; cfg.gp[4] = e; }
static void testGraphs()
{
  cfg = CFG_DEFAULT; themeApply();
  CHECK(cfgValid(cfg), "graphs: defaults valid");
  { Cfg c = cfg; c.gp[4] = c.gp[0]; CHECK(!cfgValid(c), "graphs: the same parameter twice is rejected (NVS)"); c = cfg; c.gp[2] = GP_COUNT; CHECK(!cfgValid(c), "graphs: parameter out of range rejected"); }
  CHECK(MODES[MD_DATA].pg[1] == PG_GRAPH, "graphs: GRAPHS is DATA screen 2");
  // sampling follows the source: v7 harness feed = VEH_FAST 25 Hz, VEH_SLOW 5 Hz
  scenario(SC_NORMAL); uiGoPage(PG_GRAPH, 1); feedV7(3000);
  CHECK(fabsf(graphHz(GS_FAST, g_host_ms) - 25.0f) < 1.5f, "graphs: fast channels sampled at the VEH_FAST rate (%.1f Hz)", graphHz(GS_FAST, g_host_ms));
  CHECK(fabsf(graphHz(GS_SLOW, g_host_ms) - 5.0f) < 0.5f, "graphs: slow channels sampled at the VEH_SLOW rate (%.1f Hz)", graphHz(GS_SLOW, g_host_ms));
  graphSet(GP_RPM, GP_SPEED, GP_OFF, GP_OFF, GP_OFF);
  CHECK(pagePeriodMs(PG_GRAPH) == 40, "graphs: page draws at the fast rate (40 ms at 25 Hz), got %u", (unsigned)pagePeriodMs(PG_GRAPH));
  graphSet(GP_ECT, GP_VBAT, GP_OFF, GP_OFF, GP_OFF); cfg.gwin = 3;   // 60 s / 399 px = 150 ms per px, slow = 200 ms
  CHECK(pagePeriodMs(PG_GRAPH) == 100, "graphs: slow-only 60 s: scroll step 150 ms capped at the 10 fps floor (100 ms), got %u", (unsigned)pagePeriodMs(PG_GRAPH));
  cfg.gwin = 1;
  { const uint32_t e = (uint32_t)(20000.0f / graphHistW());       // v8.3: history is 267 px with the AI zone
    CHECK(pagePeriodMs(PG_GRAPH) == e, "graphs: slow-only, 20 s window -> %u ms (scroll step), got %u", (unsigned)e, (unsigned)pagePeriodMs(PG_GRAPH)); }
  // link lost: rate goes to 0 (stale), lanes say NO DATA after the window
  g_host_ms += 3000; logic(10);
  CHECK(graphHz(GS_FAST, g_host_ms) == 0, "graphs: stale source reports no rate");
  // slot editing: knob skips parameters other slots use, wraps through OFF
  cfg = CFG_DEFAULT; uiGoPage(PG_GRAPH, 1); nav.focus[PG_GRAPH] = 0;
  key(UK_ENC, 1); CHECK(nav.focus[PG_GRAPH] == 1, "graphs: knob walks the slots (focus %d)", nav.focus[PG_GRAPH]);
  key(UK_ENC, 8); CHECK(nav.focus[PG_GRAPH] == 0, "graphs: 9 focus items (5 slots, PLOT, MODE, WINDOW, AI) wrap (focus %d)", nav.focus[PG_GRAPH]);
  key(UK_PUSH); CHECK(nav.edit, "graphs: PUSH on a slot = edit");
  key(UK_ENC, 1); CHECK(cfg.gp[0] == GP_GLAT, "graphs: RPM +1 skips SPEED/THROTTLE/BRAKE (used) -> G LAT, got %s", GDEF[cfg.gp[0]].name);
  key(UK_ENC, -2); CHECK(cfg.gp[0] == GP_OFF, "graphs: -2 from G LAT skips used ones -> RPM -> OFF, got %s", GDEF[cfg.gp[0]].name);
  key(UK_UP); CHECK(cfg.gp[0] == GP_RPM && uiPage == PG_GRAPH, "graphs: UP in edit = +1 step (no page change), got %s", GDEF[cfg.gp[0]].name);
  key(UK_LEFT); CHECK(!nav.edit && uiPage == PG_GRAPH, "graphs: LEFT ends edit, stays on the page");
  for (int k = 0; k < 40; k++) { graphSlotStep(k % 5, (k & 1) ? 3 : -2); bool dup = false;
    for (int i = 0; i < 5; i++) for (int j = 0; j < i; j++) dup |= cfg.gp[i] != GP_OFF && cfg.gp[i] == cfg.gp[j];
    if (dup || !cfgValid(cfg)) { CHECK(false, "graphs: random stepping produced a duplicate / invalid set"); break; } }
  cfg = CFG_DEFAULT;
  // touch: tap slot 5 (+ ADD) -> first free parameter; tap WINDOW / MODE cycle
  { const Rect r = GROUPS[PG_GRAPH].w[4].r; Ev e{EV_PRESS, (int16_t)(r.x + 10), (int16_t)(r.y + 10)}; uiHandle(e); e.type = EV_TAP; uiHandle(e);
    CHECK(cfg.gp[4] == GP_GLAT, "graphs: tap + ADD picks the first free parameter (got %s)", GDEF[cfg.gp[4]].name); }
  { const Rect r = GROUPS[PG_GRAPH].w[7].r; Ev e{EV_PRESS, (int16_t)(r.x + 10), (int16_t)(r.y + 10)}; uiHandle(e); e.type = EV_TAP; uiHandle(e);
    CHECK(cfg.gwin == 2, "graphs: tap WINDOW 20 S -> 30 S"); }
  { const Rect r = GROUPS[PG_GRAPH].w[8].r; Ev e{EV_PRESS, (int16_t)(r.x + 10), (int16_t)(r.y + 10)}; uiHandle(e); e.type = EV_TAP; uiHandle(e);
    CHECK(cfg.gpred == 0, "graphs: tap AI -> prediction off"); uiHandle(Ev{EV_PRESS, e.x, e.y}); uiHandle(e); CHECK(cfg.gpred == 1, "graphs: tap AI again -> on"); }
  { const Rect r = GROUPS[PG_GRAPH].w[6].r; Ev e{EV_PRESS, (int16_t)(r.x + 10), (int16_t)(r.y + 10)}; uiHandle(e); e.type = EV_TAP; uiHandle(e);
    CHECK(cfg.gmode == 1, "graphs: tap ROLL -> SWEEP"); }
  { Cfg keep = cfg; keep.gpred = 0; cfg.gpred = 0; restoreDefaults(); CHECK(!memcmp(cfg.gp, keep.gp, 5) && cfg.gwin == keep.gwin && cfg.gmode == keep.gmode && cfg.gpred == 0, "graphs: DEFAULTS keeps the graph picks"); cfg = CFG_DEFAULT; }
  { Cfg c = CFG_DEFAULT; c.gpred = 2; CHECK(!cfgValid(c), "graphs: gpred out of range rejected (NVS)"); }

  // page work runs only on its page: nothing recorded on MAIN, fresh history when GRAPHS opens
  scenario(SC_SIM); uiGoPage(PG_MAIN, 1); { const uint32_t n0 = gGrSamples; logic(2000); CHECK(gGrSamples == n0, "graphs: no sampling while MAIN is open (%u samples)", (unsigned)(gGrSamples - n0)); }
  uiGoPage(PG_GRAPH, 1); CHECK(gGr[GS_FAST].count == 0, "graphs: opening GRAPHS starts an empty history");
  logic(1000); CHECK(gGr[GS_FAST].count >= 45 && gGr[GS_FAST].count <= 55, "graphs: ~50 samples in the first second on GRAPHS (%d)", gGr[GS_FAST].count);
  uiGoPage(PG_ENGINE, 1); CHECK(gGr[GS_FAST].count >= 45, "graphs: GRAPHS -> ENGINE keeps the history (same traces)");
  uiGoPage(PG_DYN, 1); logic(1000); { int nz = 0; for (int i = 0; i < GN; i++) nz += gLatH[i] != 0; CHECK(nz > 0, "dyn: G-G trail recorded on DYNAMICS"); }
  uiGoPage(PG_MAIN, 1); { const int h = gHead; logic(1000); CHECK(gHead == h, "dyn: G-G trail not recorded off its page"); }
  uiGoPage(PG_GRAPH, 1); logic(104000);                         // 104 s of laps recorded on the page for the previews
  // previews while driving (SIM: fast 50 Hz, slow 5 Hz, 104 s of laps already recorded)
  CHECK(fabsf(graphHz(GS_FAST, g_host_ms) - 50.0f) < 3.0f && fabsf(graphHz(GS_SLOW, g_host_ms) - 5.0f) < 0.6f, "graphs: SIM rates 50 / 5 Hz (%.1f / %.1f)", graphHz(GS_FAST, g_host_ms), graphHz(GS_SLOW, g_host_ms));
  struct GS { const char *tag; uint8_t p[5]; uint8_t win, mode; };
  const GS shots[] = {
    {"graph_1_rpm",          {GP_RPM, 0, 0, 0, 0}, 1, 0},
    {"graph_2_pedals",       {GP_TPS, GP_BRAKE, 0, 0, 0}, 1, 0},
    {"graph_3_default",      {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, 0}, 1, 0},
    {"graph_4_five_roll",    {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_GLAT}, 1, 0},
    {"graph_5_five_sweep",   {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_GLAT}, 1, 1},
    {"graph_6_dynamics_60s", {GP_GLAT, GP_GLONG, GP_SPEED, GP_GEAR, GP_BRAKE}, 3, 0},
    {"graph_7_slow_temps",   {GP_ECT, GP_VBAT, GP_BTFL, GP_BTFR, GP_RIDE}, 3, 0},
    {"graph_8_10s_detail",   {GP_RPM, GP_TPS, GP_BRAKE, 0, 0}, 0, 0},
  };
  for (const GS &g : shots) {
    memcpy(cfg.gp, g.p, 5); cfg.gwin = g.win; cfg.gmode = g.mode; nav.focus[PG_GRAPH] = 0; nav.edit = false;
    CHECK(cfgValid(cfg), "%s: valid set", g.tag);
    settle(); for (int k = 0; k < 40; k++) { logic(60); render(); }   // let auto scales settle (> 2 s)
    shot(g.tag);
  }
  // edit state + empty page
  memcpy(cfg.gp, shots[2].p, 5); cfg.gwin = 1; cfg.gmode = 0; nav.focus[PG_GRAPH] = 4; nav.edit = true; settle(); shot("graph_edit_slot5"); nav.edit = false;
  graphSet(0, 0, 0, 0, 0); settle(); shot("graph_empty");
  // ENGINE card = same picks (compact)
  memcpy(cfg.gp, shots[3].p, 5); uiGoPage(PG_ENGINE, 1); settle(); for (int k = 0; k < 20; k++) { logic(60); render(); } shot("graph_engine_card");
  // SPI load: ROLL vs SWEEP, 5 traces at 50 Hz
  uiGoPage(PG_GRAPH, 1); settle();
  int mxR = 0, mxS = 0; cfg.gmode = 0; const int roll = graphLoad(3000, &mxR); cfg.gmode = 1; const int sweep = graphLoad(3000, &mxS);
  printf("\nGRAPHS 5 traces @50 Hz, page period %u ms: ROLL avg %d tiles (%.1f ms SPI, max %.1f) | SWEEP avg %d tiles (%.1f ms, max %.1f)\n",
         (unsigned)pagePeriodMs(PG_GRAPH), roll, spiMs(roll), spiMs(mxR), sweep, spiMs(sweep), spiMs(mxS));
  CHECK(spiMs(roll) < 0.6f * pagePeriodMs(PG_GRAPH), "graphs: ROLL SPI %.1f ms per %u ms frame (< 60 %%)", spiMs(roll), (unsigned)pagePeriodMs(PG_GRAPH));
  CHECK(sweep < roll, "graphs: SWEEP moves fewer tiles than ROLL (%d vs %d)", sweep, roll);
  { uint32_t aaMax = 0; for (int k = 0; k < 50; k++) { logic(20); gAaPx = 0; render(); if (gAaPx > aaMax) aaMax = gAaPx; }
    printf("GRAPHS AA px max %u (~%.1f ms CPU at 150 cyc/px)\n", (unsigned)aaMax, aaMax * 150.0f / 240e3f);
    CHECK(aaMax * 150.0f / 240e3f < 8.0f, "graphs: AA cost %.1f ms per frame (> 8 ms)", aaMax * 150.0f / 240e3f); }
  // themes: the page in every theme with 5 traces
  memcpy(cfg.gp, shots[3].p, 5); cfg.gmode = 0;
  for (uint8_t t = 0; t < TH_COUNT; t++) { cfg.theme = t; themeApply(); settle(); char tg[48]; snprintf(tg, sizeof tg, "graph_theme_%02u_%s", t, THEMES[t].name); shot(tg); }
  cfg = CFG_DEFAULT; themeApply(); scenario(SC_NONE);
}

// ---------------- v8.2: background vs page cost (host x86 time; relative numbers only) ----------------
#include <chrono>
static double nowUs() { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#include "test_v83.inc"
static void testPerf()
{
  cfg = CFG_DEFAULT; themeApply(); scenario(SC_SIM);
  printf("\nCPU per page, SIM driving, 10 s (host x86 us; logic = everything the logic task does, render = page drawing)\n");
  for (int p : {PG_MAIN, PG_ENGINE, PG_GRAPH, PG_DYN, PG_SETTINGS, PG_T_PULSE}) {
    uiGoPage(p, 1); settle();
    double lg = 0, rd = 0; int fr = 0;
    for (uint32_t t = 0; t < 10000; ) {
      const uint32_t per = pagePeriodMs(p);
      double a = nowUs(); logic(per); lg += nowUs() - a; t += per;
      a = nowUs(); render(); rd += nowUs() - a; fr++;
    }
    printf("  %-9s logic %7.1f us/s   render %8.1f us/s (%3d fps, %6.1f us/frame)\n", PAGE_NAMES[p], lg / 10, rd / 10, fr / 10, rd / fr);
  }
  scenario(SC_NONE);
}

int main()
{
  inputStart(); uiInputInit();
  fb.setColorDepth(16); fb.setPsram(false);
  if (!fb.createSprite(SCR_W, SCR_H)) { printf("sprite alloc failed\n"); return 1; }
  gFbOk = true; gFbDouble = false;
  for (int m = 0; m < MD_COUNT; m++) { gModeScr[m] = 0; for (int i = 0; i < MODES[m].n; i++) { gPageMode[MODES[m].pg[i]] = (uint8_t)m; gPageScr[MODES[m].pg[i]] = (uint8_t)i; } }
  for (int i = 0; i < PG_COUNT; i++) nav.focus[i] = groupCount(i) ? 0 : -1;
  nav.ring = true; nav.armedId = -1;
  gUiMtx = xSemaphoreCreateMutex(); gRespQ = xQueueCreate(2, sizeof(RespMsg)); gTxMutex = xSemaphoreCreateMutex();
  vehicleInit();

  // renderer sanity: byte order of the sprite buffer and a full-alpha glyph pixel
  fb.fillScreen(C_BG); txt("8", 100, 100, F116, C_RED);
  { const uint16_t *b = (const uint16_t *)fb.getBuffer(); int red = 0; for (int i = 0; i < SCR_W * SCR_H; i++) red += b[i] == (uint16_t)((C_RED >> 8) | (C_RED << 8));
    CHECK(red > 2000, "renderer: solid glyph pixels in the sprite's byte order (%d)", red); }
  CHECK(txtW("0", F88) == txtW("8", F88) && txtW("1", F88) == txtW("8", F88), "font: digits are tabular");

  testProtocol();
  testCrossLink();
  testShiftLight();
  testRefreshRates();
  testNavigation();
  testPages();
  testThemes();
  testGraphs();
  testGraphs83();
  testPerf();

  printf("\nredraw load while driving (SIM, 2 s per page at its own frame rate): avg / max tiles per frame -> SPI ms at 40 MHz, SPI busy %%\n");
  for (auto &l : gLoad) printf("  %-10s %3d fps  avg %4d (%5.1f ms)  max %4d (%5.1f ms)  SPI busy %3.0f %%\n", l.name, 1000 / l.periodMs, l.tiles, spiMs(l.tiles),
                               l.maxTiles, spiMs(l.maxTiles), 100.0f * spiMs(l.tiles) / l.periodMs);
  for (auto &l : gLoad) if (!strcmp(l.name, "MAIN")) CHECK(spiMs(l.tiles) < 30.0f, "MAIN redraw %.1f ms per frame (> 30 ms)", spiMs(l.tiles));
  printf("\nv8 themes: redraw load while driving (SIM, 2 s): avg / max tiles per frame -> SPI ms\n");
  for (size_t i = 0; i < gThLoad.size(); i++) printf("  %-11s %-5s avg %4d (%5.1f ms)  max %4d (%5.1f ms)  AA px %6u (~%.1f ms CPU)\n", gThName[i].c_str(), gThLoad[i].name, gThLoad[i].tiles, spiMs(gThLoad[i].tiles), gThLoad[i].maxTiles, spiMs(gThLoad[i].maxTiles), (unsigned)gThAa[i], gThAa[i] * 150.0f / 240e3f);
  printf("\n%d checks, %d failures\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
