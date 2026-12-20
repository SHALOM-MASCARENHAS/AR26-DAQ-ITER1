// ===================== pages, colours, widgets ========================================
// =====================================================================================
uint8_t uiPage = PG_MAIN;
const char *const PAGE_NAMES[PG_COUNT] = {"MAIN", "TRACK", "TIMER", "MAP", "PERF", "ENGINE", "GRAPHS", "BRAKES", "DYNAMICS", "GPS", "DAQ",
                                          "SYSTEM", "PIT SYNC", "SD CARD", "EVENTS", "SETTINGS", "SET SHIFT", "SET ALERTS",
                                          "T HEALTH", "T NAV", "T INPUTS", "T PULSES", "T POWER", "T SD",
                                          "T LEDS", "T LINKS", "T DISPLAY"};   // Serial / bench monitor only (never drawn)

// ---- v7 grid: modes (colour) x screens. LEFT/RIGHT = mode, UP/DOWN = screen. ----
static const uint8_t MP_RACE[]  = {PG_MAIN, PG_TRACK, PG_TIMER, PG_MAP, PG_PERF};
static const uint8_t MP_DATA[]  = {PG_ENGINE, PG_GRAPH, PG_BRAKE, PG_DYN, PG_GPS, PG_DAQ, PG_SYSTEM};
static const uint8_t MP_PIT[]   = {PG_PIT, PG_SD, PG_EVENTS};
static const uint8_t MP_TEST[]  = {PG_T_HEALTH, PG_T_NAV, PG_T_INPUT, PG_T_PULSE, PG_T_POWER, PG_T_SD, PG_T_LED, PG_T_LINK, PG_T_DISP};
static const uint8_t MP_SETUP[] = {PG_SETTINGS, PG_SET_SHIFT, PG_SET_ALERT};
#define MDEF(c, a) {c, a, (uint8_t)(sizeof(a) / sizeof(a[0]))}
static const ModeDef MODES[MD_COUNT] = {MDEF(K_RED, MP_RACE), MDEF(K_CYAN, MP_DATA), MDEF(K_AMBER, MP_PIT),
                                        MDEF(K_GREEN, MP_TEST), MDEF(K_PURPLE, MP_SETUP)};
#undef MDEF
static uint8_t gPageMode[PG_COUNT], gPageScr[PG_COUNT];   // page -> (mode, screen); built in uiInit()
static uint8_t gModeScr[MD_COUNT];                       // last screen visited in each mode (remembered)
#define PCOL (MODES[gPageMode[uiPage]].col)
static bool isTestPage(uint8_t pg) { return pg >= PG_T_HEALTH && pg <= PG_T_DISP; }
static bool isSetPage(uint8_t pg) { return pg >= PG_SETTINGS && pg <= PG_SET_ALERT; }
static bool isHomePage(uint8_t pg) { return pg == PG_MAIN || pg == PG_TRACK; }
static uint8_t homePage() { return cfg.home ? PG_TRACK : PG_MAIN; }

// v7 grid (8 px): content X0..X1 x Y0..Y1; half columns; button row at the bottom
static constexpr int HW = (CW_FULL - GAP) / 2, XR = X0 + HW + GAP;                       // half width 225, right column x
static constexpr int BTN_Y = 262, BTN_H = 50;
static constexpr int TW3 = (CW_FULL - 2 * GAP) / 3;                                     // third width 147
#define B3(i) Rect{(int16_t)(X0 + (i) * (TW3 + GAP)), BTN_Y, TW3, BTN_H}
static constexpr Rect R_HALF_L {X0, BTN_Y, HW, BTN_H};
static constexpr Rect R_HALF_R {XR, BTN_Y, HW, BTN_H};
static constexpr Rect R_MAP_CLR {328, BTN_Y, X1 - 328, BTN_H};
static constexpr Rect R_PIT     {X0, 254, CW_FULL, 58};
// TEST mode
static constexpr int HT_W = (CW_FULL - 3 * GAP) / 4, HT_H = 66, HT_DY = HT_H + GAP;     // 4 x 3 health tiles
#define HT_R(i) Rect{(int16_t)(X0 + ((i) % 4) * (HT_W + GAP)), (int16_t)(Y0 + ((i) / 4) * HT_DY), HT_W, HT_H}
static constexpr Rect R_T_RUNALL {XR, 236, HW, 76};
#define LB_R(i) Rect{(int16_t)(X0 + ((i) % 3) * (TW3 + GAP)), (int16_t)(184 + ((i) / 3) * 66), TW3, 58}   // LED mode buttons

static const Widget WG_TIMER[] = {{W_SET_SF, WK_BUTTON, B3(0), true}, {W_SET_SECTOR, WK_BUTTON, B3(1), true}, {W_RESET_BEST, WK_BUTTON, B3(2), true}};
static const Widget WG_MAP[]   = {{W_CLEAR_TRACK, WK_BUTTON, R_MAP_CLR, true}};
static const Widget WG_PERF[]  = {{W_ARM_PERF, WK_BUTTON, R_HALF_L, false}, {W_RESET_RUNS, WK_BUTTON, R_HALF_R, true}};
static const Widget WG_DYN[]   = {{W_RESET_PEAKS, WK_BUTTON, R_HALF_R, true}};
static const Widget WG_DAQ[]   = {{W_DAQ_TEST, WK_BUTTON, R_HALF_R, false}};
static const Widget WG_SYS[]   = {{W_LOG, WK_TOGGLE, R_HALF_L, false}, {W_SOURCE, WK_TOGGLE, R_HALF_R, false}};
static const Widget WG_PIT[]   = {{W_PIT, WK_BUTTON, R_PIT, true}};
static const Widget WG_T_HEALTH[] = {
  {T_GO0, WK_BUTTON, HT_R(0), false}, {T_GO1, WK_BUTTON, HT_R(1), false}, {T_GO2, WK_BUTTON, HT_R(2), false},
  {T_GO3, WK_BUTTON, HT_R(3), false}, {T_GO4, WK_BUTTON, HT_R(4), false}, {T_GO5, WK_BUTTON, HT_R(5), false},
  {T_GO6, WK_BUTTON, HT_R(6), false}, {T_GO7, WK_BUTTON, HT_R(7), false}, {T_GO8, WK_BUTTON, HT_R(8), false},
  {T_GO9, WK_BUTTON, HT_R(9), false}, {T_GO10, WK_BUTTON, HT_R(10), false}, {T_GO11, WK_BUTTON, HT_R(11), false},
  {T_RUN_ALL, WK_BUTTON, R_T_RUNALL, false}};
static const Widget WG_T_SD[]   = {{T_SD_RUN, WK_BUTTON, R_HALF_R, false}};
static const Widget WG_T_LED[]  = {{T_RGB0, WK_BUTTON, LB_R(0), false}, {T_RGB1, WK_BUTTON, LB_R(1), false}, {T_RGB2, WK_BUTTON, LB_R(2), false},
                                   {T_RGB3, WK_BUTTON, LB_R(3), false}, {T_RGB4, WK_BUTTON, LB_R(4), false}, {T_RGB5, WK_BUTTON, LB_R(5), false}};
static const Widget WG_T_LINK[] = {{T_DAQ_RUN, WK_BUTTON, R_HALF_R, false}};
static const Widget WG_T_DISP[] = {{T_PIXEL, WK_BUTTON, R_HALF_L, false}};
// v8.2/8.3 GRAPHS: 5 slot chips (knob-edited like a slider: PUSH = edit, knob = parameter), the plot (PUSH = freeze,
// knob = cursor), MODE, WINDOW, AI. Geometry: p7b_gcore.inc. Index order is used by p10c (press feedback 5..8).
static const Widget WG_GRAPH[] = {{G_SLOT0, WK_SLIDER, GCHIP_R(0), false}, {G_SLOT1, WK_SLIDER, GCHIP_R(1), false}, {G_SLOT2, WK_SLIDER, GCHIP_R(2), false},
                                  {G_SLOT3, WK_SLIDER, GCHIP_R(3), false}, {G_SLOT4, WK_SLIDER, GCHIP_R(4), false},
                                  {G_FREEZE, WK_SLIDER, R_GFRZ, false}, {G_MODE, WK_TOGGLE, R_GMODE, false},
                                  {G_WIN, WK_TOGGLE, R_GWIN, false}, {G_PRED, WK_TOGGLE, R_GPRED, false}};
static_assert(sizeof(WG_GRAPH) / sizeof(WG_GRAPH[0]) == 9, "p10c press feedback indices 5..8");
#define GRP(a) {a, (uint8_t)(sizeof(a) / sizeof(a[0]))}
static const PageGroup GROUPS[PG_COUNT] = {
  {nullptr, 0}, {nullptr, 0}, GRP(WG_TIMER), GRP(WG_MAP), GRP(WG_PERF),
  {nullptr, 0}, GRP(WG_GRAPH), {nullptr, 0}, GRP(WG_DYN), {nullptr, 0}, GRP(WG_DAQ), GRP(WG_SYS),
  GRP(WG_PIT), {nullptr, 0}, {nullptr, 0}, {nullptr, 0}, {nullptr, 0}, {nullptr, 0},
  GRP(WG_T_HEALTH), {nullptr, 0}, {nullptr, 0}, {nullptr, 0}, {nullptr, 0}, GRP(WG_T_SD), GRP(WG_T_LED),
  GRP(WG_T_LINK), GRP(WG_T_DISP)};
static_assert(sizeof(GROUPS) / sizeof(GROUPS[0]) == PG_COUNT, "one group per page");
#undef GRP

// SETUP: three fixed screens (DISPLAY, SHIFT LIGHT, ALERTS), every item visible, NO scrolling.
// v7.1: the scrolling list repainted ~90 % of the glass per drag step (18-bit SPI = 92 ms per full
// frame) -> it could never feel smooth. Fixed screens change in one frame, like every other mode.
static constexpr int SR_H = 70, SR_DY = SR_H + GAP;                                    // 4 rows: y 8, 86, 164, 242
#define SROW(r) ((int16_t)(Y0 + (r) * SR_DY))
#define S_FULL(r)  Rect{X0, SROW(r), CW_FULL, SR_H}
#define S_HL(r)    Rect{X0, SROW(r), HW, SR_H}
#define S_HR(r)    Rect{XR, SROW(r), (int16_t)(X1 - XR), SR_H}
#define S_T(r, i)  Rect{(int16_t)(X0 + (i) * (TW3 + GAP)), SROW(r), (int16_t)((i) == 2 ? X1 - (X0 + 2 * (TW3 + GAP)) : TW3), SR_H}
static const SetItem SET_ITEMS[] = {
  // DISPLAY + SYSTEM
  {S_BRIGHT,   WK_SLIDER, "BRIGHTNESS",       0, S_FULL(0), false},
  {S_THEME,    WK_TOGGLE, "THEME",            0, S_HL(1),   false},   // v8: PUSH cycles the 10 themes
  {S_DIAL,     WK_TOGGLE, "ARC DIAL",         0, S_HR(1),   false},   // v8: RING / SWEEP / OFFSET (ARC theme)
  {S_HOME,     WK_TOGGLE, "HOME",             0, S_T(2, 0), false},
  {S_FAST,     WK_TOGGLE, "FAST PIT LINK",    0, S_T(2, 1), false},
  {S_SOURCE,   WK_TOGGLE, "DATA SOURCE",      0, S_T(2, 2), false},
#if UI_INPUT_DEBUG_BADGE
  {S_BADGE,    WK_TOGGLE, "INPUT MONITOR",    0, S_T(3, 0), false},
  {S_DEFAULTS, WK_BUTTON, "DEFAULTS",         0, S_T(3, 1), true},
  {S_EXIT,     WK_BUTTON, "EXIT",             0, S_T(3, 2), false},
#else
  {S_DEFAULTS, WK_BUTTON, "RESTORE DEFAULTS", 0, S_HL(3),   true},
  {S_EXIT,     WK_BUTTON, "EXIT",             0, S_HR(3),   false},
#endif
  // SHIFT LIGHT (the preview card at row 3 left is drawn by the page, not focusable)
  {S_LEDSTYLE, WK_TOGGLE, "SHIFT STYLE",      1, S_FULL(0), false},
  {S_SHIFT,    WK_SLIDER, "SHIFT POINT",      1, S_FULL(1), false},
  {S_LEDSTART, WK_SLIDER, "LEDS START",       1, S_FULL(2), false},
  {S_LEDTEST,  WK_BUTTON, "TEST",             1, S_T(3, 2), false},
  // ALERTS
  {S_CLT,      WK_SLIDER, "COOLANT ALERT",    2, S_FULL(0), false},
  {S_VBAT,     WK_SLIDER, "BATTERY ALERT",    2, S_FULL(1), false},
  {S_BT,       WK_SLIDER, "BRAKE TEMP ALERT", 2, S_FULL(2), false},
  {S_ALERTS,   WK_TOGGLE, "ALERTS ON MAIN",   2, S_FULL(3), false},
};
static constexpr int SET_N = (int)(sizeof(SET_ITEMS) / sizeof(SET_ITEMS[0]));
static constexpr Rect R_SHIFT_PREVIEW = {X0, SROW(3), (int16_t)(2 * TW3 + GAP), SR_H};
static int setScreen(uint8_t pg) { return isSetPage(pg) ? pg - PG_SETTINGS : -1; }
static const SetItem *setItem(uint8_t pg, int i)          // i-th item of a SETUP screen
{
  const int sc = setScreen(pg); if (sc < 0) return nullptr;
  for (int k = 0; k < SET_N; k++) if (SET_ITEMS[k].pg == sc && i-- == 0) return &SET_ITEMS[k];
  return nullptr;
}
static int setCount(uint8_t pg) { const int sc = setScreen(pg); int n = 0; for (int k = 0; k < SET_N; k++) n += SET_ITEMS[k].pg == sc; return n; }
static int setTrackX0(const Rect &r) { return r.x + 22; }
static int setTrackW(const Rect &r) { return r.w - 44; }

static int groupCount(uint8_t pg) { return isSetPage(pg) ? setCount(pg) : GROUPS[pg].n; }
static bool focusInfo(uint8_t pg, int i, FocusInfo &fi)
{
  if (i < 0 || i >= groupCount(pg)) return false;
  if (isSetPage(pg)) { const SetItem *it = setItem(pg, i); fi.id = it->id; fi.kind = it->kind; fi.confirm = it->confirm; }
  else { const Widget &w = GROUPS[pg].w[i]; fi.id = w.id; fi.kind = w.kind; fi.confirm = w.confirm; }
  return true;
}

static NavState nav;
static constexpr uint32_t EDIT_TIMEOUT_MS = 10000, CONFIRM_MS = 3000;   // v5: focus ring never hides

// ---- toast (centred pill, short) ----
static char gToast[40] = ""; static uint32_t gToastUntil = 0; static uint16_t gToastCol = C_WHITE;
static void toast(const char *m, uint16_t col = C_WHITE, uint32_t ms = 1300)
{ strncpy(gToast, m, sizeof gToast - 1); gToast[sizeof gToast - 1] = 0; gToastCol = col; gToastUntil = millis() + ms; }

// v7.1: NO page transition. A page change is drawn and pushed in the very next frame (~0.1 s
// glass-to-glass, bound by the 18-bit SPI panel). The old 180 ms column wipe only added delay.

// ---- misc UI state ----
static uint32_t gLedTestUntil = 0, gLedTestStart = 0;   // LED TEST: rpm sweep on the strip AND the screen
static constexpr uint32_t LED_TEST_MS = 2400;
static float smRpm = 0, smSpd = 0, rpmPeak = 0; static uint32_t rpmPeakAt = 0;
static float smTpsF = 0, smBrkF = 0;                   // bar fill fractions 0..1, slew-limited (anti-tear)
static int gRpmShown = 0; static uint32_t gRpmShownMs = 0;   // steady RPM digits (10 Hz, rounded to 50)
static char gLastCmd[20] = "--"; static uint8_t gLastChk = CHK_NONE; static uint32_t gLastCmdMs = 0, gCmdCount = 0;
static int8_t gPressIdx = -1;                          // widget/row under the finger (press feedback)
static bool gGestureUsed = false;                        // this touch already did something (no TAP / swipe action)
// v8.3.1 GRAPHS: press and HOLD a slot chip = clear it (OFF). Fires while the finger is still down, once the hold time
// has passed without the finger leaving the chip; the TAP on release is then ignored (no "next parameter" as well).
static constexpr uint32_t GSLOT_HOLD_MS = 600;
static uint32_t gSlotHoldMs = 0;                         // press time on a slot chip, 0 = no hold running

// ---- critical alerts (MAIN only) ----
enum : uint8_t { AL_NONE, AL_FAULT, AL_ENGINE, AL_BRAKES, AL_BATT, AL_SDERR };
static uint8_t gAlert = AL_NONE, gAlertShown = AL_NONE; static uint32_t gAlertUntil = 0, gAlertNext = 0;
static bool gAlertAcked = false;
static constexpr uint32_t ALERT_SHOW_MS = 4000, ALERT_REPEAT_MS = 30000;
static char gAlertTxt[32] = "";

static void disarm() { nav.armedId = -1; }

// ---- v6 TEST mode state (written in the logic task, read by the render task; both under gUiMtx) ----
static uint32_t gTestSdReqMs = 0, gTestDaqReqMs = 0;   // when the request went out (RUNNING overlay for 2.5 s)
static int8_t   gTestRgbReq = -1;                      // last RGB mode requested from here (-1 none)
static bool     gKeyCap = false;                       // NAV test: keys are captured, not acted on
static uint32_t gKeyCapMs = 0;                         // last key while capturing (auto-exit after KEYCAP_MS)
static constexpr uint32_t KEYCAP_MS = 20000, TEST_RUNNING_MS = 2500;
static uint8_t  gRunAllStep = 0; static uint32_t gRunAllNextMs = 0;   // RUN ALL: SD, DAQ, RGB chase, 400 ms apart
static constexpr uint32_t RUN_ALL_GAP_MS = 400;
static uint8_t  gKeySeen = 0;                          // bit per key seen since boot: UP DOWN LEFT RIGHT PUSH LPUSH
static uint32_t gKeyCnt[6] = {0}, gKeyFlashMs[6] = {0};
static int32_t  gEncUiSum = 0; static uint32_t gEncUiMs = 0; static int8_t gEncUiLast = 0;
static uint32_t gPixUntil = 0, gPixStart = 0;          // full-screen pixel test
static int16_t  gTchX = -1, gTchY = -1; static uint32_t gTchCnt = 0, gTchMs = 0;   // touch test

static bool testSend(const char *body)                 // $TEST,... (checksum added by uartSendLine)
{
  const bool ok = uartSendLine(body);
  if (!ok) toast("LINK BUSY - RETRY", C_AMBER);
  return ok;
}

static void keyRecord(const UiCmd &c, uint32_t now)
{
  int k = -1;
  switch (c.key) {
    case UK_UP: k = 0; break; case UK_DOWN: k = 1; break; case UK_LEFT: k = 2; break;
    case UK_RIGHT: k = 3; break; case UK_PUSH: k = 4; break; case UK_LPUSH: k = 5; break;
    case UK_ENC: gEncUiSum += c.val; gEncUiMs = now; gEncUiLast = c.val; return;
    default: return;
  }
  gKeySeen |= (uint8_t)(1u << k); gKeyCnt[k]++; gKeyFlashMs[k] = now;
}

static void uiGoPage(int p, int8_t dir);


static bool gV7Cmd() { return gV7Live; }          // v7 commands need the v7 STM32 (VEH_FAST seen)
static bool widgetEnabled(WId id)
{
  switch (id) {
    case W_SET_SF: case W_SET_SECTOR: return gV7Cmd() && V.fix;      // gate needs a GPS position
    case W_RESET_BEST: case W_CLEAR_TRACK: case W_ARM_PERF: return gV7Cmd() || simEnabled;
    case W_RESET_RUNS: return parked();
    case W_DAQ_TEST:   return gV7Cmd() && parked();
    case W_LOG:        return parked() && V.sdOk;
    case W_PIT: { PitStatus p = pitSyncStatus();
      bool busy = p.state == PIT_ENTERING || p.state == PIT_EXITING;
      return p.state == PIT_ACTIVE || (!busy && parked()); }
    case T_RUN_ALL: case T_SD_RUN: case T_DAQ_RUN: case T_PIXEL:
    case T_RGB0: case T_RGB1: case T_RGB2: case T_RGB3: case T_RGB4: case T_RGB5: return parked();
    default: return true;
  }
}
static const char *disabledWhy(WId id)
{
  switch (id) {
    case W_SET_SF: case W_SET_SECTOR: return !gV7Cmd() ? "NEEDS STM32 V7" : "NO GPS FIX";
    case W_RESET_BEST: case W_CLEAR_TRACK: case W_ARM_PERF: return "NEEDS STM32 V7";
    case W_DAQ_TEST: return !gV7Cmd() ? "NEEDS STM32 V7" : "PARKED ONLY";
    case W_LOG: return parked() ? "NO SD CARD" : "PARKED ONLY";
    default: return "PARKED ONLY";
  }
}

static void focusMove(int dir)
{
  int n = groupCount(uiPage); if (!n) return;
  int i = nav.focus[uiPage]; if (i < 0) i = 0; else i = (i + dir + n) % n;
  nav.focus[uiPage] = (int8_t)i; nav.ring = true; disarm();
}


static void restoreDefaults()
{
  Cfg d = CFG_DEFAULT; d.badge = cfg.badge;            // keep the bench badge state
  d.theme = cfg.theme; d.dial = cfg.dial;              // v8: the look is a preference, not a tuning value
  memcpy(d.gp, cfg.gp, sizeof d.gp); d.gwin = cfg.gwin; d.gmode = cfg.gmode; d.gpred = cfg.gpred;   // v8.2/8.3: graph picks too
  uint8_t b = d.brt; cfg = d; cfg.brt = 0;             // force a PWM write through the event path
  brightnessSet(b, false); prefsTouch();
}

// Shift-light config -> STM32 (it drives the LED strip). The ESP is the master copy (NVS): sent on every
// change (rate-limited to 10/s while a slider is dragged) and re-sent every 2 s, so an STM32 reset or a
// late link start always converges. v6 STM32 firmware has no such command: nothing is sent to it.
static uint32_t gShiftSentMs = 0;
static void shiftCfgSend(bool changed, bool demo = false)
{
  if (changed) gShiftDirty = true;
  if (!gV7Live) return;
  const uint32_t t = millis();
  if (!demo && (uint32_t)(t - gShiftSentMs) < (gShiftDirty ? 100u : 2000u)) return;
  const int32_t a32 = (int32_t)((uint32_t)cfg.ledStart | ((uint32_t)cfg.shift << 16));
  if (espCmd(ECMD_SHIFT_CFG, (uint8_t)(cfg.ledStyle | (demo ? 0x80 : 0)), a32)) { gShiftSentMs = t; gShiftDirty = false; }
}

static uint32_t gPerfArmMs = 0;                      // ARM pressed (PERF shows ARMED until a run arrives)
static void cmdToast(bool ok, const char *msg) { toast(ok ? msg : "LINK BUSY - RETRY", ok ? C_GREEN : C_AMBER); }
static void widgetExecute(WId id)
{
  switch (id) {
    case W_SET_SF:      cmdToast(espCmd(ECMD_SET_SF_HERE), "START/FINISH SET"); break;
    case W_SET_SECTOR:  cmdToast(espCmd(ECMD_SET_SECTOR_HERE), "SECTOR GATE SET"); break;
    case W_RESET_BEST:  if (simEnabled) { lastLapTime = bestLapTime = 0; memset(locBestSec, 0, sizeof locBestSec); locBestValid = false; toast("BEST CLEARED", C_GREEN); }
                        else cmdToast(espCmd(ECMD_RESET_BEST), "BEST LAP CLEARED"); break;
    case W_CLEAR_TRACK: trackClear(); if (!simEnabled) cmdToast(espCmd(ECMD_CLEAR_TRACK), "TRACK CLEARED"); else toast("TRACK CLEARED", C_GREEN); break;
    case W_ARM_PERF:    if (simEnabled || espCmd(ECMD_ARM_PERF)) { gPerfArmMs = millis(); toast("ARMED - LAUNCH WHEN READY", C_GREEN); } else toast("LINK BUSY - RETRY", C_AMBER); break;
    case W_RESET_RUNS:  resetRuns(); if (gV7Cmd()) espCmd(ECMD_RESET_RUNS); toast("RUNS RESET", C_GREEN); break;
    case W_RESET_PEAKS: peakF = 0; peakG = 0; rpmPeak = 0; toast("PEAKS CLEARED", C_GREEN); break;
    case W_DAQ_TEST:    cmdToast(espCmd(ECMD_DAQ_TEST, 0), "DAQ TEST SENT"); break;
    case W_LOG:         logToggle(); break;
    case W_SOURCE: case S_SOURCE: setSource(!simEnabled); toast(simEnabled ? "SIM DATA" : "LIVE DATA", C_AMBER); break;
    case W_PIT: { PitStatus p = pitSyncStatus();
      if (p.state == PIT_ACTIVE) pitSyncRequestExit();
      else if ((p.state == PIT_IDLE || p.state == PIT_ERROR) && parked()) pitSyncRequestEnter();
      break; }
    case S_FAST:     cfg.fastSync = !cfg.fastSync; prefsTouch(); break;
    case S_ALERTS:   cfg.alerts = !cfg.alerts; prefsTouch(); break;
    case S_BADGE:    cfg.badge = !cfg.badge; prefsTouch(); break;
    case S_LEDTEST:  gLedTestStart = millis(); gLedTestUntil = gLedTestStart + LED_TEST_MS; shiftCfgSend(true, true); break;
    case S_DEFAULTS: restoreDefaults(); toast("DEFAULTS RESTORED", C_GREEN); break;
    case S_EXIT:     uiSetPage(homePage()); break;
    case S_HOME:     cfg.home = !cfg.home; prefsTouch(); break;
    case S_THEME:    cfg.theme = (uint8_t)((cfg.theme + 1) % TH_COUNT); themeApply(); prefsTouch(); break;
    case S_DIAL:     cfg.dial = (uint8_t)((cfg.dial + 1) % DIAL_COUNT); themeApply(); prefsTouch(); break;
    case G_SLOT0: case G_SLOT1: case G_SLOT2: case G_SLOT3: case G_SLOT4: graphSlotStep(id - G_SLOT0, 1); break;   // tap = next
    case G_WIN:      cfg.gwin = (uint8_t)((cfg.gwin + 1) % 4); prefsTouch(); break;
    case G_MODE:     cfg.gmode = (uint8_t)(cfg.gmode ? 0 : 1); prefsTouch(); break;
    case G_PRED:     cfg.gpred = (uint8_t)(cfg.gpred ? 0 : 1); prefsTouch(); break;
    case G_FREEZE:   graphFreeze(!gGrFrz.on); nav.edit = gGrFrz.on; break;   // tap: freeze + knob scrubs / live
    case S_LEDSTYLE: cfg.ledStyle = (uint8_t)((cfg.ledStyle + 1) % SLS_COUNT); prefsTouch(); shiftCfgSend(true); break;
    case T_RUN_ALL:            // spaced out by uiService(): the STM32 command mailbox holds ONE line
      gRunAllStep = 1; gRunAllNextMs = millis(); toast("TESTS STARTED", C_GREEN); break;
    case T_SD_RUN:  if (testSend("TEST,SD"))  { gTestSdReqMs = millis();  toast("SD TEST RUNNING", C_GREEN); } break;
    case T_DAQ_RUN: if (testSend("TEST,DAQ")) { gTestDaqReqMs = millis(); toast("DAQ LOOPBACK SENT", C_GREEN); } break;
    case T_RGB0: case T_RGB1: case T_RGB2: case T_RGB3: case T_RGB4: case T_RGB5: {
      const int k = (int)id - (int)T_RGB0; char cmd[16]; snprintf(cmd, sizeof cmd, "TEST,RGB,%d", k);
      if (testSend(cmd)) gTestRgbReq = (int8_t)k;
      break; }
    case T_PIXEL: gPixStart = millis(); gPixUntil = gPixStart + 5 * 700; break;   // R G B W K, any key/tap stops
    case T_GO0: case T_GO1: case T_GO2: case T_GO3: case T_GO4: case T_GO5:
    case T_GO6: case T_GO7: case T_GO8: case T_GO9: case T_GO10: case T_GO11: {
      static const uint8_t TO[12] = {PG_T_LINK, PG_T_NAV, PG_T_NAV, PG_T_SD, PG_T_LINK, PG_T_POWER,
                                     PG_T_INPUT, PG_T_INPUT, PG_T_PULSE, PG_T_LED, PG_T_LINK, PG_T_DISP};
      uiGoPage(TO[(int)id - (int)T_GO0], 1); break; }
    default: break;
  }
}

// PUSH (or tap) on a button/toggle. Destructive ones need a second PUSH within CONFIRM_MS.
static void widgetActivate(const FocusInfo &w)
{
  if (!widgetEnabled(w.id)) { toast(disabledWhy(w.id), C_AMBER); disarm(); return; }
  bool needConfirm = w.confirm && !(w.id == W_PIT && pitSyncStatus().state == PIT_ACTIVE);   // exiting pit is safe
  if (needConfirm) {
    uint32_t now = millis();
    if (nav.armedId != (int8_t)w.id || (int32_t)(now - nav.armedUntil) >= 0) {
      nav.armedId = (int8_t)w.id; nav.armedUntil = now + CONFIRM_MS;
      toast("PUSH AGAIN TO CONFIRM", C_AMBER, CONFIRM_MS);
      return;
    }
  }
  disarm(); gToastUntil = 0;
  widgetExecute(w.id);
}

// page -> page with a transition direction; the only place uiPage changes
static void uiGoPage(int p, int8_t dir)
{
  const uint8_t n = (uint8_t)((p % PG_COUNT + PG_COUNT) % PG_COUNT);
  nav.edit = false; disarm(); gPressIdx = -1; gKeyCap = false;
  if (n == uiPage) return;
  (void)dir;
  const bool grWas = graphPageOpen();
  if (uiPage == PG_GRAPH) graphFreeze(false);   // v8.3: freeze belongs to the GRAPHS page (ENGINE keeps recording)
  uiPage = n;
  if (!grWas && graphPageOpen()) graphReset();   // v8.2: traces start when the page opens (nothing recorded before)
  gModeScr[gPageMode[n]] = gPageScr[n];
  if (groupCount(n) && nav.focus[n] < 0) nav.focus[n] = 0;
  nav.ring = true;                          // always visible, so every press acts on what you see
}
void uiSetPage(int p) { uiGoPage(p, 1); }
static void uiGoMode(int dir)               // LEFT / RIGHT / horizontal swipe
{
  const int m = (gPageMode[uiPage] + dir + MD_COUNT) % MD_COUNT;
  uiGoPage(MODES[m].pg[gModeScr[m]], (int8_t)(dir > 0 ? 1 : -1));
}
static bool uiGoScreen(int dir)             // UP / DOWN / vertical swipe; false = mode has one screen
{
  const ModeDef &md = MODES[gPageMode[uiPage]];
  if (md.n < 2) return false;
  const int s = (gPageScr[uiPage] + dir + md.n) % md.n;
  uiGoPage(md.pg[s], (int8_t)(dir > 0 ? 1 : -1));
  return true;
}

static const char *keyName(uint8_t k)
{
  static const char *const nm[] = {"UP", "DOWN", "LEFT", "RIGHT", "PUSH", "LPUSH", "ENC", "HB", "RAW", "FAULT", "BAD"};
  return k <= UK_BAD ? nm[k] : "?";
}

static void alertAck() { if (gAlert != AL_NONE) { gAlertAcked = true; gAlertUntil = 0; gAlertShown = gAlert; } }

// ---- the single entry point for hardware navigation (logic task, gUiMtx held) ----
// Every accepted key acts immediately and exactly once. What it did is written to gNavAct
// (shown on the nav monitor and on Serial) so a "dead" key can be told from "nothing to do here".
//   LEFT/RIGHT  mode (RACE, DATA, PIT, TEST, SETUP)        UP/DOWN  screen inside the mode
//   ENC         focus ring (or value while editing; brightness where nothing is focusable)
//   PUSH        activate / edit toggle / ack alert         LPUSH    home (RACE MAIN) <-> SETUP
static char gNavAct[28] = "--";
static void act(const char *s) { strncpy(gNavAct, s, sizeof gNavAct - 1); gNavAct[sizeof gNavAct - 1] = 0; }

void uiCommand(const UiCmd &c, uint32_t now)
{
  static const char *const CHK_TXT[] = {"NOCHK", "OK", "ERR", "REJ"};
  const char *ck = CHK_TXT[c.chk <= (uint8_t)CHK_REJ ? c.chk : (uint8_t)CHK_ERR];
  if (c.key == UK_ENC) snprintf(gLastCmd, sizeof gLastCmd, "ENC %+d %s", c.val, ck);
  else snprintf(gLastCmd, sizeof gLastCmd, "%s %s", keyName(c.key), ck);
  gLastCmdMs = now; gCmdCount++; gLastChk = c.chk;
  if (c.chk == CHK_ERR || c.chk == CHK_REJ || c.key == UK_BAD) { act("IGNORED (bad line)"); return; }
  nav.lastNavMs = now; gLastInputMs = now;
  keyRecord(c, now);

  if (gPixUntil && (int32_t)(gPixUntil - now) > 0) { gPixUntil = 0; act("PIXEL TEST STOP"); return; }   // any key ends it
  if (gKeyCap) {                                                     // NAV test: capture everything but LPUSH
    if (c.key == UK_LPUSH) { gKeyCap = false; act("KEY TEST END"); }
    else { gKeyCapMs = now; act("KEY TEST: CAPTURED"); }
    return;
  }
  FocusInfo fi; const bool hasF = focusInfo(uiPage, nav.focus[uiPage], fi);
  const int nW = groupCount(uiPage);
  char b[28];

  switch (c.key) {
    case UK_LEFT: case UK_RIGHT:
      if (nav.edit) { nav.edit = false; act("EDIT OFF"); break; }
      uiGoMode(c.key == UK_RIGHT ? 1 : -1);
      snprintf(b, sizeof b, "MODE %u SCR %u", gPageMode[uiPage], gPageScr[uiPage] + 1); act(b);
      break;

    case UK_UP: case UK_DOWN:
      if (nav.edit && hasF && fi.kind == WK_SLIDER) {                 // edit: UP = +1 step, DOWN = -1 step
        sliderStep(fi.id, c.key == UK_UP ? 1 : -1);
        snprintf(b, sizeof b, "VALUE %d", sliderGet(fi.id)); act(b); break;
      }
      if (uiGoScreen(c.key == UK_DOWN ? 1 : -1)) { snprintf(b, sizeof b, "SCREEN %s", PAGE_NAMES[uiPage]); act(b); break; }
      if (!nW) { act("NO ITEMS ON PAGE"); break; }                    // single-screen mode (SETUP): move focus
      focusMove(c.key == UK_DOWN ? 1 : -1);
      snprintf(b, sizeof b, "FOCUS %d/%d", nav.focus[uiPage] + 1, nW); act(b);
      break;

    case UK_PUSH:
      if (isHomePage(uiPage)) { alertAck(); act(gAlert != AL_NONE ? "ALERT ACK" : "HOME: NOTHING"); break; }
      if (uiPage == PG_T_NAV) { gKeyCap = true; gKeyCapMs = now; act("KEY TEST START"); break; }
      if (!hasF) { act("NO ITEMS ON PAGE"); break; }
      if (fi.id == G_FREEZE) { graphFreeze(!gGrFrz.on); nav.edit = gGrFrz.on; disarm(); act(gGrFrz.on ? "FROZEN: KNOB = CURSOR" : "LIVE"); break; }
      if (fi.kind == WK_SLIDER) { nav.edit = !nav.edit; disarm(); act(nav.edit ? "EDIT ON" : "EDIT OFF"); }
      else if (!widgetEnabled(fi.id)) { widgetActivate(fi); act("BLOCKED (NOT NOW)"); }   // shows the reason toast
      else {
        const bool wasArmed = nav.armedId == (int8_t)fi.id;
        widgetActivate(fi);
        act(nav.armedId == (int8_t)fi.id && !wasArmed ? "ARMED: PUSH AGAIN" : "ACTIVATED");
      }
      break;

    case UK_LPUSH:
      uiGoPage(isHomePage(uiPage) ? (int)PG_SETTINGS : (int)homePage(), isHomePage(uiPage) ? 1 : -1);   // also ends edit mode
      snprintf(b, sizeof b, "PAGE %s", PAGE_NAMES[uiPage]); act(b);
      break;

    case UK_ENC:
      if (nav.edit && hasF) { sliderStep(fi.id, c.val); snprintf(b, sizeof b, "VALUE %d", sliderGet(fi.id)); act(b); }
      else if (nW) {                                                     // knob walks the focus ring
        const int steps = c.val > 0 ? c.val : -c.val;
        for (int i = 0; i < steps; i++) focusMove(c.val > 0 ? 1 : -1);
        snprintf(b, sizeof b, "FOCUS %d/%d", nav.focus[uiPage] + 1, nW); act(b);
      } else if (isTestPage(uiPage)) act("ENC (TEST PAGE)");             // test pages show the count instead
      else {                                                             // drive pages: brightness + HUD
        brightnessSet((int)cfg.brt + c.val * BRT_STEP, true);
        snprintf(b, sizeof b, "BRIGHTNESS %u%%", cfg.brt); act(b);
      }
      break;                                                             // (encoder NEVER activates a widget)
    default: act("IGNORED"); break;
  }
#if UI_INPUT_DEBUG_BADGE
  if (Serial.availableForWrite() >= 64)      // USB-CDC with no host attached would otherwise block
    Serial.printf("[UI] %s -> %s (page %s, focus %d, edit %d, brt %u)\n", gLastCmd, gNavAct,
                  PAGE_NAMES[uiPage], nav.focus[uiPage], nav.edit, cfg.brt);
#endif
}

bool navLinkAlive(uint32_t now) { const uint32_t t = gNavHbMs; return gNavHbCount && msSince(now, t) <= NAV_HB_TIMEOUT_MS; }

void uiService(uint32_t now)   // timeouts (gUiMtx held); NVS is prefsService(), called outside the lock
{
  if (gSlotHoldMs && (uiPage != PG_GRAPH || gTouchMode != TM_BUTTON || gPressIdx < 0 || gPressIdx >= 5)) gSlotHoldMs = 0;   // lifted / slid off
  if (gSlotHoldMs && msSince(now, gSlotHoldMs) >= GSLOT_HOLD_MS) {
    const int s = gPressIdx; gSlotHoldMs = 0; gGestureUsed = true; gPressIdx = -1;
    if (cfg.gp[s] != GP_OFF) { cfg.gp[s] = GP_OFF; prefsTouch(); toast("SLOT CLEARED", C_AMBER, 900); act("SLOT CLEARED"); }
    if (nav.edit && nav.focus[PG_GRAPH] == s) nav.edit = false;
  }
  const bool scrub = gGrFrz.on && uiPage == PG_GRAPH && nav.focus[PG_GRAPH] == 5;    // v8.3: the frozen cursor never times out
  if (nav.edit && !scrub && (uint32_t)(now - nav.lastNavMs) >= EDIT_TIMEOUT_MS) { nav.edit = false; act("EDIT TIMEOUT"); }
  if (nav.armedId >= 0 && (int32_t)(now - nav.armedUntil) >= 0) disarm();
  if (gKeyCap && (uint32_t)(now - gKeyCapMs) >= KEYCAP_MS) { gKeyCap = false; act("KEY TEST TIMEOUT"); }
  if (gPixUntil && (int32_t)(now - gPixUntil) >= 0) gPixUntil = 0;
  if (gLedTestUntil && (int32_t)(now - gLedTestUntil) >= 0) gLedTestUntil = 0;
  shiftCfgSend(false);
  if (gRunAllStep && (int32_t)(now - gRunAllNextMs) >= 0) {           // one $TEST line per gap
    if (!parked()) gRunAllStep = 0;                                    // car moved: abandon the sequence
    else {
      if (gRunAllStep == 1)      { if (testSend("TEST,SD"))  gTestSdReqMs = now; }
      else if (gRunAllStep == 2) { if (testSend("TEST,DAQ")) gTestDaqReqMs = now; }
      else if (gRunAllStep == 3) { if (testSend("TEST,RGB,1")) gTestRgbReq = 1; }
      gRunAllStep = gRunAllStep >= 3 ? 0 : (uint8_t)(gRunAllStep + 1); gRunAllNextMs = now + RUN_ALL_GAP_MS;
    }
  }
  // fail-safe: if the nav controller was seen and then vanished, never leave a value "live"
  static bool navWasAlive = false; const bool alive = navLinkAlive(now);
  if (navWasAlive && !alive) {
    if (nav.edit && gTouchMode != TM_SLIDER) nav.edit = false;
    disarm(); gKeyCap = false; act("NAV LINK LOST");
    if (Serial.availableForWrite() >= 32) Serial.println("[UI] NAV LINK LOST (no $UI,HB)");
  }
  navWasAlive = alive;
}

// =====================================================================================
// ===================== touch: press feedback, slider drag, list scroll ================
// =====================================================================================
static int16_t gTouchX0 = 0, gTouchY0 = 0;

static int setHit(int x, int y, bool &onTrack)       // SETUP item under a screen point
{
  onTrack = false;
  for (int i = 0, n = setCount(uiPage); i < n; i++) {
    const SetItem *it = setItem(uiPage, i);
    if (inRect(it->r, x, y)) { onTrack = it->kind == WK_SLIDER && y >= it->r.y + 30; return i; }
  }
  return -1;
}
static void sliderFromX(WId id, int x)
{
  int mn, mx, st; if (!sliderSpec(id, mn, mx, st)) return;
  const SetItem *it = nullptr;
  for (int k = 0; k < SET_N; k++) if (SET_ITEMS[k].id == id) it = &SET_ITEMS[k];
  if (!it) return;
  const float f = clampf((x - setTrackX0(it->r)) / (float)setTrackW(it->r), 0, 1);
  sliderSet(id, mn + (int)(f * (mx - mn) + 0.5f));
}
static int pageHit(int x, int y)
{
  const PageGroup &g = GROUPS[uiPage];
  for (int i = 0; i < g.n; i++) if (inRect(g.w[i].r, x, y)) return i;
  return -1;
}

void uiHandle(const Ev &e)
{
  gLastInputMs = millis();
  switch (e.type) {
    case EV_PRESS: {
      gGestureUsed = false; gTouchMode = TM_NONE; gPressIdx = -1; gTouchX0 = e.x; gTouchY0 = e.y;
      if (uiPage == PG_T_DISP) { gTchX = e.x; gTchY = e.y; gTchCnt++; gTchMs = millis(); }
      if ((gPixUntil && (int32_t)(gPixUntil - millis()) > 0) || gKeyCap) { gGestureUsed = true; break; }   // tap ends test
      if (isSetPage(uiPage)) {
        bool onTrack; int i = setHit(e.x, e.y, onTrack);
        if (i >= 0) {
          nav.focus[uiPage] = (int8_t)i; nav.ring = true; nav.lastNavMs = millis();
          if (onTrack) { gTouchMode = TM_SLIDER; gTouchWid = setItem(uiPage, i)->id; sliderFromX(gTouchWid, e.x); gGestureUsed = true; }
          else { gTouchMode = TM_BUTTON; gPressIdx = (int8_t)i; }
        }
      } else if (!isHomePage(uiPage)) {
        int i = pageHit(e.x, e.y);
        if (i >= 0) {
          gTouchMode = TM_BUTTON; gPressIdx = (int8_t)i;
          if (GROUPS[uiPage].w[i].id == G_FREEZE && gGrFrz.on) gTouchMode = TM_SCRUB;   // v8.3: drag = cursor, tap = live
          const WId id = GROUPS[uiPage].w[i].id;
          if (id >= G_SLOT0 && id <= G_SLOT4) { const uint32_t t = millis(); gSlotHoldMs = t ? t : 1; }   // v8.3.1: hold = clear
        }
      }
      break; }
    case EV_MOVE:
      if (uiPage == PG_T_DISP) { gTchX = e.x; gTchY = e.y; gTchMs = millis(); }
      if (gTouchMode == TM_SLIDER) sliderFromX(gTouchWid, e.x);
      else if (gTouchMode == TM_SCRUB) {
        if (!gGestureUsed && abs(e.x - gTouchX0) >= 6) { gGestureUsed = true; gPressIdx = -1; }   // a drag, not a tap
        if (gGestureUsed) graphScrubX(e.x);
      }
      else if (gTouchMode == TM_BUTTON) {
        bool tr; const int h = isSetPage(uiPage) ? setHit(e.x, e.y, tr) : pageHit(e.x, e.y);
        if (h != gPressIdx) gPressIdx = -1;
      }
      break;
    case EV_RELEASE:
      gTouchMode = TM_NONE; gSlotHoldMs = 0;
      break;
    case EV_SWIPE_L: case EV_SWIPE_R:                       // v6: horizontal = mode
      gPressIdx = -1;
      if (gTouchMode == TM_SCRUB) { gGestureUsed = true; break; }   // v8.3: sideways on the frozen plot = cursor
      if (gPixUntil || gKeyCap) { gPixUntil = 0; gKeyCap = false; break; }
      if (!gGestureUsed) uiGoMode(e.type == EV_SWIPE_L ? 1 : -1);
      break;
    case EV_SWIPE_U: case EV_SWIPE_D:                       // vertical = screen (a slider drag sets gGestureUsed)
      gPressIdx = -1;
      if (gPixUntil || gKeyCap) { gPixUntil = 0; gKeyCap = false; break; }
      if (!gGestureUsed) uiGoScreen(e.type == EV_SWIPE_U ? 1 : -1);
      break;
    case EV_TAP: {
      int8_t pressed = gPressIdx; gPressIdx = -1;
      if (gPixUntil || gKeyCap) { gPixUntil = 0; gKeyCap = false; break; }
      if (gGestureUsed) break;
      if (isHomePage(uiPage)) { if (gAlertUntil && (int32_t)(gAlertUntil - millis()) > 0) alertAck(); break; }   // no page change on a stray tap
      if (isSetPage(uiPage)) {
        bool onTrack; int i = setHit(e.x, e.y, onTrack);
        if (i < 0 || i != pressed) break;
        FocusInfo fi; focusInfo(uiPage, i, fi);
        if (fi.kind == WK_SLIDER) break;                    // label tap only focuses; drag the track to set
        if (nav.armedId != (int8_t)fi.id) disarm();
        widgetActivate(fi);
        break;
      }
      int i = pageHit(e.x, e.y);
      if (i >= 0 && i == pressed) {
        nav.focus[uiPage] = (int8_t)i; nav.lastNavMs = millis();
        FocusInfo fi; focusInfo(uiPage, i, fi);
        if (nav.armedId != (int8_t)fi.id) disarm();
        widgetActivate(fi);
      }
      break; }
    default: break;
  }
}

// =====================================================================================
