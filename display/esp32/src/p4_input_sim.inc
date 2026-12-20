
// ===================== touch input (GT911 polling task) + boot clip =====================
#ifndef HOST_PREVIEW

static constexpr uint32_t POLL_MS = 8;
static constexpr uint32_t RELEASE_MS = 40;    // debounce: no touch for this long = released (GT911 reports every ~10 ms)
static constexpr uint32_t MOVE_MS = 25;       // drag events at <= 40 Hz
static constexpr int SWIPE_PX = 50;           // v7.1: a swipe fires the moment the finger has moved this far
static constexpr int TAP_SLOP = 28;

static QueueHandle_t q = nullptr;

// v4: also emits PRESS / MOVE / RELEASE so sliders can be dragged and lists scrolled.
// TAP / SWIPE classification on release is unchanged (sent after RELEASE).
static void touchTask(void *)
{
  bool down = false, swiped = false;
  uint32_t lastSeen = 0, lastMove = 0;
  int sx = 0, sy = 0, lx = 0, ly = 0, mx = 0, my = 0;
  for (;;) {
    uint_fast16_t rx, ry;
    bool t = lcd.getTouch(&rx, &ry);
    uint32_t now = millis();
    if (t) {
      lx = constrain((int)rx, 0, SCR_W - 1);
      ly = constrain((int)ry, 0, SCR_H - 1);
      lastSeen = now;
      if (!down) {
        down = true; swiped = false; sx = mx = lx; sy = my = ly;
        Ev p = {EV_PRESS, (int16_t)sx, (int16_t)sy}; xQueueSend(q, &p, 0);
      } else if ((abs(lx - mx) >= 2 || abs(ly - my) >= 2) && now - lastMove >= MOVE_MS) {
        mx = lx; my = ly; lastMove = now;
        Ev m = {EV_MOVE, (int16_t)lx, (int16_t)ly}; xQueueSend(q, &m, 0);
      }
      // v7.1: classify the swipe WHILE the finger is still down -> the page changes ~0.1-0.2 s earlier
      // than waiting for lift-off. (A slider drag is excluded by the UI: it sets gGestureUsed on PRESS.)
      if (!swiped) {
        const int dx = lx - sx, dy = ly - sy;
        Ev e = {EV_NONE, 0, 0};
        if (abs(dx) >= SWIPE_PX && abs(dy) <= abs(dx) / 2) e.type = (dx < 0) ? EV_SWIPE_L : EV_SWIPE_R;
        else if (abs(dy) >= SWIPE_PX && abs(dx) <= abs(dy) / 2) e.type = (dy < 0) ? EV_SWIPE_U : EV_SWIPE_D;
        if (e.type != EV_NONE) { swiped = true; xQueueSend(q, &e, 0); }
      }
    } else if (down && now - lastSeen >= RELEASE_MS) {
      down = false;
      Ev r = {EV_RELEASE, (int16_t)lx, (int16_t)ly}; xQueueSend(q, &r, 0);
      int dx = lx - sx, dy = ly - sy;
      Ev e = {EV_NONE, 0, 0};
      if (!swiped && abs(dx) <= TAP_SLOP && abs(dy) <= TAP_SLOP) { e.type = EV_TAP; e.x = sx; e.y = sy; }
      if (e.type != EV_NONE) xQueueSend(q, &e, 0);
    }
    vTaskDelay(pdMS_TO_TICKS(POLL_MS));
  }
}

void inputStart()
{
  q = xQueueCreate(32, sizeof(Ev));
  xTaskCreatePinnedToCore(touchTask, "touch", 4096, nullptr, 2, nullptr, 1);   // v6: core 1 (core 0 = display only)
}

bool inputPoll(Ev &e) { return q && xQueueReceive(q, &e, 0) == pdTRUE; }


void bootPlay()
{
  uint32_t t0 = millis();
  const int32_t period = 1000 / BOOT_VID_FPS;
  Ev e;
  for (uint16_t f = 0; f < BOOT_VID_FRAMES; f++) {
    int32_t wait = (int32_t)(t0 + (uint32_t)f * 1000 / BOOT_VID_FPS - millis());
    if (wait > 0) delay(wait);
    else if (wait < -period && f < BOOT_VID_FRAMES - 1) continue;   // behind: skip frame
    lcd.drawJpg(BOOT_VID_DATA + BOOT_VID_OFF[f], BOOT_VID_OFF[f + 1] - BOOT_VID_OFF[f], 0, 0);
    if (inputPoll(e)) break;
  }
  delay(400);
  lcd.fillScreen(C_BG);
}


#else
static QueueHandle_t q = nullptr;
void inputStart() { q = xQueueCreate(32, sizeof(Ev)); }
bool inputPoll(Ev &e) { return q && xQueueReceive(q, &e, 0) == pdTRUE; }
void bootPlay() {}
void hostTouch(const Ev &e) { xQueueSend(q, &e, 0); }
#endif

// ===================== simulator (SETUP > DATA SOURCE = SIM; also drives the host previews) =====================
static constexpr float TRK_S = 300.0f, TRK_R = 40.0f;
static const float TRK_L = 2 * TRK_S + 2 * PI * TRK_R;
static const float RATIO[7] = {1, 4.0f, 6.2f, 8.2f, 10.2f, 12.2f, 13.6f};   // km/h per 1000 rpm
static constexpr double BASE_LAT = 12.9716, BASE_LON = 77.5946;
static float simS = 0, simV = 0, simThr = 0, simBrk = 0, simBtFL = 45, simBtFR = 45;
static float simGLong = 0, simGLat = 0, simT = 0, simRows = 0;
static int simGear = 1;

static void simPos(float s, float &x, float &y)
{
  const float a = TRK_S, b = a + PI * TRK_R, c = b + a;
  if (s < a)      { x = -TRK_S / 2 + s; y = -TRK_R; }
  else if (s < b) { float t = -PI / 2 + (s - a) / TRK_R; x = TRK_S / 2 + TRK_R * cosf(t); y = TRK_R * sinf(t); }
  else if (s < c) { x = TRK_S / 2 - (s - b); y = TRK_R; }
  else            { float t = PI / 2 + (s - c) / TRK_R; x = -TRK_S / 2 + TRK_R * cosf(t); y = TRK_R * sinf(t); }
}

void simInit()
{
  simS = 0; simV = 0; simGear = 1; simT = 0; locFrac = 0;
  V.sdOk = true; V.fix = true;
  if (!lapRunning) splitLap();
  historyReset();
}

void simStep(float dt)
{
  simT += dt;
  const float a = TRK_S, b = a + PI * TRK_R, c = b + a;
  float sp = fmodf(simS, TRK_L); bool turn = false; float dist = 1e9f;
  if (sp < a) dist = a - sp; else if (sp < b) turn = true; else if (sp < c) dist = c - sp; else turn = true;

  const float vCor = 17.0f, vTop = 40.0f, planDec = 11.0f;
  float vT = turn ? vCor : fminf(vTop, sqrtf(vCor * vCor + 2 * planDec * dist));
  float err = vT - simV, thr = 0, brk = 0;
  if (err > 0.6f) thr = clampf(err / 3.0f, 0.35f, 1.0f);
  else if (err < -0.8f) brk = clampf(-err / 3.0f, 0.25f, 1.0f);
  else thr = 0.3f;
  float k = fminf(1.0f, dt * 8.0f);
  simThr += (thr - simThr) * k; simBrk += (brk - simBrk) * k;
  float acc = simThr * 11.0f * (1.0f - simV / 46.0f) - simBrk * 12.5f - 0.02f * simV;
  simV = fmaxf(0.0f, simV + acc * dt);
  simGLong += (acc / 9.81f - simGLong) * fminf(1.0f, dt * 10.0f);
  float gl = turn ? simV * simV / TRK_R / 9.81f : 0.0f;
  simGLat += (gl - simGLat) * fminf(1.0f, dt * 6.0f);
  simS += simV * dt;
  if (simS >= TRK_L) { simS -= TRK_L; splitLap(); }

  float vk = simV * 3.6f;
  float raw = vk / RATIO[simGear] * 1000.0f;
  if (raw > 10300.0f && simGear < 6) simGear++; else if (raw < 5500.0f && simGear > 1) simGear--;
  raw = vk / RATIO[simGear] * 1000.0f;
  float rpm = (simGear == 1) ? fmaxf(raw, 1500.0f + simThr * 3800.0f) : fmaxf(raw, 1500.0f);

  float cool = 0.015f * (0.3f + simV / 25.0f);
  simBtFL += (simBrk * simV * 0.95f - (simBtFL - 35.0f) * cool) * dt;
  simBtFR += (simBrk * simV * 1.05f - (simBtFR - 35.0f) * cool) * dt;

  float fl = vk * (turn ? 0.985f : 1.0f), fr = vk * (turn ? 1.015f : 1.0f);
  if (simBrk > 0.85f) { float sn = sinf(simT * 25.0f); fl *= 1.0f - 0.08f * sn * sn; }

  V.rpm = rpm + 25.0f * sinf(simT * 40.0f);
  V.tps = clampf(simThr * 100.0f, 0, 100);
  V.brkF = simBrk * 95.0f; V.brkR = simBrk * 52.0f;
  V.wFL = fl; V.wFR = fr;
  V.gear = simV < 0.8f ? 0 : simGear;
  V.vbat = 13.6f + 0.2f * sinf(simT * 2.0f);
  V.btFL = simBtFL; V.btFR = simBtFR;
  V.ride = 38.0f - simGLong * 5.0f + 0.4f * sinf(simT * 7.0f);
  V.gLat = simGLat; V.gLong = simGLong;
  V.ect = 88.0f + 6.0f * sinf(simT * 0.05f); V.spdF = vk;
  V.bias = (V.brkF + V.brkR) > 2.0f ? V.brkF / (V.brkF + V.brkR) * 100.0f : 0;
  V.valid = (uint32_t)VB_ALL & ~(V.bias > 0 ? 0u : (uint32_t)VB_BIAS);
  locFrac = fmodf(simS, TRK_L) / TRK_L;
  float ph = fmodf(simT, 90.0f);
  if (ph > 70.0f && ph < 76.0f) { V.valid &= ~VB_BTFL; V.btFL = 0; }   // sensor-fault demo

  float x, y; simPos(simS, x, y);
  V.lat = BASE_LAT + y / 110540.0;
  V.lon = BASE_LON + x / (111320.0 * cos(BASE_LAT * DEG_TO_RAD));
  V.spd = vk + 0.2f * sinf(simT * 3.0f); V.fix = true; V.sats = 12; V.alt = 920.0f; V.sdOk = true; V.hacc = 0.8f; V.gpsHz = 10.0f;
  if (V.sdLog) { simRows += dt * 10.0f; V.rows = (uint32_t)simRows; }
  dataSeq++;
}
