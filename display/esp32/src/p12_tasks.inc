
// =====================================================================================
// ===================== frame pipeline + v6 task architecture =========================
// =====================================================================================
//  core 0  render (prio 1)  : snapshot inputs -> draw the whole frame into the PSRAM back buffer
//          lcdflush (prio 1): tile diff + SPI push of the previous frame (40 MHz, never more)
//  core 1  uartrx (prio 3)  : STM32 link parsing ($UI/$TLM/$DIO/$DST + binary frames), never blocks on UI
//          touch  (prio 2)  : GT911 polling -> event queue
//          logic  (prio 2)  : nav commands, touch events, vehicle/timing model, alerts, timeouts, NVS
// Shared UI/model state is guarded by ONE mutex (gUiMtx, priority inheritance). Logic holds it
// < 1 ms per 5 ms cycle; render holds it only while drawing (~5-15 ms), NOT while pushing pixels.
// The RX task never takes it (it hands data over through queues / spinlock copies), so the
// UART link can never be stalled by the display. Flash writes (NVS) run outside the lock.
// Fail-safes: task watchdog on render, flush and logic (TWDT_MS -> reboot); after a crash or
// watchdog reset the boot video is skipped so the dash is back in ~1 s; every value has a
// freshness window and shows "--" when stale; a lost nav heartbeat cancels edit/arm/capture.
static SemaphoreHandle_t gUiMtx = nullptr;
static constexpr uint32_t FRAME_MS = 16;          // 60 fps cap (no TE pin on SPI: higher = more tearing)
static constexpr uint32_t LOGIC_MS = 5;           // logic cycle (input latency budget)
static constexpr uint32_t TWDT_MS = 3000;         // task watchdog timeout
static volatile uint32_t gRenderBeatMs = 0, gLogicBeatMs = 0;

// Draws one frame into the back buffer. gUiMtx held by the caller. false = no buffer free (skip).
static bool uiRenderLocked(uint32_t now, int &txMin, int &txMax)
{
  static uint32_t last = 0;
  if (!fbBegin()) return false;                  // back buffer still on the wire: skip, never wait
  const uint32_t r0 = micros();
  float dt = last ? clampf((now - last) / 1000.0f, 0.001f, 0.1f) : 0.016f; last = now;

  medGetSnapshot(&gSnap);
  gLink = !simEnabled && (gV7Live || (gSnap.hasFrame && msSince(now, gSnap.lastRxMs) <= MED_TIMEOUT_MS));
  gDaq = simEnabled || (gV7Live ? (gV7.fast.flags & VF_DAQ_OK) != 0 : (gLink && (gSnap.frame.sys_flags & FLAG_DAQ_ONLINE)));
  diagRefresh(now);

  // RPM glide (v7.2): RPM arrives at 50 Hz (v7 STM32) but is drawn at 60 Hz. Between samples the display
  // extrapolates along the last slope for at most one sample period (slope clamped to +-1500 rpm per sample, so a
  // gear change cannot overshoot), then a light 18 ms filter removes the remaining steps. Display only: logging,
  // alerts and the LED strip use the raw values on the STM32.
  {
    static uint32_t rSeq = 0, rT0 = 0, rT1 = 0; static float r0v = 0, r1v = 0;
    if (isOk(VB_RPM)) {
      const uint32_t seq = gV7Live ? gV7.fastCnt : dataSeq;
      if (seq != rSeq) { rSeq = seq; r0v = r1v; rT0 = rT1; r1v = V.rpm; rT1 = now; }
      float target = r1v; const uint32_t per = rT1 - rT0;
      if (rT0 && per >= 5 && per <= 100) target = r1v + clampf(r1v - r0v, -1500, 1500) * clampf((now - rT1) / (float)per, 0, 1);
      smRpm += (clampf(target, 0, 20000) - smRpm) * (1.0f - expf(-dt / 0.018f));
    } else { smRpm += (0 - smRpm) * (1.0f - expf(-dt / 0.04f)); rT0 = rT1 = 0; }
    if ((uint32_t)(now - gRpmShownMs) >= 100 || abs((int)smRpm - gRpmShown) > 400) {   // digits: 10 Hz, steps of 50
      gRpmShown = ((int)(smRpm + 25) / 50) * 50; gRpmShownMs = now;
    }
  }
  const float ts = speedValid() ? dispSpeed() : 0;   // display smoothing only
  smSpd += (ts - smSpd) * (1.0f - expf(-dt / 0.10f));
  // TPS / brake bars (v7.2, anti-tear): fill moves at most 8 bar-widths per second (full sweep 125 ms), so each
  // frame repaints only a narrow strip at the bar's edge. A big jump in one frame = a wide SPI push that the
  // panel's scan (no tearing-effect pin on this board) can catch half-written.
  {
    const float tt = isOk(VB_TPS) ? clampf(V.tps / 100.0f, 0, 1) : 0, tb = isOk(VB_BF) ? clampf(V.brkF / BRAKE_MAX_BAR, 0, 1) : 0, m = 8.0f * dt;
    smTpsF += clampf(tt - smTpsF, -m, m); smBrkF += clampf(tb - smBrkF, -m, m);
  }
  themeSample(now);                          // v8: pedal traces + delta-per-lap history (TELEMETRY)
  if (smRpm >= rpmPeak) { rpmPeak = smRpm; rpmPeakAt = now; }
  else if (now - rpmPeakAt > 900) rpmPeak = fmaxf(smRpm, rpmPeak - 6000.0f * dt);
  alertsEvaluate(now);
  if (gLedTestUntil) {                       // LED TEST: sweep LEDS START - 500 .. SHIFT + 800 rpm (strip does the same)
    const float p = clampf((now - gLedTestStart) / (float)LED_TEST_MS, 0, 1), a = cfg.ledStart - 500.0f, z = cfg.shift + 800.0f;
    gDispRpm = a + p * (z - a); gDispRpmOk = true;
  } else { gDispRpm = smRpm; gDispRpmOk = isOk(VB_RPM); }

  txMin = 0; txMax = FB_TX;
  if (drawPixelTest(now)) { pfRenderUs = micros() - r0; return true; }

  fb.fillScreen(C_BG);                       // every page repaints the whole frame (double buffer safe)
  switch (uiPage) {
    case PG_MAIN:     pgMain(now); break;
    case PG_TRACK:    pgTrack(now); break;
    case PG_TIMER:    pgTimer(now); break;
    case PG_MAP:      pgMap(now); break;
    case PG_PERF:     pgPerf(now); break;
    case PG_ENGINE:   pgEngine(); break;
    case PG_GRAPH:    pgGraph(now); break;
    case PG_BRAKE:    pgBrakes(); break;
    case PG_DYN:      pgDynamics(); break;
    case PG_GPS:      pgGps(); break;
    case PG_DAQ:      pgDaq(now); break;
    case PG_SYSTEM:   pgSystem(now); break;
    case PG_PIT:      pgPitSync(); break;
    case PG_SD:       pgSd(now); break;
    case PG_EVENTS:   pgEvents(); break;
    case PG_SETTINGS: case PG_SET_SHIFT: case PG_SET_ALERT: pgSettings(now); break;
    case PG_T_HEALTH: pgTestHealth(now); break;
    case PG_T_NAV:    pgTestNav(now); break;
    case PG_T_INPUT:  pgTestInput(); break;
    case PG_T_PULSE:  pgTestPulse(); break;
    case PG_T_POWER:  pgTestPower(now); break;
    case PG_T_SD:     pgTestSd(now); break;
    case PG_T_LED:    pgTestLed(now); break;
    case PG_T_LINK:   pgTestLink(now); break;
    case PG_T_DISP:   pgTestDisp(now); break;
    default: break;
  }
  drawPageButtons();
  drawFocus();
  drawEdge();
  drawHud(now);
  drawToast(now);
  drawTouchCross(now);
  drawBadge(now);            // top layer

  pfRenderUs = micros() - r0;
  return true;
}

// v7.2: each page redraws only as fast as its content changes. The background work (UART link, vehicle model,
// lap timing, alerts, logging commands, NVS) runs in the logic / RX tasks whatever page is open; only the
// DRAWING follows the page. An input event or page change redraws at once (0 wait), and overlays (toast, HUD,
// press feedback, tests) temporarily run at 30 fps. Static pages cost ~0 CPU and no SPI traffic.
static uint32_t pagePeriodMs(uint8_t pg)
{
  switch (pg) {
    case PG_MAIN: case PG_TRACK: return FRAME_MS;                                   // 60 fps: shift light, bars
    case PG_GRAPH: return graphPeriodMs(millis());                                  // v8.2: the data's own rate
    case PG_TIMER: case PG_PERF: case PG_ENGINE: case PG_BRAKE: case PG_DYN:
    case PG_T_NAV: case PG_T_INPUT: return FRAME_MS;                                // v8.1: 60 fps (bars/needles glide)
    case PG_MAP: case PG_T_DISP: return 33;                                         // 30 fps: map dot, panel test
    case PG_GPS: case PG_T_PULSE: return 50;                                        // 20 fps
    case PG_DAQ: case PG_SYSTEM: case PG_PIT: case PG_SD: case PG_EVENTS:
    case PG_T_POWER: case PG_T_LED: case PG_T_LINK: return 100;                     // 10 fps: status pages
    default: return 200;                                                            // SETUP, HEALTH, SD test: 5 fps
  }
}
static bool overlayActive(uint32_t now)
{
  return (int32_t)(gToastUntil - now) > 0 || (int32_t)(gHudUntil - now) > 0 || gPressIdx >= 0 || gLedTestUntil ||
         (gPixUntil && (int32_t)(gPixUntil - now) > 0) || gTouchMode != TM_NONE || nav.armedId >= 0;
}

static void renderTask(void *)
{
  esp_task_wdt_add(nullptr);
  uint32_t lastFrame = 0, seenInput = 0; uint8_t seenPage = 0xFF;
  for (;;) {
    esp_task_wdt_reset();
    const uint32_t now = millis();
    gRenderBeatMs = now;
    uint32_t period = pagePeriodMs(uiPage);
    if (period > 33 && overlayActive(now)) period = 33;
    const bool kick = gLastInputMs != seenInput || uiPage != seenPage;            // react to input immediately
    if (((uint32_t)(now - lastFrame) < period && !kick) || !fbReady()) { vTaskDelay(1); continue; }
    seenInput = gLastInputMs; seenPage = uiPage;
    if (xSemaphoreTake(gUiMtx, pdMS_TO_TICKS(40)) != pdTRUE) { vTaskDelay(1); continue; }
    int a = 0, b = FB_TX;
    const bool ok = uiRenderLocked(now, a, b);
    xSemaphoreGive(gUiMtx);
    if (ok) { fbEnd(a, b); lastFrame = now; }    // push outside the lock (sync path in single-buffer mode)
    vTaskDelay(1);                               // always yield a tick (touch/flush/idle on core 0)
  }
}

static void logicTask(void *)
{
  esp_task_wdt_add(nullptr);
  TickType_t wake = xTaskGetTickCount();
  uint32_t lastSim = millis();
  for (;;) {
    esp_task_wdt_reset();
    const uint32_t now = millis();
    gLogicBeatMs = now;
    if (xSemaphoreTake(gUiMtx, pdMS_TO_TICKS(100)) == pdTRUE) {
      medApplyToVehicle();
      Ev e;
      while (inputPoll(e)) uiHandle(e);
      UiCmd c;
      while (uiCmdPoll(c)) uiCommand(c, now);   // hardware navigation (event handlers may write the PWM)
      uiService(now);                           // timeouts + nav-loss fail-safe
      const uint32_t el = now - lastSim;
      if (el >= FRAME_MS) {                     // vehicle / timing model at ~60 Hz, dt-based
        const float dt = el > 100 ? 0.1f : el * 0.001f; lastSim = now;
        vehicleTick(dt); timingUpdate(now, dt); historyUpdate(now, dt);
      }
      xSemaphoreGive(gUiMtx);
    }
    prefsService(now);                          // debounced NVS write, outside the lock (flash stalls caches)
    perfService(now);
    if (xTaskDelayUntil(&wake, pdMS_TO_TICKS(LOGIC_MS)) == pdFALSE) { wake = xTaskGetTickCount(); vTaskDelay(1); }
  }
}

static void twdtSetup()
{
  // Watch our own tasks only. Idle-task monitoring is off: render + flush legitimately keep core 0
  // busy during full-screen redraws, and a missed IDLE tick must never reboot a working dash.
  esp_task_wdt_config_t c = {};
  c.timeout_ms = TWDT_MS; c.idle_core_mask = 0; c.trigger_panic = true;   // panic -> reboot
  if (esp_task_wdt_reconfigure(&c) != ESP_OK) esp_task_wdt_init(&c);
}

// ===================== setup / loop =====================
LGFX_CrowPanel lcd;
#ifndef HOST_PREVIEW

static bool recoveryBoot(esp_reset_reason_t r)
{
  return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
}

void setup()
{
  gEspReset = esp_reset_reason();
  const bool recovery = recoveryBoot(gEspReset);
  Serial.begin(115200);
  uiSettingsLoad();                 // NVS -> brightness / thresholds / badge
  lcd.init(); lcd.setRotation(1);
  uiBacklightBoot();                // one-time PWM apply at boot (default 80 %)
  lcd.fillScreen(C_BG);
  inputStart();
  if (!recovery) bootPlay();        // crash / watchdog / brownout: straight back to the dash
  else Serial.printf("[BOOT] recovery boot (reset reason %d): video skipped\n", (int)gEspReset);
  if (!uiInit()) {
    Serial.println("FRAMEBUFFER ALLOC FAIL - enable OPI PSRAM");
    lcd.fillScreen(C_RED); lcd.setTextColor(C_WHITE, C_RED); lcd.setTextSize(2);
    lcd.drawString("DISPLAY FAULT: NO PSRAM FRAMEBUFFER", 20, 150);
  }
  vehicleInit();
  uiInputInit();          // $UI queue must exist before the RX task starts
  uartBridgeStart();      // STM32 link (MED_UART_BAUD), RX task on core 1 ($UI/$TLM/$DIO/$DST lines + binary frames)
  pitSyncStart();         // Wi-Fi stays OFF until Pit Sync is entered
  if (recovery) toast("RECOVERED FROM RESET", C_AMBER, 4000);

  gUiMtx = xSemaphoreCreateMutex();
  twdtSetup();
  xTaskCreatePinnedToCore(logicTask, "logic", 6144, nullptr, 2, &gLogicTask, 1);
  xTaskCreatePinnedToCore(renderTask, "render", 8192, nullptr, 1, &gRenderTask, 0);
}

void loop()
{
  vTaskDelete(nullptr);   // v6: all work runs in pinned tasks (render core 0, logic core 1)
}
#endif  // HOST_PREVIEW
