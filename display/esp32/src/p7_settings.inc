
// =====================================================================================
// ===================== ui_input.cpp : $UI command queue (RX task -> loop) ===========
// =====================================================================================
// gUiQ / gUiLines / gUiBad / gUiDrop are defined next to the RX task (uart_bridge.cpp section).
void uiInputInit() { if (!gUiQ) gUiQ = xQueueCreate(UI_QUEUE_LEN, sizeof(UiCmd)); }
bool uiCmdPoll(UiCmd &c) { return gUiQ && xQueueReceive(gUiQ, &c, 0) == pdTRUE; }

// =====================================================================================
// ===================== settings (NVS) + backlight ====================================
// =====================================================================================
static constexpr uint32_t NVS_DEBOUNCE_MS = 2000;   // v5: 2 s after the LAST input of any kind (flash stall never eats a press)
static uint32_t gLastInputMs = 0;                     // any $UI nav command or touch event (loop context)
static constexpr uint32_t HUD_MS = 2000;

static Cfg cfgSaved = CFG_DEFAULT;
static void themeApply() { themeSet(cfg.theme, cfg.dial); }   // loop/event context (render holds the UI mutex)
static Preferences gPrefs; static bool gPrefsOk = false;
static bool gPrefsDirty = false; static uint32_t gPrefsTouchMs = 0;

// slider ranges (value units as stored in cfg)
static bool sliderSpec(WId id, int &mn, int &mx, int &st)
{
  switch (id) {
    case S_BRIGHT:   mn = BRT_MIN; mx = BRT_MAX; st = BRT_STEP; return true;
    case S_SHIFT:    mn = 6000; mx = (int)RPM_MAX; st = 250; return true;
    case S_LEDSTART: mn = 3000; mx = (int)RPM_MAX - 1000; st = 250; return true;
    case S_CLT:      mn = 90; mx = 125; st = 1; return true;
    case S_VBAT:     mn = 105; mx = 130; st = 1; return true;
    case S_BT:       mn = 200; mx = 500; st = 10; return true;
    default: return false;
  }
}
static int sliderGet(WId id)
{
  switch (id) {
    case S_BRIGHT: return cfg.brt; case S_SHIFT: return cfg.shift; case S_LEDSTART: return cfg.ledStart;
    case S_CLT: return cfg.cltAlert; case S_VBAT: return cfg.vbatAlert10; case S_BT: return cfg.btAlert;
    case G_SLOT0: case G_SLOT1: case G_SLOT2: case G_SLOT3: case G_SLOT4: return cfg.gp[id - G_SLOT0];
    case G_FREEZE: return (int)(gGrFrz.off / 100);              // cursor, 0.1 s before the freeze moment
    default: return 0;
  }
}
static int snapClamp(WId id, int v)
{
  int mn, mx, st; if (!sliderSpec(id, mn, mx, st)) return v;
  if (v < mn) v = mn; if (v > mx) v = mx;
  return mn + ((v - mn + st / 2) / st) * st > mx ? mx : mn + ((v - mn + st / 2) / st) * st;
}
static bool cfgValid(const Cfg &c)
{
  int mn = 0, mx = 0, st = 1;
  struct { WId id; int v; } chk[] = {{S_BRIGHT, c.brt}, {S_SHIFT, c.shift}, {S_LEDSTART, c.ledStart},
                                     {S_CLT, c.cltAlert}, {S_VBAT, c.vbatAlert10}, {S_BT, c.btAlert}};
  for (auto &k : chk) { sliderSpec(k.id, mn, mx, st); if (k.v < mn || k.v > mx || (k.v - mn) % st) return false; }
  for (int i = 0; i < 5; i++) {                                   // v8.2: graph slots in range, no parameter twice
    if (c.gp[i] >= GP_COUNT) return false;
    for (int j = 0; j < i; j++) if (c.gp[i] != GP_OFF && c.gp[i] == c.gp[j]) return false;
  }
  return c.ledStart + 1000 <= c.shift && c.ledStyle < SLS_COUNT && c.home <= 1 && c.theme < TH_COUNT && c.dial < DIAL_COUNT &&
         c.gwin < 4 && c.gmode <= 1 && c.gpred <= 1;
}

void uiSettingsLoad()
{
  gPrefsOk = gPrefs.begin("arion_ui", false);
  if (!gPrefsOk) { Serial.println("[UI] NVS open failed - settings will not persist"); return; }
  Cfg c;
  c.brt = gPrefs.getUChar("brt", CFG_DEFAULT.brt);       c.shift = gPrefs.getUShort("shift", CFG_DEFAULT.shift);
  c.ledStart = gPrefs.getUShort("ledst", CFG_DEFAULT.ledStart); c.cltAlert = gPrefs.getUChar("clt", CFG_DEFAULT.cltAlert);
  c.vbatAlert10 = gPrefs.getUChar("vbat", CFG_DEFAULT.vbatAlert10); c.btAlert = gPrefs.getUShort("bt", CFG_DEFAULT.btAlert);
  c.alerts = gPrefs.getBool("alerts", true);             c.badge = (UI_INPUT_DEBUG_BADGE != 0) && gPrefs.getBool("badge6", false);
  c.fastSync = gPrefs.getBool("fast7", true);
  c.ledStyle = gPrefs.getUChar("lstyle", SLS_SPORT);      c.home = gPrefs.getUChar("home", 0);
  c.theme = gPrefs.getUChar("theme8", TH_APEX);          c.dial = gPrefs.getUChar("dial8", DIAL_RING);
  static const char *const GK[5] = {"g9p0", "g9p1", "g9p2", "g9p3", "g9p4"};
  for (int i = 0; i < 5; i++) c.gp[i] = gPrefs.getUChar(GK[i], CFG_DEFAULT.gp[i]);
  c.gwin = gPrefs.getUChar("g9win", CFG_DEFAULT.gwin);    c.gmode = gPrefs.getUChar("g9mode", CFG_DEFAULT.gmode);
  c.gpred = gPrefs.getUChar("g9pred", CFG_DEFAULT.gpred);
  cfg = cfgValid(c) ? c : CFG_DEFAULT;                    // corrupt / first boot -> defaults (80 %)
  cfgSaved = cfg;
  themeApply();
}

static void prefsTouch() { gPrefsDirty = true; gPrefsTouchMs = millis(); }

enum : uint8_t { TM_NONE, TM_SLIDER, TM_BUTTON, TM_SCRUB };   // v8.3 TM_SCRUB: finger on the frozen GRAPHS plot
static bool gShiftDirty = true;               // shift-light config changed -> resend to the STM32 now
static uint8_t gTouchMode = TM_NONE; static WId gTouchWid = W_NONE;

static void prefsService(uint32_t now)       // loop context; flash write only, NEVER the PWM
{
  if (!gPrefsDirty || (uint32_t)(now - gPrefsTouchMs) < NVS_DEBOUNCE_MS) return;
  if ((uint32_t)(now - gLastInputMs) < NVS_DEBOUNCE_MS) return;   // user still operating the controls
  if (gTouchMode == TM_SLIDER) return;       // flash write stalls the cache (~ms hitch): never mid-drag
  gPrefsDirty = false;
  if (!gPrefsOk) return;
  if (cfg.brt != cfgSaved.brt)                 gPrefs.putUChar("brt", cfg.brt);
  if (cfg.shift != cfgSaved.shift)             gPrefs.putUShort("shift", cfg.shift);
  if (cfg.ledStart != cfgSaved.ledStart)       gPrefs.putUShort("ledst", cfg.ledStart);
  if (cfg.cltAlert != cfgSaved.cltAlert)       gPrefs.putUChar("clt", cfg.cltAlert);
  if (cfg.vbatAlert10 != cfgSaved.vbatAlert10) gPrefs.putUChar("vbat", cfg.vbatAlert10);
  if (cfg.btAlert != cfgSaved.btAlert)         gPrefs.putUShort("bt", cfg.btAlert);
  if (cfg.alerts != cfgSaved.alerts)           gPrefs.putBool("alerts", cfg.alerts);
  if (cfg.badge != cfgSaved.badge)             gPrefs.putBool("badge6", cfg.badge);
  if (cfg.fastSync != cfgSaved.fastSync)       gPrefs.putBool("fast7", cfg.fastSync);
  if (cfg.ledStyle != cfgSaved.ledStyle)       gPrefs.putUChar("lstyle", cfg.ledStyle);
  if (cfg.home != cfgSaved.home)               gPrefs.putUChar("home", cfg.home);
  if (cfg.theme != cfgSaved.theme)             gPrefs.putUChar("theme8", cfg.theme);
  if (cfg.dial != cfgSaved.dial)               gPrefs.putUChar("dial8", cfg.dial);
  static const char *const GK[5] = {"g9p0", "g9p1", "g9p2", "g9p3", "g9p4"};
  for (int i = 0; i < 5; i++) if (cfg.gp[i] != cfgSaved.gp[i]) gPrefs.putUChar(GK[i], cfg.gp[i]);
  if (cfg.gwin != cfgSaved.gwin)               gPrefs.putUChar("g9win", cfg.gwin);
  if (cfg.gmode != cfgSaved.gmode)             gPrefs.putUChar("g9mode", cfg.gmode);
  if (cfg.gpred != cfgSaved.gpred)             gPrefs.putUChar("g9pred", cfg.gpred);
  cfgSaved = cfg;
}

// The ONE place the backlight PWM is written. Callers: uiBacklightBoot() (setup) and
// brightnessSet() (input event handlers). Never from uiRender()/uiService()/timers.
static void blWrite(uint8_t pct)
{
  // Linear duty: 10 % -> 26/255 (visible, never blackout). LovyanGFX Light_PWM -> LEDC ch 7 on LCD_BL.
  lcd.setBrightness((uint8_t)(((uint16_t)pct * 255u + 50u) / 100u));
}
void uiBacklightBoot() { blWrite(cfg.brt); }

static uint32_t gHudUntil = 0;
static void brightnessSet(int pct, bool hud)  // EVENT CONTEXT ONLY
{
  pct = snapClamp(S_BRIGHT, pct);
  if (pct != cfg.brt) { cfg.brt = (uint8_t)pct; blWrite(cfg.brt); prefsTouch(); }
  if (hud) gHudUntil = millis() + HUD_MS;
}

static void sliderSet(WId id, int v)          // EVENT CONTEXT ONLY (ENC/UP/DOWN in edit, touch drag)
{
  v = snapClamp(id, v);
  switch (id) {
    case S_BRIGHT: brightnessSet(v, false); return;
    case S_SHIFT:    if (v == cfg.shift) return; cfg.shift = (uint16_t)v;
                     if (cfg.ledStart + 1000 > cfg.shift) cfg.ledStart = (uint16_t)snapClamp(S_LEDSTART, cfg.shift - 1000);
                     gShiftDirty = true; break;
    case S_LEDSTART: if (v + 1000 > cfg.shift) v = snapClamp(S_LEDSTART, cfg.shift - 1000);
                     if (v == cfg.ledStart) return; cfg.ledStart = (uint16_t)v; gShiftDirty = true; break;
    case S_CLT:  if (v == cfg.cltAlert) return; cfg.cltAlert = (uint8_t)v; break;
    case S_VBAT: if (v == cfg.vbatAlert10) return; cfg.vbatAlert10 = (uint8_t)v; break;
    case S_BT:   if (v == cfg.btAlert) return; cfg.btAlert = (uint16_t)v; break;
    default: return;
  }
  prefsTouch();
}
static void graphSlotStep(int slot, int dir);     // v8.2 (p10c_graph): knob picks a slot's parameter
static void graphScrub(int detents);              // v8.3 (p7b_gcore): knob moves the freeze cursor
static void sliderStep(WId id, int detents)
{
  if (id >= G_SLOT0 && id <= G_SLOT4) { graphSlotStep(id - G_SLOT0, detents); return; }
  if (id == G_FREEZE) { graphScrub(detents); return; }             // v8.3: knob moves the freeze cursor
  int mn, mx, st; if (sliderSpec(id, mn, mx, st)) sliderSet(id, sliderGet(id) + detents * st);
}

static void sliderFmt(WId id, int v, char *b, size_t n, const char *&unit)
{
  unit = "";
  switch (id) {
    case S_BRIGHT: snprintf(b, n, "%d", v); unit = "%"; break;
    case S_SHIFT: case S_LEDSTART: snprintf(b, n, "%d", v); unit = "RPM"; break;
    case S_CLT: case S_BT: snprintf(b, n, "%d", v); unit = "C"; break;
    case S_VBAT: { const unsigned u = (unsigned)constrain(v, 0, 255); snprintf(b, n, "%u.%u", u / 10u, u % 10u); } unit = "V"; break;
    default: b[0] = 0;
  }
}

