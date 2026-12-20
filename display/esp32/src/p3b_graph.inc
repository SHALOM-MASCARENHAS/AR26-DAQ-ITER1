// =====================================================================================
// ===================== v8.2 GRAPHS: per-parameter sample history =====================
// =====================================================================================
// Recording runs only while GRAPHS or ENGINE (the compact graph card) is open, and starts empty when the page
// opens; all parameters are recorded while it is open, so switching a slot shows the history since opening.
// Samples are taken WHEN THE DATA ARRIVES, at the source's own rate:
//   GS_FAST  VEH_FAST 0x60 (50 Hz on the v7 STM32)  RPM, speed, throttle, brake, G lat/long, gear, lap delta
//   GS_SLOW  VEH_SLOW 0x63 ( 5 Hz on the v7 STM32)  coolant, battery, disc temps, ride height
//   v6 STM32 ($TLM / DisplayFramePkt): both sources at the frame rate (slow ones decimated to <= 10 Hz)
//   SIM: fast 50 Hz, slow 5 Hz (same rates as the real link)
// Each sample carries the RECEIVE time (display millis), so the x position on the plot is the real time of the
// value and the drawn line is exactly as dense as the data: 50 Hz traces are smooth, 5 Hz ones show 5 points/s.
// Memory: 16-bit fixed point per parameter + one 32-bit timestamp per source sample, ~83 KB in PSRAM.
// Context: written by the logic task, read by the render task, both under gUiMtx (no extra locking).
enum GSrc : uint8_t { GS_FAST, GS_SLOW, GS_COUNT };
enum GParam : uint8_t { GP_OFF, GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_GLAT, GP_GLONG, GP_GEAR, GP_DELTA,
                        GP_ECT, GP_VBAT, GP_BTFL, GP_BTFR, GP_RIDE, GP_COUNT };
enum : uint8_t { GR_FIX = 1, GR_ZERO = 2, GR_SYM = 4 };            // range: fixed / lower bound pinned at 0 / +-symmetric
struct GDef {
  const char *name, *unit; uint8_t src, slot;                      // slot = index inside its source's value table
  float k;                                                         // stored int16 = value * k
  float lo, hi, minSpan; uint8_t rf, dec;                          // default range, smallest auto span, GR_*, decimals
};
static constexpr GDef GDEF[GP_COUNT] = {
  {"OFF",      "",     GS_FAST, 0, 1,    0, 1, 1, GR_FIX, 0},
  {"RPM",      "",     GS_FAST, 0, 1,    0, 12000, 12000, GR_FIX, 0},
  {"SPEED",    "KM/H", GS_FAST, 1, 10,   0, 150, 50, GR_ZERO, 0},
  {"THROTTLE", "%",    GS_FAST, 2, 10,   0, 100, 100, GR_FIX, 0},
  {"BRAKE",    "BAR",  GS_FAST, 3, 10,   0, 60, 10, GR_ZERO, 1},
  {"G LAT",    "G",    GS_FAST, 4, 1000, -1.5f, 1.5f, 1.0f, GR_SYM, 2},
  {"G LONG",   "G",    GS_FAST, 5, 1000, -1.5f, 1.5f, 1.0f, GR_SYM, 2},
  {"GEAR",     "",     GS_FAST, 6, 1,    0, 6, 6, GR_FIX, 0},
  {"DELTA",    "S",    GS_FAST, 7, 100,  -1, 1, 1.0f, GR_SYM, 2},
  {"COOLANT",  "C",    GS_SLOW, 0, 10,   60, 110, 10, 0, 0},
  {"BATTERY",  "V",    GS_SLOW, 1, 100,  12, 15, 1.0f, 0, 1},
  {"DISC FL",  "C",    GS_SLOW, 2, 10,   0, 400, 50, 0, 0},
  {"DISC FR",  "C",    GS_SLOW, 3, 10,   0, 400, 50, 0, 0},
  {"RIDE HT",  "MM",   GS_SLOW, 4, 10,   0, 80, 10, 0, 1},
};
static constexpr int GP_NV[GS_COUNT] = {8, 5};                     // parameters per source
static constexpr int GP_N[GS_COUNT] = {4096, 1024};                // ring length: 50 Hz x 82 s / 5..10 Hz x 102 s
static constexpr int16_t GP_INV = INT16_MIN;                       // sensor invalid / no data (a gap in the trace)
static constexpr uint32_t GP_WIN_MAX_MS = 60000;
struct GRing {
  uint32_t *t; int16_t *v;                                         // v[slot * N + i]
  int head, count; uint32_t lastMs; float perMs;                   // perMs = measured sample interval (EMA)
};
static GRing gGr[GS_COUNT] = {};
static bool gGrOk = false;
static uint32_t gGrGen = 0;                                        // +1 on every reset (scales restart too)
// v8.3 FREEZE: the GRAPHS view stops at tF and recording pauses, so the frozen history is exactly what was on the
// screen (nothing ages out of the rings while you look). off = cursor, ms before tF (knob / drag).
struct GFreeze { bool on; uint32_t tF, off; };
static GFreeze gGrFrz = {};

#ifndef HOST_PREVIEW
static void *grAlloc(size_t n) { void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); return p ? p : malloc(n); }
#else
static void *grAlloc(size_t n) { return malloc(n); }
#endif

static void graphReset()
{
  for (int s = 0; s < GS_COUNT; s++) { gGr[s].head = 0; gGr[s].count = 0; gGr[s].lastMs = 0; gGr[s].perMs = 0; }
  gGrGen++; gGrFrz = GFreeze{};
}
static void graphInit()                                            // setup(), before the tasks start
{
  if (gGrOk) return;
  bool ok = true;
  for (int s = 0; s < GS_COUNT; s++) {
    gGr[s].t = (uint32_t *)grAlloc(sizeof(uint32_t) * GP_N[s]);
    gGr[s].v = (int16_t *)grAlloc(sizeof(int16_t) * GP_N[s] * GP_NV[s]);
    ok = ok && gGr[s].t && gGr[s].v;
  }
  gGrOk = ok; graphReset();
  if (!ok) Serial.println("[GRAPH] history alloc failed - GRAPHS page disabled");
}

static inline int16_t grQ(float v, float k) { const float q = v * k; return (int16_t)(q > 32767.0f ? 32767 : (q < -32767.0f ? -32767 : lroundf(q))); }
// current value of a parameter as its source last delivered it (GP_INV when the sensor is invalid)
static int16_t graphNow(uint8_t p)
{
  const GDef &d = GDEF[p];
  switch (p) {
    case GP_RPM:   return isOk(VB_RPM) ? grQ(V.rpm, d.k) : GP_INV;
    case GP_SPEED: return speedValid() ? grQ(dispSpeed(), d.k) : GP_INV;
    case GP_TPS:   return isOk(VB_TPS) ? grQ(V.tps, d.k) : GP_INV;
    case GP_BRAKE: return isOk(VB_BF) ? grQ(V.brkF, d.k) : GP_INV;
    case GP_GLAT:  return isOk(VB_IMU) ? grQ(V.gLat, d.k) : GP_INV;
    case GP_GLONG: return isOk(VB_IMU) ? grQ(V.gLong, d.k) : GP_INV;
    case GP_GEAR:  return isOk(VB_GEAR) ? (int16_t)V.gear : GP_INV;
    case GP_DELTA: { LapView L; lapViewGet(L); return L.hasDelta ? grQ(L.deltaMs / 1000.0f, d.k) : GP_INV; }
    case GP_ECT:   return isOk(VB_ECT) ? grQ(V.ect, d.k) : GP_INV;
    case GP_VBAT:  return isOk(VB_VBAT) ? grQ(V.vbat, d.k) : GP_INV;
    case GP_BTFL:  return isOk(VB_BTFL) ? grQ(V.btFL, d.k) : GP_INV;
    case GP_BTFR:  return isOk(VB_BTFR) ? grQ(V.btFR, d.k) : GP_INV;
    case GP_RIDE:  return isOk(VB_RIDE) ? grQ(V.ride, d.k) : GP_INV;
    default:       return GP_INV;
  }
}
// one sample of every parameter of source s, stamped with the time the data arrived (logic task, gUiMtx held)
static inline bool graphPageOpen() { return uiPage == PG_GRAPH || uiPage == PG_ENGINE; }   // pages that draw traces
static uint32_t gGrSamples = 0;                                    // host: sample calls actually stored (cost check)
static void graphSample(uint8_t s, uint32_t tRx)
{
  // v8.2: recording runs ONLY while GRAPHS or ENGINE is open (user: nothing runs for a page you are not on).
  // Opening the page clears the history (uiGoPage), so the trace starts from that moment.
  if (!gGrOk || s >= GS_COUNT || !graphPageOpen() || gGrFrz.on) return;   // v8.3: frozen = paused
  gGrSamples++;
  GRing &r = gGr[s];
  if (r.count) {
    const int32_t dt = (int32_t)(tRx - r.lastMs);
    if (dt <= 0) return;                                           // same frame seen twice / clock went back
    const float d = dt > 2000 ? 2000.0f : (float)dt;               // a long gap (link lost) must not wreck the rate
    r.perMs = r.perMs > 0 ? r.perMs + (d - r.perMs) * 0.1f : d;
  }
  r.lastMs = tRx; r.t[r.head] = tRx;
  for (uint8_t p = 1; p < GP_COUNT; p++)
    if (GDEF[p].src == s) r.v[GDEF[p].slot * GP_N[s] + r.head] = graphNow(p);
  r.head = (r.head + 1) % GP_N[s]; if (r.count < GP_N[s]) r.count++;
}
// rate of a source as measured (0 = unknown / stale: nothing for 4 intervals + 300 ms)
static float graphHz(uint8_t s, uint32_t now)
{
  const GRing &r = gGr[s];
  if (!gGrOk || r.count < 2 || r.perMs <= 0) return 0;
  if (msSince(now, r.lastMs) > (uint32_t)(r.perMs * 4.0f) + 300u) return 0;
  return 1000.0f / r.perMs;
}
static void graphSimTick(uint32_t now)                             // SIM data: same rates as the real link
{
  static uint32_t tF = 0, tS = 0;
  if (!gGr[GS_FAST].count || (int32_t)(now - tF) >= 20) { tF = now; graphSample(GS_FAST, now); }
  if (!gGr[GS_SLOW].count || (int32_t)(now - tS) >= 200) { tS = now; graphSample(GS_SLOW, now); }
}
