
// =====================================================================================
// ===================== v6 TEST mode: one screen per PCB subsystem ======================
// =====================================================================================
// Data: $DIO (5 Hz live inputs) and $DST (1 Hz status) from the STM32, parsed in the RX task
// and copied once per frame with diagGet(). Everything older than its freshness window is shown
// as "--" (never a stale number). Requests go out as $TEST,SD / $TEST,DAQ / $TEST,RGB,n.
static BoardDiag gD; static bool gDio = false, gDst = false;
static int32_t gEncLo = 0, gEncHi = 0; static bool gEncInit = false;
static constexpr int HIST_N = 120;                       // 60 s at 2 Hz
static uint16_t gHistHz[3][HIST_N], gHistBat[HIST_N]; static int gHistHead = 0, gHistCount = 0;
static esp_reset_reason_t gEspReset = ESP_RST_UNKNOWN;
static TaskHandle_t gRenderTask = nullptr, gLogicTask = nullptr;

static void diagRefresh(uint32_t now)                    // render task, once per frame
{
  diagGet(gD);
  gDio = gD.dio_count && msSince(now, gD.dio_ms) < 1500;
  gDst = gD.dst_count && msSince(now, gD.dst_ms) < 3000;
  if (gDio) {
    if (!gEncInit) { gEncLo = gEncHi = gD.enc; gEncInit = true; }
    if (gD.enc < gEncLo) gEncLo = gD.enc;
    if (gD.enc > gEncHi) gEncHi = gD.enc;
    gKeySeen |= (uint8_t)(gD.keys & 0x1F);               // a held key counts even while it navigates
  }
  static uint32_t tHist = 0; static bool hOn = false;
  const bool on = uiPage == PG_T_PULSE || uiPage == PG_T_POWER;   // v8.2: page work only on the pages that plot it
  if (on && !hOn) { gHistCount = 0; gHistHead = 0; tHist = now - 500; }
  hOn = on;
  if (on && (uint32_t)(now - tHist) >= 500) {
    tHist = now;
    const uint32_t hz[3] = {gD.wheelR_hz, gD.wheelL_hz, gD.rpm_hz};
    for (int k = 0; k < 3; k++) gHistHz[k][gHistHead] = gDio ? (uint16_t)(hz[k] > 65535 ? 65535 : hz[k]) : 0xFFFF;
    gHistBat[gHistHead] = gDio ? gD.bat_mv : 0xFFFF;     // 0xFFFF = no data (gap in the trace)
    gHistHead = (gHistHead + 1) % HIST_N; if (gHistCount < HIST_N) gHistCount++;
  }
}

static int popc(uint32_t v) { return __builtin_popcount(v); }
static uint16_t vdCol(uint8_t v)
{ const uint16_t c[] = {C_DIM, C_CYAN, C_GREEN, C_AMBER, C_RED}; return c[v <= (uint8_t)VD_FAIL ? v : (uint8_t)VD_FAIL]; }
static bool running(uint32_t reqMs, uint32_t now) { return reqMs && (uint32_t)(now - reqMs) < TEST_RUNNING_MS; }
static const char *rgbName(int m)
{ static const char *const n[] = {"OFF", "CHASE", "RED", "GREEN", "BLUE", "WHITE"}; return (m >= 0 && m <= 5) ? n[m] : "?"; }
static void fmtV(uint32_t mv, char *b, size_t n) { snprintf(b, n, "%lu.%lu", (unsigned long)(mv / 1000), (unsigned long)(mv % 1000 / 100)); }

static const char *const HT_NAME[12] = {"STM LINK", "NAV KEYS", "ENCODER", "SD CARD", "GPS", "BATTERY",
                                        "GEARS", "ANALOG", "PULSES", "RPM LEDS", "DAQ LINK", "DISPLAY"};
// One verdict per health tile. v = short value text shown big on the tile.
static uint8_t healthVerdict(int i, uint32_t now, char *v, size_t n)
{
  snprintf(v, n, "--");
  switch (i) {
    case 0:                                              // STM LINK ($DIO stream)
      if (!gD.dio_count) { snprintf(v, n, "NO DIAG"); return VD_NONE; }
      if (!gDio) { snprintf(v, n, "LOST"); return VD_FAIL; }
      snprintf(v, n, "ONLINE"); return VD_PASS;
    case 1: {                                            // NAV KEYS: all five seen, none stuck, heartbeat
      if (gDio && gD.stuck) { snprintf(v, n, "STUCK"); return VD_FAIL; }
      if (gNavHbCount && !navLinkAlive(now)) { snprintf(v, n, "NO HB"); return VD_FAIL; }
      const int s = popc(gKeySeen & 0x1F); snprintf(v, n, "%d/5", s);
      if (!gDio && !gNavHbCount) return VD_NONE;
      return s == 5 ? VD_PASS : VD_LIVE; }
    case 2: {                                            // ENCODER: turned at least two detents
      const int32_t r = gEncHi - gEncLo; const int32_t ev = gEncUiSum < 0 ? -gEncUiSum : gEncUiSum;
      if (!gDio && !gEncUiMs) return VD_NONE;
      if (gDio) snprintf(v, n, "%ld", (long)gD.enc); else snprintf(v, n, "%+ld", (long)gEncUiSum);
      if (r >= 8 || ev >= 2) return VD_PASS;
      snprintf(v, n, "TURN"); return VD_LIVE; }
    case 3:                                              // SD CARD self-test result
      if (running(gTestSdReqMs, now)) { snprintf(v, n, "RUNNING"); return VD_LIVE; }
      if (!gDst) return VD_NONE;
      switch (gD.sd_test) {
        case 1: snprintf(v, n, "%luMB", (unsigned long)gD.sd_cap_mb); return VD_PASS;
        case 2: snprintf(v, n, "NO MOUNT"); return VD_FAIL;
        case 3: snprintf(v, n, "IO ERR"); return VD_FAIL;
        case 4: snprintf(v, n, "VERIFY"); return VD_FAIL;
        case 5: snprintf(v, n, "LOGGING"); return VD_WARN;
        default: if (gD.sd_err == 200) { snprintf(v, n, "WDT SKIP"); return VD_WARN; }
                 snprintf(v, n, "RUN"); return VD_LIVE;
      }
    case 4:                                              // GPS UART (bytes + valid NMEA)
      if (!gDst) return VD_NONE;
      if (!gD.gps_Bps) { snprintf(v, n, "SILENT"); return VD_FAIL; }
      if (!gD.nmea_ok) { snprintf(v, n, "NO NMEA"); return VD_WARN; }
      if (gD.nmea_bad * 10 > gD.nmea_ok) { snprintf(v, n, "%lu BAD", (unsigned long)gD.nmea_bad); return VD_WARN; }
      snprintf(v, n, "%luB/S", (unsigned long)gD.gps_Bps); return VD_PASS;
    case 5:                                              // BATTERY (12k/2.2k divider)
      if (!gDio) return VD_NONE;
      fmtV(gD.bat_mv, v, n); strncat(v, "V", n - strlen(v) - 1);
      if (gD.bat_mv < 6000) return VD_WARN;              // bench: board on USB, no 12 V
      return (gD.bat_mv >= 11500 && gD.bat_mv <= 15500) ? VD_PASS : VD_FAIL;
    case 6: {                                            // GEARS: at most one input active
      if (!gDio) return VD_NONE;
      const int pc = popc(gD.gears & 0x3F);
      if (pc > 1) { snprintf(v, n, "MULTI"); return VD_FAIL; }
      if (pc == 0) { snprintf(v, n, "N"); return VD_LIVE; }
      snprintf(v, n, "%d", __builtin_ctz(gD.gears & 0x3F) + 1); return VD_PASS; }
    case 7:                                              // ANALOG: VDDA sane, no input pinned to a rail
      if (!gDio) return VD_NONE;
      if (gD.vdda_mv < 3000 || gD.vdda_mv > 3600) { snprintf(v, n, "VDDA"); return VD_FAIL; }
      if (gD.brake_mv < 30 || gD.brake_mv > 3270 || gD.thr_mv < 30 || gD.thr_mv > 3270 || gD.ect_mv > 3270)
        { snprintf(v, n, "RAIL"); return VD_WARN; }
      snprintf(v, n, "OK"); return VD_PASS;
    case 8: {                                            // PULSES: noise mask, else live max frequency
      if (!gDio) return VD_NONE;
      if (gD.noise) { snprintf(v, n, "NOISE"); return VD_WARN; }
      uint32_t m = gD.wheelR_hz; if (gD.wheelL_hz > m) m = gD.wheelL_hz; if (gD.rpm_hz > m) m = gD.rpm_hz;
      snprintf(v, n, "%luHZ", (unsigned long)m); return VD_LIVE; }
    case 9:                                              // RPM LEDS: no feedback wire, visual check
      if (!gDst) return VD_NONE;
      snprintf(v, n, "%s", rgbName(gD.rgb_mode)); return VD_LIVE;
    case 10:                                             // DAQ UART loopback
      if (running(gTestDaqReqMs, now)) { snprintf(v, n, "RUNNING"); return VD_LIVE; }
      if (!gDst) return VD_NONE;
      switch (gD.daq) {
        case 1: snprintf(v, n, "OK"); return VD_PASS;
        case 2: snprintf(v, n, "NO REPLY"); return VD_FAIL;
        case 3: snprintf(v, n, "GARBLED"); return VD_FAIL;
        default: snprintf(v, n, "RUN"); return VD_LIVE;
      }
    default:                                             // DISPLAY pipeline
      snprintf(v, n, "%uFPS", gFps); return gFps >= 20 ? VD_PASS : VD_WARN;
  }
}

static const char *espResetTxt(esp_reset_reason_t r)
{
  switch (r) {
    case ESP_RST_POWERON: return "POWER ON"; case ESP_RST_SW: return "SOFTWARE"; case ESP_RST_PANIC: return "CRASH";
    case ESP_RST_INT_WDT: return "INT WDT"; case ESP_RST_TASK_WDT: return "TASK WDT"; case ESP_RST_WDT: return "WDT";
    case ESP_RST_BROWNOUT: return "BROWNOUT"; case ESP_RST_EXT: return "RESET PIN"; case ESP_RST_DEEPSLEEP: return "WAKE";
    default: return "OTHER";
  }
}
static const char *stmResetTxt(uint8_t r)
{ static const char *const t[] = {"OTHER", "POWER ON", "RESET PIN", "SOFTWARE", "WATCHDOG", "BROWNOUT"}; return r <= 5 ? t[r] : "?"; }

// ---- TEST 1: board health overview (each tile opens its screen) ----
static void pgTestHealth(uint32_t now)
{
  char v[16]; int pass = 0, fail = 0, warn = 0; uint8_t vds[12];
  for (int i = 0; i < 12; i++) {
    const Rect r = HT_R(i);
    const uint8_t vd = healthVerdict(i, now, v, sizeof v); vds[i] = vd;
    pass += vd == VD_PASS; fail += vd == VD_FAIL; warn += vd == VD_WARN;
    const uint16_t vc = vdCol(vd), bg = gPressIdx == i ? C_PANEL2 : C_PANEL;
    card(r.x, r.y, r.w, r.h, bg);
    aaRRect(r.x, r.y + 10, 4, r.h - 20, 2, vd == VD_NONE ? C_TRACK : vc);
    txt(HT_NAME[i], r.x + 12, r.y + 10, F11, C_LABEL);
    txtFit(v, r.x + 12, r.y + r.h - 10, r.w - 22, F20, vd == VD_NONE ? C_DIM : (vd == VD_PASS ? C_WHITE : vc));
  }
  card(X0, 236, HW, 76); txt("PASSED", X0 + 12, 247, F11, C_LABEL);
  char b[16]; snprintf(b, sizeof b, "%d/12", pass);
  txt(b, X0 + 12, 264, F40, fail ? C_RED : (warn ? C_AMBER : C_GREEN));
  for (int i = 0; i < 12; i++)
    aaRRect(X0 + 124 + (i % 6) * 16, 262 + (i / 6) * 18, 12, 12, 3, vds[i] == VD_NONE ? C_TRACK : vdCol(vds[i]));
}

// ---- TEST 2: navigation keys + encoder (PUSH = capture mode, hold PUSH ends) ----
static void navKey(int cx, int cy, int w, int k, const char *lbl, uint32_t now)
{
  const bool held = gDio && (gD.keys & (1u << k)), stuck = gDio && (gD.stuck & (1u << k));
  const bool flash = gKeyCnt[k] && msSince(now, gKeyFlashMs[k]) < 250, seen = gKeySeen & (1u << k);
  const uint16_t fill = stuck ? C_RED : (held ? C_WHITE : (flash ? C_GREEN : C_PANEL2));
  const uint16_t edge = stuck ? C_RED : (seen ? C_GREEN : C_LINE);
  const int r = k == 4 ? w / 2 : 10;
  aaRRect(cx - w / 2, cy - w / 2, w, w, r, fill);
  for (int i = 0; i < 2; i++) aaRRectLine(cx - w / 2 + i, cy - w / 2 + i, w - 2 * i, w - 2 * i, r - i, edge);
  txtM(lbl, cx, cy, F16, (held || flash) ? C_INK : (seen ? C_WHITE : C_DIM), AL_C);
}
static void pgTestNav(uint32_t now)
{
  char b[24];
  card(X0, Y0, HW, Y1 - Y0);
  const int cx = X0 + HW / 2, cy = 112, d = 58, w = 52;
  navKey(cx, cy - d, w, 0, "UP", now); navKey(cx, cy + d, w, 1, "DN", now);
  navKey(cx - d, cy, w, 2, "LT", now); navKey(cx + d, cy, w, 3, "RT", now);
  navKey(cx, cy, w, 4, "OK", now);
  snprintf(b, sizeof b, "%d/5", popc(gKeySeen & 0x1F)); statRow(X0 + 12, 196, HW - 24, "KEYS SEEN", b, popc(gKeySeen & 0x1F) == 5 ? C_GREEN : C_WHITE);
  if (gKeyCap) chip(X0 + 12, 244, HW - 24, 56, "CAPTURING", ((now / 400) & 1) ? C_GREEN : mix565(C_GREEN, C_PANEL, 90), C_INK);
  else chip(X0 + 12, 244, HW - 24, 56, "PUSH = KEY TEST", C_PANEL2, C_WHITE);

  card(XR, Y0, X1 - XR, Y1 - Y0);
  const int ex = XR + (X1 - XR) / 2, ey = 80, er = 58;
  aaCircle(ex, ey, er, C_PANEL2); aaRing(ex, ey, er, C_LINE);
  for (int t = 0; t < 24; t++) {
    const float a = t * 0.2618f;
    aaLine(ex + (int)((er - 8) * cosf(a)), ey + (int)((er - 8) * sinf(a)), ex + (int)((er - 2) * cosf(a)), ey + (int)((er - 2) * sinf(a)), C_LINE);
  }
  const int32_t cnt = gDio ? gD.enc : gEncUiSum;
  const float a = cnt * 0.2618f / 4.0f - 1.5708f;
  fb.drawWideLine(ex, ey, ex + (er - 12) * cosf(a), ey + (er - 12) * sinf(a), 4, C_GREEN);
  aaCircle(ex, ey, 24, C_PANEL);
  snprintf(b, sizeof b, "%ld", (long)cnt); txtM(gDio || gEncUiMs ? b : "--", ex, ey, F20, C_WHITE, AL_C);
  const int rx = XR + 12, rw = X1 - XR - 24;
  const bool fresh = gEncUiMs && msSince(now, gEncUiMs) < 300;
  snprintf(b, sizeof b, "%+ld", (long)gEncUiSum); statRow(rx, 150, rw, "KNOB EVENTS", gEncUiMs ? b : "--", fresh ? C_GREEN : C_WHITE);
  const bool hb = navLinkAlive(now);
  statRow(rx, 188, rw, "HEARTBEAT", !gNavHbCount ? "--" : (hb ? "OK" : "LOST"), !gNavHbCount ? C_DIM : (hb ? C_GREEN : C_RED));
  if (gDio && gD.stuck) snprintf(b, sizeof b, "%s%s%s%s%s", (gD.stuck & 1) ? "U" : "", (gD.stuck & 2) ? "D" : "",
                                 (gD.stuck & 4) ? "L" : "", (gD.stuck & 8) ? "R" : "", (gD.stuck & 16) ? "P" : "");
  else snprintf(b, sizeof b, gDio ? "NONE" : "--");
  statRow(rx, 226, rw, "STUCK KEYS", b, (gDio && gD.stuck) ? C_RED : (gDio ? C_GREEN : C_DIM));
  snprintf(b, sizeof b, "%lu / %lu", (unsigned long)gUiLines, (unsigned long)gUiBad);
  statRow(rx, 264, rw, "LINES OK / BAD", b, gUiBad ? C_AMBER : C_WHITE);
}

// ---- TEST 3: gear switches + analog inputs ----
static void analogRow(int x, int y, int w, const char *lbl, uint16_t mv, uint16_t col)
{
  char b[12]; snprintf(b, sizeof b, "%u MV", mv);
  statRow(x, y, w, lbl, gDio ? b : "--", gDio ? C_WHITE : C_DIM);
  const bool rail = gDio && (mv < 30 || mv > 3270);
  hbar(x, y + 34, w, 10, gDio ? mv / 3300.0f : 0, rail ? C_AMBER : col);
}
static void pgTestInput()
{
  char b[8];
  card(X0, Y0, HW, Y1 - Y0); cardLabel("GEAR INPUTS", X0, Y0);
  const int gw = (HW - 24 - 2 * GAP) / 3;
  for (int i = 0; i < 6; i++) {
    const int x = X0 + 12 + (i % 3) * (gw + GAP), y = Y0 + 34 + (i / 3) * 70;
    const bool on = gDio && (gD.gears & (1u << i));
    aaRRect(x, y, gw, 62, 8, on ? C_GREEN : C_PANEL2);
    snprintf(b, sizeof b, "%d", i + 1);
    txtM(b, x + gw / 2, y + 31, F32, on ? C_INK : (gDio ? C_SILVER : C_DIM), AL_C);
  }
  const int pc6 = popc(gD.gears & 0x3F);
  const char *g = !gDio ? "--" : (pc6 > 1 ? "MULTI" : (pc6 == 0 ? "N" : nullptr));
  if (!g) { snprintf(b, sizeof b, "%d", __builtin_ctz(gD.gears & 0x3F) + 1); g = b; }
  aaRRect(X0 + 12, 190, HW - 24, 110, 8, C_PANEL2);
  txt("SELECTED", X0 + 24, 200, F11, C_LABEL);
  txtFit(g, X0 + HW / 2, 286, HW - 60, F68, !gDio ? C_DIM : (pc6 > 1 ? C_RED : (pc6 == 0 ? C_GREEN : C_WHITE)), AL_C);

  card(XR, Y0, X1 - XR, Y1 - Y0); cardLabel("ANALOG INPUTS", XR, Y0);
  const int rx = XR + 12, rw = X1 - XR - 24;
  analogRow(rx, 36, rw, "BRAKE", gD.brake_mv, C_RED);
  analogRow(rx, 100, rw, "THROTTLE", gD.thr_mv, C_GREEN);
  analogRow(rx, 164, rw, "COOLANT SENSOR", gD.ect_mv, C_CYAN);
  char v[12]; fmtV(gD.vdda_mv, v, sizeof v); strncat(v, " V", sizeof v - strlen(v) - 1);
  const bool vok = gD.vdda_mv >= 3000 && gD.vdda_mv <= 3600;
  statRow(rx, 246, rw, "VDDA (REFERENCE)", gDio ? v : "--", !gDio ? C_DIM : (vok ? C_GREEN : C_RED));
}

// ---- trace plot for the 60 s histories (0xFFFF = gap) ----
static void plotTrace(int x, int y, int w, int h, const uint16_t *ring, float lo, float hi, uint16_t col)
{
  int px = -1, py = 0;
  for (int i = 0; i < gHistCount; i++) {
    const int idx = (gHistHead - gHistCount + i + HIST_N) % HIST_N;
    const uint16_t v = ring[idx];
    if (v == 0xFFFF) { px = -1; continue; }
    const int sx = x + w - (gHistCount - i) * w / HIST_N;
    const int sy = y + h - 1 - (int)(clampf((v - lo) / (hi - lo), 0, 1) * (h - 1));
    if (px >= 0) aaLine(px, py, sx, sy, col); else fb.drawPixel(sx, sy, col);
    px = sx; py = sy;
  }
}

// ---- TEST 4: wheel speed + RPM pulse inputs ----
static void pgTestPulse()
{
  char b[16];
  static const char *const NM[3] = {"WHEEL R", "WHEEL L", "RPM INPUT"};
  static const uint16_t TC[3] = {C_CYAN, C_MAGENTA, C_AMBER};
  const uint32_t hz[3] = {gD.wheelR_hz, gD.wheelL_hz, gD.rpm_hz};
  uint32_t top = 10;
  for (int i = 0; i < 3; i++) {
    const int x = X0 + i * (TW3 + GAP), w = (i == 2) ? X1 - x : TW3;
    card(x, Y0, w, 120);
    aaRRect(x + 12, Y0 + 12, 22, 6, 3, TC[i]);
    txt(NM[i], x + 40, Y0 + 9, F13, C_LABEL);
    if (gDio && (gD.noise & (1u << i))) chip(x + w - 66, Y0 + 32, 54, 22, "NOISE", C_AMBER, C_INK);
    snprintf(b, sizeof b, "%lu", (unsigned long)hz[i]);
    txt("HZ", x + w - 12, Y0 + 96, F13, C_LABEL, AL_R);
    txtFit(gDio ? b : "--", x + w - 40, Y0 + 109, w - 60, F40, gDio ? C_WHITE : C_DIM, AL_R);
    if (i == 2 && gDio) { snprintf(b, sizeof b, "%lu RPM", (unsigned long)(hz[2] * 60u)); txtFit(b, x + 12, Y0 + 49, w - 84, F13, C_LABEL); }
    if (hz[i] > top) top = hz[i];
  }
  for (int k = 0; k < 3; k++) for (int i = 0; i < gHistCount; i++) {
    const uint16_t v = gHistHz[k][(gHistHead - gHistCount + i + HIST_N) % HIST_N];
    if (v != 0xFFFF && v > top) top = v;
  }
  card(X0, 136, CW_FULL, Y1 - 136); cardLabel("LAST 60 S", X0, 136);
  const int gx = X0 + 12, gy = 166, gw = CW_FULL - 24, gh = Y1 - 12 - gy;
  for (int i = 1; i < 4; i++) fb.drawFastHLine(gx, gy + gh * i / 4, gw, C_TRACK);
  snprintf(b, sizeof b, "%lu HZ", (unsigned long)top); txt(b, X1 - 12, 147, F13, C_LABEL, AL_R);
  for (int k = 0; k < 3; k++) plotTrace(gx, gy, gw, gh, gHistHz[k], 0, (float)top * 1.1f, TC[k]);
}

// ---- TEST 5: power (battery, STM32 analog reference, resets) ----
static void pgTestPower(uint32_t now)
{
  char b[24];
  card(X0, Y0, HW, Y1 - Y0); cardLabel("BATTERY", X0, Y0);
  const uint32_t mv = gD.bat_mv;
  const uint16_t bc = !gDio ? C_DIM : (mv < 6000 ? C_AMBER : (mv < 11500 || mv > 15500 ? C_RED : (mv < 12000 ? C_AMBER : C_GREEN)));
  fmtV(mv, b, sizeof b);
  txt("V", X0 + HW - 12, 74, F16, C_LABEL, AL_R);
  txtFit(gDio ? b : "--", X0 + HW - 34, 90, HW - 60, F52, gDio ? C_WHITE : C_DIM, AL_R);
  const int sx = X0 + 12, sw = HW - 24, sy = 110;
  auto vx = [&](float v) { return sx + (int)(clampf((v - 9.0f) / 7.0f, 0, 1) * sw); };
  fb.fillRect(sx, sy, vx(11.5f) - sx, 10, C_DKRED);
  fb.fillRect(vx(11.5f), sy, vx(12.0f) - vx(11.5f), 10, mix565(C_AMBER, C_PANEL, 120));
  fb.fillRect(vx(12.0f), sy, vx(15.0f) - vx(12.0f), 10, mix565(C_GREEN, C_PANEL, 120));
  fb.fillRect(vx(15.0f), sy, sx + sw - vx(15.0f), 10, C_DKRED);
  if (gDio && mv >= 6000) { const int k = vx(mv / 1000.0f); aaTri(k - 7, sy - 10, k + 7, sy - 10, k, sy, bc); fb.fillRect(k - 1, sy, 3, 10, C_WHITE); }
  txt("9", sx, sy + 16, F11, C_LABEL); txt("16", sx + sw, sy + 16, F11, C_LABEL, AL_R);
  txt("LAST 60 S", sx, 150, F11, C_LABEL);
  aaRRectLine(sx, 168, sw, Y1 - 12 - 168, 4, C_TRACK);
  plotTrace(sx + 1, 169, sw - 2, Y1 - 14 - 168, gHistBat, 9000, 16000, bc == C_DIM ? C_SILVER : bc);

  card(XR, Y0, X1 - XR, Y1 - Y0); cardLabel("SUPPLY AND RESETS", XR, Y0);
  const int rx = XR + 12, rw = X1 - XR - 24;
  fmtV(gD.vdda_mv, b, sizeof b); strncat(b, " V", sizeof b - strlen(b) - 1);
  const bool vok = gD.vdda_mv >= 3000 && gD.vdda_mv <= 3600;
  statRow(rx, 36, rw, "STM32 VDDA", gDio ? b : "--", !gDio ? C_DIM : (vok ? C_GREEN : C_RED));
  fmtUp(gD.up_s, b, sizeof b); statRow(rx, 74, rw, "STM32 UPTIME", gDst ? b : "--", gDst ? C_WHITE : C_DIM);
  statRow(rx, 112, rw, "STM32 RESET", gDst ? stmResetTxt(gD.reset) : "--", !gDst ? C_DIM : (gD.reset == 4 || gD.reset == 5 ? C_RED : C_WHITE));
  fmtUp(now / 1000, b, sizeof b); statRow(rx, 150, rw, "DISPLAY UPTIME", b, C_WHITE);
  const bool bad = gEspReset == ESP_RST_PANIC || gEspReset == ESP_RST_INT_WDT || gEspReset == ESP_RST_TASK_WDT ||
                   gEspReset == ESP_RST_WDT || gEspReset == ESP_RST_BROWNOUT;
  statRow(rx, 188, rw, "DISPLAY RESET", espResetTxt(gEspReset), bad ? C_RED : C_WHITE);
  snprintf(b, sizeof b, "%u.%u V", cfg.vbatAlert10 / 10u, cfg.vbatAlert10 % 10u); statRow(rx, 226, rw, "ALERT BELOW", b, C_AMBER);
}

// ---- TEST 6: SD card (STM32 4 KB write / read / verify on selftest.bin) ----
static void pgTestSd(uint32_t now)
{
  char b[24], v[16];
  card(X0, Y0, HW, Y1 - Y0); cardLabel("SD SELF TEST", X0, Y0);
  const uint8_t vd = healthVerdict(3, now, v, sizeof v);
  chip(X0 + 12, Y0 + 30, HW - 24, 56, vd == VD_PASS ? "PASS" : v, vd == VD_NONE ? C_PANEL2 : vdCol(vd), vd == VD_NONE ? C_DIM : C_INK);
  const int x = X0 + 12, w = HW - 24; const bool ok = gDst && gD.sd_test == 1;
  snprintf(b, sizeof b, "%lu MS", (unsigned long)gD.sd_wr_ms); statRow(x, 104, w, "WRITE 4 KB", ok ? b : "--", ok ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%lu MS", (unsigned long)gD.sd_rd_ms); statRow(x, 142, w, "READ 4 KB", ok ? b : "--", ok ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%lu MB", (unsigned long)gD.sd_cap_mb); statRow(x, 180, w, "CAPACITY", gDst && gD.sd_cap_mb ? b : "--", gDst && gD.sd_cap_mb ? C_WHITE : C_DIM);
  snprintf(b, sizeof b, "%lu MS", (unsigned long)gD.sd_worst_ms); statRow(x, 218, w, "WORST OPERATION", gDst ? b : "--", !gDst ? C_DIM : (gD.sd_worst_ms > 250 ? C_AMBER : C_WHITE));
  snprintf(b, sizeof b, "%u", gD.sd_err); statRow(x, 256, w, "ERROR CODE", gDst ? b : "--", !gDst ? C_DIM : (gD.sd_err ? C_RED : C_GREEN));

  card(XR, Y0, X1 - XR, 246); cardLabel("LOGGER", XR, Y0);
  const int rx = XR + 12, rw = X1 - XR - 24;
  chip(rx, Y0 + 30, rw, 56, !V.sdOk ? "NO CARD" : (V.sdLog ? "RECORDING" : "READY"), !V.sdOk ? C_RED : (V.sdLog ? C_RED : C_GREEN), C_INK);
  snprintf(b, sizeof b, "%lu", (unsigned long)V.rows); statRow(rx, 104, rw, "ROWS", b, V.sdOk ? C_WHITE : C_DIM);
  statRow(rx, 142, rw, "LOGGING", V.sdLog ? "ON" : "OFF", V.sdLog ? C_GREEN : C_WHITE);
  statRow(rx, 180, rw, "TEST NEEDS", "LOG STOPPED", C_LABEL, F16);
}

// ---- TEST 7: RPM / shift LED strip (the STM32 drives it; checked by eye) ----
static void pgTestLed(uint32_t now)
{
  card(X0, Y0, CW_FULL, 168); cardLabel("STRIP MIRROR", X0, Y0);
  const int mode = gDst ? gD.rgb_mode : -1, N = 8;
  const uint16_t MC[6] = {C_TRACK, C_WHITE, C_RED, C_GREEN, C_BLUE, C_WHITE};
  const int step = (int)((now / 100) % (N * 4));
  for (int i = 0; i < N; i++) {
    const int x = X0 + 36 + i * 56, y = 76;
    uint16_t c = C_TRACK;
    if (mode >= 2) c = MC[mode];
    else if (mode == 1) { const uint16_t CH[4] = {C_RED, C_GREEN, C_BLUE, C_WHITE}; if (step % N == i) c = CH[(step / N) % 4]; }
    aaCircle(x, y, 22, c == C_TRACK ? C_PANEL2 : mix565(c, C_PANEL, 120));
    aaCircle(x, y, 16, c);
  }
  char b[32]; snprintf(b, sizeof b, "STM32 MODE  %s", mode < 0 ? "--" : rgbName(mode));
  txt(b, X0 + 12, 126, F20, mode < 0 ? C_DIM : C_WHITE);
  if (gTestRgbReq >= 0 && mode >= 0 && mode != gTestRgbReq) txt("SYNCING", X1 - 12, 126, F20, C_AMBER, AL_R);
}

// ---- TEST 8: links (STM32 diag stream, nav, GPS, DAQ loopback) ----
static void pgTestLink(uint32_t now)
{
  char b[24];
  card(X0, Y0, HW, Y1 - Y0); cardLabel("STM32 LINK", X0, Y0);
  const int x = X0 + 12, w = HW - 24;
  const uint32_t age = gD.dio_count ? now - gD.dio_ms : 0;
  snprintf(b, sizeof b, "%lu MS", (unsigned long)age);
  statRow(x, 30, w, "DIAG AGE", gD.dio_count ? b : "NEVER", !gD.dio_count ? C_DIM : (gDio ? C_GREEN : C_RED));
  snprintf(b, sizeof b, "%lu / %lu", (unsigned long)gD.dio_count, (unsigned long)gD.dst_count); statRow(x, 66, w, "DIO / DST", b, C_WHITE);
  snprintf(b, sizeof b, "%lu", (unsigned long)gD.bad); statRow(x, 102, w, "BAD DIAG", b, gD.bad ? C_AMBER : C_GREEN);
  snprintf(b, sizeof b, "%lu / %lu", (unsigned long)gTlmLines, (unsigned long)gTlmBad); statRow(x, 138, w, "TLM OK / BAD", b, gTlmBad ? C_AMBER : C_WHITE);
  snprintf(b, sizeof b, "%lu", (unsigned long)gV7.fastCnt); statRow(x, 174, w, "V7 FRAMES", b, gV7Live ? C_GREEN : C_DIM);
  snprintf(b, sizeof b, "%lu / %lu", (unsigned long)gD.link_drop, (unsigned long)gD.link_err);
  statRow(x, 210, w, "STM TX DROP / ERR", gDst ? b : "--", (gD.link_drop || gD.link_err) ? C_AMBER : C_WHITE);
  const bool hb = navLinkAlive(now);
  statRow(x, 246, w, "NAV HEARTBEAT", !gNavHbCount ? "--" : (hb ? "OK" : "LOST"), !gNavHbCount ? C_DIM : (hb ? C_GREEN : C_RED));

  card(XR, Y0, X1 - XR, 246); cardLabel("GPS AND DAQ", XR, Y0);
  const int rx = XR + 12, rw = X1 - XR - 24;
  snprintf(b, sizeof b, "%lu", (unsigned long)gD.gps_Bps); statRow(rx, 30, rw, "GPS BYTES / S", gDst ? b : "--", !gDst ? C_DIM : (gD.gps_Bps ? C_GREEN : C_RED));
  snprintf(b, sizeof b, "%lu / %lu", (unsigned long)gD.nmea_ok, (unsigned long)gD.nmea_bad); statRow(rx, 66, rw, "GPS OK / BAD", gDst ? b : "--", gD.nmea_bad ? C_AMBER : C_WHITE);
  char v[16]; const uint8_t vd = healthVerdict(10, now, v, sizeof v);
  txt("DAQ LOOPBACK", rx, 120, F13, C_LABEL);
  chip(rx, 142, rw, 56, v, vd == VD_NONE ? C_PANEL2 : vdCol(vd), vd == VD_NONE ? C_DIM : C_INK);
}

// ---- TEST 9: display self-test (pipeline, memory, touch crosshair, pixel test) ----
static void pgTestDisp(uint32_t now)
{
  char b[24];
  card(X0, Y0, HW, 246); cardLabel("PIPELINE", X0, Y0);
  const int x = X0 + 12, w = HW - 24;
  snprintf(b, sizeof b, "%u", gFps); statRow(x, 30, w, "FRAMES / S", b, gFps >= 25 ? C_GREEN : (gFps >= 15 ? C_AMBER : C_RED));
  snprintf(b, sizeof b, "%.1f MS", pfRenderUs / 1000.0f); statRow(x, 66, w, "RENDER", b, C_WHITE);
  snprintf(b, sizeof b, "%.1f / %.1f", gPushAvgUs / 1000.0f, gPushMaxUs / 1000.0f); statRow(x, 102, w, "PUSH AVG / MAX", b, C_WHITE);
  snprintf(b, sizeof b, "%lu K", (unsigned long)(ESP.getFreeHeap() / 1024)); statRow(x, 138, w, "HEAP FREE", b, ESP.getFreeHeap() < 40000 ? C_RED : C_WHITE);
  snprintf(b, sizeof b, "%lu K", (unsigned long)(ESP.getFreePsram() / 1024)); statRow(x, 174, w, "PSRAM FREE", b, C_WHITE);
  const unsigned rs = gRenderTask ? uxTaskGetStackHighWaterMark(gRenderTask) : 0, ls = gLogicTask ? uxTaskGetStackHighWaterMark(gLogicTask) : 0;
  snprintf(b, sizeof b, "%u / %u", rs, ls); statRow(x, 210, w, "STACK FREE R / L", b, (rs < 1024 || ls < 1024) ? C_AMBER : C_WHITE);

  card(XR, Y0, X1 - XR, Y1 - Y0); cardLabel("TOUCH", XR, Y0);
  const int rx = XR + 12, rw = X1 - XR - 24;
  const bool fresh = gTchCnt && msSince(now, gTchMs) < 1500;
  snprintf(b, sizeof b, "%d, %d", gTchX, gTchY); statRow(rx, 30, rw, "LAST X, Y", gTchCnt ? b : "--", fresh ? C_GREEN : C_WHITE);
  snprintf(b, sizeof b, "%lu", (unsigned long)gTchCnt); statRow(rx, 66, rw, "TOUCHES", b, C_WHITE);
  snprintf(b, sizeof b, "%u%%", cfg.brt); statRow(rx, 102, rw, "BACKLIGHT", b, C_WHITE);
  txt("TOUCH ANYWHERE", XR + (X1 - XR) / 2, 200, F16, C_DIM, AL_C);
  static const int16_t TP[5][2] = {{24, 40}, {456, 40}, {24, 296}, {456, 296}, {240, 172}};
  for (int i = 0; i < 5; i++) { aaRing(TP[i][0], TP[i][1], 8, C_LINE); fb.drawFastHLine(TP[i][0] - 12, TP[i][1], 24, C_LINE); fb.drawFastVLine(TP[i][0], TP[i][1] - 12, 24, C_LINE); }
}

static void drawTouchCross(uint32_t now)
{
  if (uiPage != PG_T_DISP || !gTchCnt || msSince(now, gTchMs) > 3000) return;
  fb.drawFastHLine(0, gTchY, SCR_W, C_GREEN); fb.drawFastVLine(gTchX, 0, SCR_H, C_GREEN);
  aaRing(gTchX, gTchY, 14, C_GREEN); aaRing(gTchX, gTchY, 15, C_GREEN);
}
static bool drawPixelTest(uint32_t now)
{
  if (!gPixUntil || (int32_t)(gPixUntil - now) <= 0) return false;
  static const uint16_t PC[5] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000};
  const int k = (int)((now - gPixStart) / 700); fb.fillScreen(PC[k < 5 ? k : 4]);
  return true;
}

// ---- SETUP: 3 fixed screens (no scrolling), big draggable sliders ----
static void setSlider(const SetItem &it, const Rect &r, bool editing, uint16_t pc, uint16_t bg)
{
  int mn = 0, mx = 1, st = 1; sliderSpec(it.id, mn, mx, st); const int v = sliderGet(it.id);
  char b[12]; const char *unit; sliderFmt(it.id, v, b, sizeof b, unit);
  txt(it.label, r.x + 16, r.y + 12, F16, C_LABEL);
  const int uw = txtW(unit, F13) + 6;
  txt(unit, r.x + r.w - 16, r.y + 14, F13, C_LABEL, AL_R);
  txt(b, r.x + r.w - 16 - uw, r.y + 6, F25, editing ? C_GREEN : C_WHITE, AL_R);
  const int tx = setTrackX0(r), tw = setTrackW(r), ty = r.y + 44;
  const float f = (v - mn) / (float)(mx - mn); const int kx = tx + (int)(f * tw);
  aaRRect(tx, ty, tw, 12, 6, C_TRACK);
  aaRRect(tx, ty, kx - tx + 6, 12, 6, editing ? C_GREEN : pc);
  aaCircle(kx, ty + 6, 12, editing ? C_GREEN : C_WHITE);
  aaCircle(kx, ty + 6, 5, bg);
}
static void setToggle(const SetItem &it, const Rect &r)
{
  bool on = false; const char *t = "";
  uint16_t fill = C_TRACK, fg = C_LABEL;
  switch (it.id) {
    case S_ALERTS: on = cfg.alerts; break;
    case S_BADGE:  on = cfg.badge; break;
    case S_FAST:   on = cfg.fastSync; break;
    case S_SOURCE: t = simEnabled ? "SIM" : "LIVE"; fill = simEnabled ? C_AMBER : C_GREEN; fg = C_INK; break;
    case S_HOME:   t = cfg.home ? "TRACK" : "MAIN"; fill = C_PURPLE; fg = C_INK; break;
    case S_THEME:  t = TH.name; fill = C_PURPLE; fg = C_INK; break;
    case S_DIAL:   { static const char *const DN[DIAL_COUNT] = {"RING", "SWEEP", "OFFSET"}; t = DN[cfg.dial % DIAL_COUNT];
                     fill = cfg.theme == TH_ARC ? C_PURPLE : C_TRACK; fg = cfg.theme == TH_ARC ? C_INK : C_LABEL; } break;
    case S_LEDSTYLE: t = shift_style_name(cfg.ledStyle); fill = cfg.ledStyle < SLS_OFF ? C_PURPLE : C_TRACK; fg = cfg.ledStyle < SLS_OFF ? C_INK : C_LABEL; break;
    default: break;
  }
  if (!t[0]) { t = on ? "ON" : "OFF"; fill = on ? C_GREEN : C_TRACK; fg = on ? C_INK : C_LABEL; }
  if (r.w >= 200) {                                    // label left, value chip right
    const int pw = r.w >= 400 ? 140 : 76;
    txtM(it.label, r.x + 16, r.y + r.h / 2, r.w >= 400 ? F20 : F16, C_WHITE);
    chip(r.x + r.w - pw - 12, r.y + 12, pw, r.h - 24, t, fill, fg);
  } else {                                             // narrow tile: label on top, chip below
    txt(it.label, r.x + 12, r.y + 9, F11, C_LABEL);
    chip(r.x + 10, r.y + 28, r.w - 20, r.h - 36, t, fill, fg);
  }
}
static void pgSettings(uint32_t now)
{
  const uint16_t pc = MODES[MD_SETUP].col;
  FocusInfo fo; const bool hasF = focusInfo(uiPage, nav.focus[uiPage], fo);
  for (int i = 0, n = setCount(uiPage); i < n; i++) {
    const SetItem &it = *setItem(uiPage, i); const Rect &r = it.r;
    const bool pressed = gPressIdx == i, armed = nav.armedId == (int8_t)it.id;
    const bool editing = nav.edit && hasF && fo.id == it.id;
    const uint16_t bg = pressed ? C_PANEL2 : C_PANEL;
    card(r.x, r.y, r.w, r.h, bg);
    if (it.kind == WK_SLIDER) setSlider(it, r, editing, pc, bg);
    else if (it.kind == WK_TOGGLE) setToggle(it, r);
    else {
      const bool test = it.id == S_LEDTEST && gLedTestUntil;
      const uint16_t fc = armed ? C_RED : (it.confirm ? C_STOP_BG : (test ? C_GO_BG : bg));
      if (armed || it.confirm || test) aaRRect(r.x, r.y, r.w, r.h, RAD, fc);
      txtFit(armed ? "CONFIRM" : it.label, r.x + r.w / 2, r.y + r.h / 2 + 10, r.w - 20, F20, C_WHITE, AL_C);
    }
    if (hasF && fo.id == it.id && nav.ring) {
      const uint16_t rc = editing ? C_GREEN : C_FOCUS;
      for (int k = 0; k < 2; k++) aaRRectLine(r.x + k, r.y + k, r.w - 2 * k, r.h - 2 * k, RAD, rc);
    }
  }
  if (uiPage == PG_SET_SHIFT) {                         // live preview: the 8 strip LEDs + the screen bar, same maths
    const Rect &p = R_SHIFT_PREVIEW;
    card(p.x, p.y, p.w, p.h);
    const int n = 8, lw = 18, lg = 6, lx = p.x + 12;
    const uint16_t r16 = (uint16_t)clampf(gDispRpm, 0, 65535);
    for (int i = 0; i < n; i++) {
      const uint32_t c = gDispRpmOk ? shift_led(cfg.ledStyle, r16, cfg.ledStart, cfg.shift, (unsigned)i, (unsigned)n, now) : 0;
      aaCircle(lx + lw / 2 + i * (lw + lg), p.y + 20, lw / 2, c ? c888(c) : C_TRACK);
    }
    shiftBar(p.x + 12, p.y + 40, p.w - 24, 18, 30, now);
    char b[16];
    if (gDispRpmOk) snprintf(b, sizeof b, "%d", ((int)gDispRpm + 25) / 50 * 50); else snprintf(b, sizeof b, "--");
    txt(b, p.x + p.w - 12, p.y + 12, F16, gDispRpmOk ? C_WHITE : C_DIM, AL_R);
  }
}

// buttons on pages (styles reflect armed / enabled / pressed state)
static void drawPageButtons()
{
  const PageGroup &g = GROUPS[uiPage];
  const uint32_t now = millis();
  for (int i = 0; i < g.n; i++) {
    const Widget &w = g.w[i]; const bool armed = nav.armedId == (int8_t)w.id, en = widgetEnabled(w.id), pr = gPressIdx == i;
    const char *conf = "PUSH AGAIN";
    switch (w.id) {
      case W_SET_SF:      button(w.r, armed ? conf : "SET START", armed ? BS_ARMED : (en ? BS_NORMAL : BS_OFF), pr); break;
      case W_SET_SECTOR:  button(w.r, armed ? conf : "SET SECTOR", armed ? BS_ARMED : (en ? BS_NORMAL : BS_OFF), pr); break;
      case W_RESET_BEST:  button(w.r, armed ? conf : "RESET BEST", armed ? BS_ARMED : (en ? BS_DANGER : BS_OFF), pr); break;
      case W_CLEAR_TRACK: button(w.r, armed ? conf : "CLEAR", armed ? BS_ARMED : (en ? BS_DANGER : BS_OFF), pr); break;
      case W_ARM_PERF:    button(w.r, (gPerfArmMs && now - gPerfArmMs < 30000) ? "ARMED" : "ARM RUN", en ? BS_GO : BS_OFF, pr); break;
      case W_RESET_RUNS:  button(w.r, armed ? conf : (en ? "RESET RUNS" : "PARKED ONLY"), armed ? BS_ARMED : (en ? BS_DANGER : BS_OFF), pr); break;
      case W_RESET_PEAKS: button(w.r, armed ? conf : "RESET PEAKS", armed ? BS_ARMED : BS_DANGER, pr); break;
      case W_DAQ_TEST:    button(w.r, en ? "RUN DAQ TEST" : disabledWhy(w.id), en ? BS_GO : BS_OFF, pr); break;
      case W_LOG:         button(w.r, !parked() ? "PARKED ONLY" : (V.sdLog ? "STOP LOG" : "START LOG"), !en ? BS_OFF : (V.sdLog ? BS_DANGER : BS_GO), pr); break;
      case W_SOURCE:      button(w.r, simEnabled ? "SIM DATA" : "LIVE DATA", simEnabled ? BS_NORMAL : BS_GO, pr); break;
      case W_PIT: { const PitStatus p = pitSyncStatus(); const bool on = p.state == PIT_ACTIVE, busy = p.state == PIT_ENTERING || p.state == PIT_EXITING;
        const char *l = armed ? "PUSH AGAIN TO START" : (busy ? "PLEASE WAIT" : (on ? "STOP PIT SYNC" : (parked() ? "START PIT SYNC" : "PARKED ONLY")));
        button(w.r, l, armed ? BS_ARMED : (!en ? BS_OFF : (on ? BS_DANGER : BS_GO)), pr); break; }
      case T_RUN_ALL: button(w.r, en ? "RUN ALL TESTS" : "PARKED ONLY", en ? BS_GO : BS_OFF, pr); break;
      case T_SD_RUN:  button(w.r, !en ? "PARKED ONLY" : (running(gTestSdReqMs, now) ? "RUNNING" : "RUN SD TEST"), en ? BS_GO : BS_OFF, pr); break;
      case T_DAQ_RUN: button(w.r, !en ? "PARKED ONLY" : (running(gTestDaqReqMs, now) ? "RUNNING" : "RUN LOOPBACK"), en ? BS_GO : BS_OFF, pr); break;
      case T_PIXEL:   button(w.r, en ? "PIXEL TEST" : "PARKED ONLY", en ? BS_NORMAL : BS_OFF, pr); break;
      case T_RGB0: case T_RGB1: case T_RGB2: case T_RGB3: case T_RGB4: case T_RGB5: {
        const int k = (int)w.id - (int)T_RGB0; const bool cur = gDst && gD.rgb_mode == k;
        button(w.r, rgbName(k), !en ? BS_OFF : (cur ? BS_GO : BS_NORMAL), pr); break; }
      default: break;    // health tiles draw themselves
    }
  }
}

static void drawFocus()
{
  if (isSetPage(uiPage) || !nav.ring) return;
  const int i = nav.focus[uiPage]; const PageGroup &g = GROUPS[uiPage];
  if (i < 0 || i >= g.n) return;
  const Rect r = g.w[i].r;
  for (int k = 0; k < 2; k++) aaRRectLine(r.x - 4 + k, r.y - 4 + k, r.w + 8 - 2 * k, r.h + 8 - 2 * k, 12, C_FOCUS);
}

static void drawHud(uint32_t now)
{
  if ((int32_t)(gHudUntil - now) <= 0) return;
  const int x = 70, y = 110, w = 340, h = 96;
  aaRRect(x, y, w, h, 14, C_PANEL2);
  aaRRectLine(x, y, w, h, 14, C_LINE);
  txt("BRIGHTNESS", x + 20, y + 16, F13, C_LABEL);
  const int bx = x + 20, bw = 200, by = y + 52;
  aaRRect(bx, by, bw, 18, 9, C_TRACK);
  const int fw = (int)((cfg.brt - BRT_MIN) / (float)(BRT_MAX - BRT_MIN) * (bw - 18)) + 18;
  aaRRect(bx, by, fw, 18, 9, C_WHITE);
  char b[8]; snprintf(b, sizeof b, "%u", cfg.brt);
  txt("%", x + w - 20, y + 54, F16, C_LABEL, AL_R);
  txt(b, x + w - 40, y + 38, F40, C_WHITE, AL_R);
}

static void drawToast(uint32_t now)
{
  if ((int32_t)(gToastUntil - now) <= 0) return;
  const int tw = txtW(gToast, F20) + 48, x = (SCR_W - tw) / 2, y = 132;
  aaRRect(x, y, tw, 56, 14, C_PANEL2);
  aaRRect(x, y + 14, 5, 28, 2, gToastCol);
  txtM(gToast, SCR_W / 2 + 2, y + 28, F20, C_WHITE, AL_C);
}

#if UI_NAV_MONITOR && UI_INPUT_DEBUG_BADGE
// Bench nav monitor (built-in 6x8 font = exact ASCII). Off by default (SETTINGS > INPUT MONITOR).
static void drawNavMonitor(uint32_t now)
{
  const int w = 206, h = 98, x = SCR_W - w - 2, y = uiPage == PG_MAIN ? 184 : 2;
  const uint16_t bg = RGB(4, 5, 7);
  const bool fresh = gCmdCount && msSince(now, gLastCmdMs) < 180;
  aaRRect(x, y, w, h, 4, bg);
  aaRRectLine(x, y, w, h, 4, fresh ? C_WHITE : C_LINE);
  fb.setFont(&fonts::Font0); fb.setTextSize(1); fb.setTextDatum(textdatum_t::top_left);
  char t[80]; int ly = y + 4; const int lx = x + 5;
  auto line = [&](const char *s, uint16_t col) { fb.setTextColor(col, bg); fb.drawString(s, lx, ly); ly += 10; };
  const uint32_t hbT = gNavHbMs, fault = gNavFault;
  if (!gNavHbCount) line("NAV ---  no heartbeat yet", C_AMBER);
  else if (navLinkAlive(now)) { snprintf(t, sizeof t, "NAV OK  up %lus", (unsigned long)gNavHbVal); line(t, C_GREEN); }
  else { snprintf(t, sizeof t, "NAV LOST  %lus ago", (unsigned long)((now - hbT) / 1000)); line(t, C_RED); }
  if (fault) {
    snprintf(t, sizeof t, "FAULT %s%s%s%s%s%s", (fault & 1) ? "U" : "", (fault & 2) ? "D" : "", (fault & 4) ? "L" : "",
             (fault & 8) ? "R" : "", (fault & 16) ? "P" : "", (fault & 0x40) ? " CLOCK" : " STUCK");
    line(t, C_RED);
  } else line("FAULT none", C_DIM);
  const uint32_t raw = gNavRaw, rawT = gNavRawMs;
  if (!rawT) line("RAW --  (STM32 NAV_BENCH_MODE 0)", C_DIM);
  else {
    snprintf(t, sizeof t, "RAW %c%c%c%c%c A%luB%lu C%3lu %s", (raw & 1) ? 'U' : '.', (raw & 2) ? 'D' : '.', (raw & 4) ? 'L' : '.',
             (raw & 8) ? 'R' : '.', (raw & 16) ? 'P' : '.', (unsigned long)((raw >> 5) & 1), (unsigned long)((raw >> 6) & 1),
             (unsigned long)((raw >> 8) & 0xFF), (uint32_t)(now - rawT) > 1500 ? "OLD" : "");
    line(t, (raw & 0x1F) ? C_CYAN : C_SILVER);
  }
  MonLine ml[MON_LINES]; uint32_t seq;
  portENTER_CRITICAL(&gMonMux); memcpy(ml, gMonLine, sizeof ml); seq = gMonSeq; portEXIT_CRITICAL(&gMonMux);
  static const char *const CK[] = {"NOCHK", "OK", "ERR", "REJ"};
  for (int i = 0; i < MON_LINES; i++) {
    if ((uint32_t)i >= seq) { line("", C_DIM); continue; }
    const MonLine &m = ml[(seq - 1 - i) % MON_LINES];
    snprintf(t, sizeof t, "%-24.24s %s", m.txt, CK[m.chk <= (uint8_t)CHK_REJ ? m.chk : (uint8_t)CHK_ERR]);
    line(t, m.chk == CHK_OK ? (i ? C_SILVER : C_WHITE) : (m.chk == CHK_NONE ? C_YELLOW : C_RED));
  }
  snprintf(t, sizeof t, "> %s", gNavAct); line(t, gLastChk == CHK_ERR || gLastChk == CHK_REJ ? C_RED : C_GREEN);
  snprintf(t, sizeof t, "%.8s F%d/%d %s B%u%%", PAGE_NAMES[uiPage], groupCount(uiPage) ? nav.focus[uiPage] + 1 : 0,
           groupCount(uiPage), nav.edit ? "EDIT" : "NAV", cfg.brt);
  line(t, nav.edit ? C_GREEN : C_WHITE);
  snprintf(t, sizeof t, "ok%lu bad%lu drop%lu tlm%lu/%lu", (unsigned long)gUiLines, (unsigned long)gUiBad,
           (unsigned long)gUiDrop, (unsigned long)gTlmLines, (unsigned long)gTlmBad);
  fb.setTextColor((gUiBad || gUiDrop) ? C_AMBER : C_DIM, bg); fb.drawString(t, lx, ly);
}
#endif
static void drawBadge(uint32_t now)
{
#if UI_NAV_MONITOR && UI_INPUT_DEBUG_BADGE
  if (cfg.badge) drawNavMonitor(now);
#else
  (void)now;
#endif
}
