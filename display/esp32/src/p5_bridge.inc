
// ===================== uart_bridge.cpp =====================
// ---- $UI line sniffer (runs in the RX task; NO display / UI calls here) ----
// A line is captured only if its '$' arrives while the binary parser is idle (between frames),
// so payload bytes (e.g. log files during Pit Sync) can never be mistaken for a command. Any
// non-printable byte (e.g. 0xAA SOF) aborts the line and is still handled by the binary parser.
QueueHandle_t gUiQ = nullptr;
volatile uint32_t gUiLines = 0, gUiBad = 0, gUiDrop = 0;   // single writer (RX task), 32-bit atomic
// NAV controller status, written only by the RX task, read by the UI loop (32-bit atomic each)
volatile uint32_t gNavHbMs = 0, gNavHbVal = 0, gNavHbCount = 0, gNavRaw = 0, gNavRawMs = 0, gNavFault = 0, gRxGapResets = 0;
// last nav lines for the on-screen monitor (copied under gMonMux)
struct MonLine { char txt[30]; uint8_t chk; };
static constexpr int MON_LINES = 3;
MonLine gMonLine[MON_LINES]; uint32_t gMonSeq = 0;
portMUX_TYPE gMonMux = portMUX_INITIALIZER_UNLOCKED;

static void monPush(const char *line, uint8_t chk)
{
  portENTER_CRITICAL(&gMonMux);
  MonLine &m = gMonLine[gMonSeq % MON_LINES];
  strncpy(m.txt, line, sizeof m.txt - 1); m.txt[sizeof m.txt - 1] = 0; m.chk = chk;
  gMonSeq++;
  portEXIT_CRITICAL(&gMonMux);
}

// Returns true when the line is a $UI line (out.key may be UK_BAD). `val` = full numeric value.
// out.chk = CHK_NONE / CHK_OK / CHK_ERR, or CHK_REJ when *HH is missing and UI_REQUIRE_CHECKSUM is 1.
static bool uiParseLine(char *s, UiCmd &out, long &val)
{
  out.key = UK_BAD; out.val = 0; out.chk = CHK_NONE; val = 0;
  if (strncmp(s, "$UI,", 4) != 0) return false;                         // other text: not ours
  char *star = strchr(s, '*');
  if (star) {                                                            // XOR over "UI,KEY,VAL"
    uint8_t cs = 0; for (char *q = s + 1; q < star; q++) cs ^= (uint8_t)*q;
    char *e; unsigned long v = strtoul(star + 1, &e, 16);
    const size_t hexLen = (size_t)(e - (star + 1));
    out.chk = (hexLen >= 1 && hexLen <= 2 && *e == 0 && v == cs) ? CHK_OK : CHK_ERR;
    *star = 0;
  } else if (UI_REQUIRE_CHECKSUM) {
    out.chk = CHK_REJ;
  }
  char *key = s + 4, *comma = strchr(key, ',');
  if (!comma) { if (out.chk != CHK_REJ) out.chk = CHK_ERR; return true; }
  *comma = 0;
  char *vs = comma + 1, *e; long v = strtol(vs, &e, 10);                 // accepts "+1" and "-1"
  if (e == vs || *e) { if (out.chk != CHK_REJ) out.chk = CHK_ERR; return true; }
  static const struct { const char *n; uint8_t k; } map[] = {
    {"UP", UK_UP}, {"DOWN", UK_DOWN}, {"LEFT", UK_LEFT}, {"RIGHT", UK_RIGHT},
    {"PUSH", UK_PUSH}, {"LPUSH", UK_LPUSH}, {"ENC", UK_ENC},
    {"HB", UK_HB}, {"RAW", UK_RAW}, {"FAULT", UK_FAULT}};
  for (const auto &m : map) {
    if (strcmp(key, m.n) != 0) continue;
    out.key = m.k; val = v;
    if (m.k == UK_ENC) { if (v > 8) v = 8; if (v < -8) v = -8; out.val = (int8_t)v; }
    else if (m.k < UK_HB) out.val = (int8_t)(v > 0 ? 1 : 0);
    return true;
  }
  out.key = UK_BAD; if (out.chk != CHK_REJ) out.chk = CHK_ERR;          // unknown key
  return true;
}

// ---- $TLM telemetry from the STM32 logger -> DisplayFramePkt (same path as binary frames) ----
// $TLM,<fix>,<sats>,<speed_kmh>,<lat>,<lon>,<alt_m>,<sd_mounted>,<sd_logging>,<records>
//      [,<hdop>,<utc_hhmmss>,<gps_hz>,<sd_err>]*HH      (checksum required; extra fields optional)
volatile uint32_t gTlmLines = 0, gTlmBad = 0;
namespace { void dispatch(uint8_t id, const uint8_t *d, uint16_t n, uint32_t now); }
static bool tlmChecksumOk(const char *s)
{
  const char *star = strrchr(s, '*'); if (!star) return false;
  uint8_t cs = 0; for (const char *q = s + 1; q < star; q++) cs ^= (uint8_t)*q;
  char *e; unsigned long v = strtoul(star + 1, &e, 16);
  return (e - (star + 1)) == 2 && *e == 0 && v == cs;
}
static void tlmHandle(char *s, uint32_t now)
{
  if (!tlmChecksumOk(s)) { gTlmBad = gTlmBad + 1; return; }
  *strrchr(s, '*') = 0;
  char *f[16]; int n = 0;
  for (char *p = s; p && n < 16; ) { f[n++] = p; p = strchr(p, ','); if (p) *p++ = 0; }
  if (n < 10) { gTlmBad = gTlmBad + 1; return; }               // "TLM" + 9 mandatory fields
  static uint32_t pkt = 0;
  const bool fix = atoi(f[1]) != 0, sdm = atoi(f[7]) != 0, sdl = atoi(f[8]) != 0;
  const int sats = atoi(f[2]); const int sdErr = n > 13 ? atoi(f[13]) : 0;
  DisplayFramePkt d; memset(&d, 0, sizeof d);
  d.gps.lat_1e7 = (int32_t)llround(strtod(f[4], nullptr) * 1e7);
  d.gps.lon_1e7 = (int32_t)llround(strtod(f[5], nullptr) * 1e7);
  d.gps.alt_dm = (int16_t)lround(strtod(f[6], nullptr) * 10.0);
  d.gps.speed_x10 = (uint16_t)lround(fmax(0.0, strtod(f[3], nullptr)) * 10.0);
  d.gps.sats = (uint8_t)(sats < 0 ? 0 : (sats > 99 ? 99 : sats));
  d.gps.fix_type = fix ? (d.gps.sats >= 4 ? 3 : 2) : 0;        // logger reports fix yes/no only
  if (n > 10) d.gps.hdop_x100 = (uint16_t)lround(fmax(0.0, strtod(f[10], nullptr)) * 100.0);
  if (n > 11) d.gps.utc_hhmmss = (uint32_t)strtoul(f[11], nullptr, 10);
  if (n > 12) d.gps.update_hz = (uint8_t)atoi(f[12]);
  d.gps.pkt_count = ++pkt;
  d.sd.rows_logged = d.sd.flush_count = (uint32_t)strtoul(f[9], nullptr, 10);
  d.sd.state = !sdm ? SDST_NO_CARD : (sdErr ? SDST_WRITE_ERR : (sdl ? SDST_LOGGING : SDST_READY));
  d.sd.fatfs_err = (uint8_t)sdErr;
  strncpy(d.sd.active_file, "datalog.csv", sizeof d.sd.active_file - 1);
  d.sys_flags = (fix ? FLAG_GPS_FIX : 0) | (sdm ? FLAG_SD_MOUNTED : 0) | (sdl ? FLAG_SD_LOGGING : 0);   // no DAQ: engine pages show "--"
  gTlmLines = gTlmLines + 1;
  dispatch(MSG_DISPLAY_FRAME, (const uint8_t *)&d, sizeof d, now);
}

// ---- $DIO / $DST diagnostics: parsed in the RX task, read anywhere via diagGet() (spinlock copy) ----
static BoardDiag gDiag;                                  // written only under gDiagMux
static portMUX_TYPE gDiagMux = portMUX_INITIALIZER_UNLOCKED;
void diagGet(BoardDiag &out) { portENTER_CRITICAL(&gDiagMux); out = gDiag; portEXIT_CRITICAL(&gDiagMux); }
static int diagFields(char *s, unsigned long *v, int maxv)          // "$XXX,a,b,c*HH" -> numbers, -1 = bad
{
  if (!tlmChecksumOk(s)) return -1;
  *strrchr(s, '*') = 0;
  int n = 0; char *p = strchr(s, ',');
  while (p && n < maxv) { char *e; v[n++] = strtoul(p + 1, &e, 10); if (e == p + 1) return -1; p = strchr(e, ','); }
  return n;
}
static void diagHandle(char *s, uint32_t now)
{
  unsigned long v[20]; const bool io = s[1] == 'D' && s[2] == 'I';
  const int n = diagFields(s, v, 20);
  BoardDiag &d = gDiag;
  if (io ? n != 13 : n != 16) { portENTER_CRITICAL(&gDiagMux); d.bad++; portEXIT_CRITICAL(&gDiagMux); return; }
  portENTER_CRITICAL(&gDiagMux);
  if (io) {
    d.keys = (uint8_t)v[0]; d.stuck = (uint8_t)v[1]; d.enc = (int32_t)(long)v[2]; d.gears = (uint8_t)v[3];
    d.brake_mv = (uint16_t)v[4]; d.thr_mv = (uint16_t)v[5]; d.ect_mv = (uint16_t)v[6];
    d.wheelR_hz = v[7]; d.wheelL_hz = v[8]; d.rpm_hz = v[9]; d.noise = (uint8_t)v[10];
    d.bat_mv = (uint16_t)v[11]; d.vdda_mv = (uint16_t)v[12]; d.dio_ms = now; d.dio_count++;
  } else {
    d.up_s = v[0]; d.reset = (uint8_t)v[1]; d.gps_Bps = v[2]; d.nmea_ok = v[3]; d.nmea_bad = v[4];
    d.sd_test = (uint8_t)v[5]; d.sd_err = (uint8_t)v[6]; d.sd_wr_ms = v[7]; d.sd_rd_ms = v[8]; d.sd_cap_mb = v[9];
    d.sd_worst_ms = v[10]; d.daq = (uint8_t)v[11]; d.rgb_mode = (uint8_t)v[12]; d.link_drop = v[13]; d.link_err = v[14];
    d.nav_events = v[15]; d.dst_ms = now; d.dst_count++;
  }
  portEXIT_CRITICAL(&gDiagMux);
}

static char sLine[160]; static uint8_t sLineN = 0; static bool sLineActive = false;   // RX task only
static void uiSniffReset() { sLineActive = false; }

static void uiSniff(uint8_t b, bool binIdle, uint32_t now)
{
  if (!sLineActive) {
    if (binIdle && b == '$') { sLineActive = true; sLineN = 0; sLine[sLineN++] = '$'; }
    return;
  }
  if (b == '\n' || b == '\r') {
    sLineActive = false; sLine[sLineN] = 0;
    if (strncmp(sLine, "$TLM,", 5) == 0) { tlmHandle(sLine, now); return; }
    if (strncmp(sLine, "$DIO,", 5) == 0 || strncmp(sLine, "$DST,", 5) == 0) { diagHandle(sLine, now); return; }
    char shown[sizeof sLine]; memcpy(shown, sLine, sLineN + 1);         // parser edits the buffer in place
    UiCmd c; long v;
    if (!uiParseLine(sLine, c, v)) return;
    const bool good = c.key != UK_BAD && (c.chk == CHK_OK || c.chk == CHK_NONE);
    if (good && c.key == UK_HB)  { gNavHbMs = now; gNavHbVal = (uint32_t)v; gNavHbCount = gNavHbCount + 1; return; }
    if (good && c.key == UK_RAW) { gNavRaw = (uint32_t)v; gNavRawMs = now; return; }
    if (good && c.key == UK_FAULT) { gNavFault = (uint32_t)v; monPush(shown, c.chk); return; }
    if (c.key == UK_HB || c.key == UK_RAW) { gUiBad = gUiBad + 1; return; }        // corrupted status line
    monPush(shown, c.chk);
    if (!good) { gUiBad = gUiBad + 1; }                                   // still queued: badge shows ERR
    else if (c.val == 0) return;                                          // ENC 0 / key release: no action
    else gUiLines = gUiLines + 1;
    if (!gUiQ || xQueueSend(gUiQ, &c, 0) != pdTRUE) gUiDrop = gUiDrop + 1;          // never block the RX task
    return;
  }
  if (b < 0x20 || b > 0x7E || sLineN >= sizeof(sLine) - 1) { sLineActive = false; return; }   // binary byte / overlong
  sLine[sLineN++] = (char)b;
}
namespace {
struct RespMsg { uint8_t id; uint16_t len; uint8_t data[PROTO_MAX_PAYLOAD]; };
struct Parser { uint8_t st = 0, id = 0; uint16_t len = 0, idx = 0, crc = 0, rxCrc = 0; uint8_t buf[PROTO_MAX_PAYLOAD]; };
enum { P_SOF1, P_SOF2, P_ID, P_LEN_LO, P_LEN_HI, P_PAYLOAD, P_CRC_LO, P_CRC_HI };

portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;
DisplayFramePkt gFrame; bool gHas = false; uint32_t gLastRx = 0, gSeq = 0, gCrcErr = 0, gPulseUntil = 0, gEvSeq = 0;
MedEvent gEv[MED_EVENT_COUNT]; uint8_t gEvHead = 0, gEvCnt = 0;
V7Store gStore;                                   // v7 frames, written under gMux by the RX task only
QueueHandle_t gRespQ = nullptr; SemaphoreHandle_t gTxMutex = nullptr;
volatile uint32_t gBaud = MED_UART_BAUD;

// The STM32 frame.c accepts a frame only if its id is known and the length is plausible: do the same,
// so a corrupted length byte can never make the parser swallow kilobytes of following traffic.
bool lenOk(uint8_t id, uint16_t n)
{
  switch (id) {
    case MSG_DISPLAY_FRAME: return n == sizeof(DisplayFramePkt);
    case MSG_SYS_EVENT:     return n == sizeof(SysEventPkt);
    case MSG_VEH_FAST:      return n == sizeof(VehFastPkt);
    case MSG_TIMING:        return n == sizeof(TimingPkt);
    case MSG_PERF:          return n == sizeof(PerfPkt);
    case MSG_VEH_SLOW:      return n == sizeof(VehSlowPkt);
    case MSG_TRACK:         return n == sizeof(TrackPkt);
    case MSG_DAQ_DIAG:      return n == sizeof(DaqDiagPkt);
    case MSG_ESP_CMD_ACK:   return n == sizeof(EspCmdAckPkt);
    case MSG_SYNC_ACK: case MSG_SYNC_PING: return n <= 32;
    case MSG_FILE_LIST_ENTRY: return n == sizeof(FileListEntryPkt);
    case MSG_FILE_OPEN_RESP:  return n == sizeof(FileOpenRespPkt);
    case MSG_FILE_CHUNK_RESP: return n >= sizeof(FileChunkRespHdr) && n <= sizeof(FileChunkRespHdr) + FILE_CHUNK_SIZE;
    default: return false;
  }
}

bool parserFeed(Parser &p, uint8_t b, bool &crcBad)
{
  switch (p.st) {
    case P_SOF1: if (b == PROTO_SOF1) p.st = P_SOF2; break;
    case P_SOF2: if (b == PROTO_SOF2) p.st = P_ID; else if (b != PROTO_SOF1) p.st = P_SOF1; break;
    case P_ID: p.id = b; p.crc = crc16_update(0xFFFF, b); p.st = P_LEN_LO; break;
    case P_LEN_LO: p.len = b; p.crc = crc16_update(p.crc, b); p.st = P_LEN_HI; break;
    case P_LEN_HI:
      p.len |= (uint16_t)b << 8; p.crc = crc16_update(p.crc, b); p.idx = 0;
      if (p.len > PROTO_MAX_PAYLOAD || !lenOk(p.id, p.len)) {
        // v7.3: false start ("AA 55" inside noise or a cut frame). The 3 header bytes may contain the REAL
        // start: rescan them (same as the STM32 frame.c), otherwise a real frame right behind it is lost.
        const uint8_t h[3] = {p.id, (uint8_t)(p.len & 0xFF), b};
        p.st = P_SOF1; bool dummy = false;
        for (int i = 0; i < 3; i++) (void)parserFeed(p, h[i], dummy);
      } else p.st = p.len ? P_PAYLOAD : P_CRC_LO;
      break;
    case P_PAYLOAD: p.buf[p.idx++] = b; p.crc = crc16_update(p.crc, b); if (p.idx >= p.len) p.st = P_CRC_LO; break;
    case P_CRC_LO: p.rxCrc = b; p.st = P_CRC_HI; break;
    case P_CRC_HI: p.rxCrc |= (uint16_t)b << 8; p.st = P_SOF1; if (p.rxCrc == p.crc) return true; crcBad = true; break;
  }
  return false;
}

void dispatch(uint8_t id, const uint8_t *d, uint16_t n, uint32_t now)
{
  switch (id) {
    case MSG_DISPLAY_FRAME: {
      DisplayFramePkt f; memcpy(&f, d, sizeof f);
      portENTER_CRITICAL(&gMux);
      if (gHas && f.sd.flush_count != gFrame.sd.flush_count) gPulseUntil = now + MED_FLUSH_PULSE_MS;
      gFrame = f; gHas = true; gLastRx = now; gSeq++;
      portEXIT_CRITICAL(&gMux);
      break; }
    case MSG_SYS_EVENT: {
      SysEventPkt e; memcpy(&e, d, sizeof e);
      portENTER_CRITICAL(&gMux);
      MedEvent &m = gEv[gEvHead]; m.ts_ms = e.timestamp_ms; m.source = e.source; m.severity = e.severity;
      memcpy(m.msg, e.message, 48); m.msg[48] = 0;
      gEvHead = (gEvHead + 1) % MED_EVENT_COUNT; if (gEvCnt < MED_EVENT_COUNT) gEvCnt++; gEvSeq++;
      portEXIT_CRITICAL(&gMux);
      break; }
    case MSG_VEH_FAST: portENTER_CRITICAL(&gMux); memcpy(&gStore.fast, d, n); gStore.fastMs = now; gStore.fastCnt++; portEXIT_CRITICAL(&gMux); break;
    case MSG_TIMING:   portENTER_CRITICAL(&gMux); memcpy(&gStore.tim, d, n);  gStore.timMs = now;  gStore.timCnt++;  portEXIT_CRITICAL(&gMux); break;
    case MSG_VEH_SLOW: portENTER_CRITICAL(&gMux); memcpy(&gStore.slow, d, n); gStore.slowMs = now; gStore.slowCnt++; portEXIT_CRITICAL(&gMux); break;
    case MSG_TRACK:    portENTER_CRITICAL(&gMux); memcpy(&gStore.trk, d, n);  gStore.trkMs = now;  gStore.trkCnt++;  portEXIT_CRITICAL(&gMux); break;
    case MSG_DAQ_DIAG: portENTER_CRITICAL(&gMux); memcpy(&gStore.daq, d, n);  gStore.daqMs = now;  gStore.daqCnt++;  portEXIT_CRITICAL(&gMux); break;
    case MSG_ESP_CMD_ACK: portENTER_CRITICAL(&gMux); memcpy(&gStore.ack, d, n); gStore.ackMs = now; gStore.ackCnt++; portEXIT_CRITICAL(&gMux); break;
    case MSG_PERF: {
      if (d[0] != PERF_ACCEL && d[0] != PERF_BRAKE) break;
      portENTER_CRITICAL(&gMux);
      if (d[0] == PERF_ACCEL) { memcpy(&gStore.acc, d, n); gStore.accCnt++; } else { memcpy(&gStore.brk, d, n); gStore.brkCnt++; }
      portEXIT_CRITICAL(&gMux);
      break; }
    case MSG_SYNC_ACK: case MSG_SYNC_PING: case MSG_FILE_LIST_ENTRY: case MSG_FILE_OPEN_RESP: case MSG_FILE_CHUNK_RESP: {
      static RespMsg r; r.id = id; r.len = n; memcpy(r.data, d, n);
      if (gRespQ) xQueueSend(gRespQ, &r, 0);        // dropped if nobody waits (pit task is the only consumer)
      break; }
    default: break;
  }
}

Parser gParser;
uint32_t gRxLastMs = 0;
void rxBytes(const uint8_t *tmp, int n, uint32_t now)
{
  Parser &p = gParser;
  // Frames and lines are each sent in one burst. Silence before this data means anything half-received
  // is junk (noise SOF, cut line): drop it instead of letting it swallow the following bytes.
  if ((uint32_t)(now - gRxLastMs) > MED_FRAME_GAP_MS) {
    if (p.st != P_SOF1) { p.st = P_SOF1; gRxGapResets = gRxGapResets + 1; }
    uiSniffReset();
  }
  gRxLastMs = now;
  for (int i = 0; i < n; i++) {
    bool bad = false;
    const bool binIdle = (p.st == P_SOF1);          // sampled BEFORE this byte: between binary frames
    if (parserFeed(p, tmp[i], bad)) dispatch(p.id, p.buf, p.len, now);
    uiSniff(tmp[i], binIdle, now);
    if (bad) { portENTER_CRITICAL(&gMux); gCrcErr++; portEXIT_CRITICAL(&gMux); }
  }
}

void rxTask(void *)
{
  static uint8_t tmp[256];
  for (;;) {
    int n = Serial1.available();
    if (n <= 0) { vTaskDelay(1); continue; }
    n = Serial1.readBytes(tmp, n > (int)sizeof tmp ? (int)sizeof tmp : n);
    if (n > 0) rxBytes(tmp, n, millis());
  }
}
}  // namespace

void uartBridgeStart()
{
  gRespQ = xQueueCreate(2, sizeof(RespMsg)); gTxMutex = xSemaphoreCreateMutex();
  Serial1.setRxBufferSize(MED_UART_RX_BUF);
  Serial1.begin(MED_UART_BAUD, SERIAL_8N1, MED_UART_RX_PIN, MED_UART_TX_PIN);
  gBaud = MED_UART_BAUD;
  // core 1, priority 3: above logic/touch, away from Wi-Fi and the SPI flush task on core 0
  xTaskCreatePinnedToCore(rxTask, "uartrx", 4096, nullptr, 3, nullptr, 1);
}

// PIT SYNC fast mode: change the link rate. Called only by the pit task, after the STM32 ACKed the
// new rate (it switches right after sending the ACK), or to fall back to MED_UART_BAUD.
void uartSetBaud(uint32_t baud)
{
  if (!gTxMutex || xSemaphoreTake(gTxMutex, pdMS_TO_TICKS(100)) != pdTRUE) return;
  Serial1.flush();                                  // let the last request leave at the old rate
#ifndef HOST_PREVIEW
  Serial1.updateBaudRate(baud);
#endif
  gBaud = baud;
  xSemaphoreGive(gTxMutex);
}
uint32_t uartBaud() { return gBaud; }

void medGetSnapshot(void *out)
{
  if (!out) return;
  MedSnapshot &o = *static_cast<MedSnapshot *>(out);
  portENTER_CRITICAL(&gMux);
  o.frame = gFrame; o.hasFrame = gHas; o.lastRxMs = gLastRx; o.frameSeq = gSeq; o.espCrcErr = gCrcErr;
  o.flushPulseUntilMs = gPulseUntil; o.eventCount = gEvCnt; o.eventSeq = gEvSeq;
  for (int i = 0; i < gEvCnt; i++) o.events[i] = gEv[(gEvHead + MED_EVENT_COUNT - 1 - i) % MED_EVENT_COUNT];
  portEXIT_CRITICAL(&gMux);
}
bool medGetFrame(void *out, uint32_t *lr, uint32_t *seq)
{
  if (!out) return false;
  DisplayFramePkt &o = *static_cast<DisplayFramePkt *>(out);
  portENTER_CRITICAL(&gMux);
  o = gFrame; bool h = gHas; if (lr) *lr = gLastRx; if (seq) *seq = gSeq;
  portEXIT_CRITICAL(&gMux);
  return h;
}
void v7Get(V7Store &out) { portENTER_CRITICAL(&gMux); out = gStore; portEXIT_CRITICAL(&gMux); }

bool uartBridgeSend(uint8_t id, const void *payload, uint16_t len)
{
  if (len > PROTO_MAX_PAYLOAD || !gTxMutex || xSemaphoreTake(gTxMutex, pdMS_TO_TICKS(50)) != pdTRUE) return false;
  uint8_t hdr[5] = {PROTO_SOF1, PROTO_SOF2, id, (uint8_t)(len & 0xFF), (uint8_t)(len >> 8)};
  uint16_t crc = crc16_ccitt(hdr + 2, 3);
  if (len) crc = crc16_ccitt((const uint8_t *)payload, len, crc);
  uint8_t tail[2] = {(uint8_t)(crc & 0xFF), (uint8_t)(crc >> 8)};
  Serial1.write(hdr, 5); if (len) Serial1.write((const uint8_t *)payload, len); Serial1.write(tail, 2);
  xSemaphoreGive(gTxMutex);
  return true;
}
void uartBridgeFlushResponses() { if (gRespQ) xQueueReset(gRespQ); }

bool uartSendLine(const char *body)
{
  char line[48]; uint8_t cs = 0;
  for (const char *q = body; *q; q++) cs ^= (uint8_t)*q;
  int n = snprintf(line, sizeof line, "$%s*%02X\r\n", body, cs);
  if (n <= 0 || n >= (int)sizeof line || !gTxMutex || xSemaphoreTake(gTxMutex, pdMS_TO_TICKS(50)) != pdTRUE) return false;
  Serial1.write((const uint8_t *)line, (size_t)n);
  xSemaphoreGive(gTxMutex);
  return true;
}

// v7 command to the display STM32 (answered by ESP_CMD_ACK with the same seq)
static uint16_t gCmdSeq = 0; static uint16_t gCmdSentSeq = 0; static uint8_t gCmdSentCmd = 0; static uint32_t gCmdSentMs = 0;
bool espCmd(uint8_t cmd, uint8_t arg8, int32_t arg32)
{
  EspCmdPkt c = {++gCmdSeq, cmd, arg8, arg32};
  const bool ok = uartBridgeSend(MSG_ESP_CMD, &c, sizeof c);
  if (ok) { gCmdSentSeq = c.seq; gCmdSentCmd = cmd; gCmdSentMs = millis(); }
  return ok;
}

bool uartBridgeAwait(uint8_t expectId, void *buf, uint16_t cap, uint16_t *outLen, uint32_t timeoutMs)
{
  static RespMsg r;                                 // single consumer: pit task
  const uint32_t t0 = millis();
  for (;;) {
    const int32_t left = (int32_t)(timeoutMs - (millis() - t0));
    if (left <= 0) return false;
    if (xQueueReceive(gRespQ, &r, pdMS_TO_TICKS(left)) != pdTRUE) return false;
    if (r.id != expectId) continue;
    const uint16_t n = r.len < cap ? r.len : cap;
    if (buf && n) memcpy(buf, r.data, n);
    if (outLen) *outLen = r.len;
    return true;
  }
}

// ===================== med_bind: link data -> V (logic task, gUiMtx held) =====================
// v7 STM32 (VEH_FAST fresh): every engine/chassis value comes from VEH_FAST / VEH_SLOW, each with its
// own validity (INV_* sentinels and VF_DAQ_OK). v6 STM32: DisplayFramePkt built from $TLM (GPS + SD).

void medApplyToVehicle()
{
  static uint32_t lastSeq = 0xFFFFFFFF, lastFast = 0, lastSlow = 0, lastTrk = 0; static bool wasLost = true;
  static uint8_t trkSeq = 0xFF;
  if (simEnabled) { gV7Live = false; return; }
  const uint32_t now = millis();
  v7Get(gV7);
  gV7Live = gV7.fastCnt && msSince(now, gV7.fastMs) <= V7_TIMEOUT_MS;
  gV7Timing = gV7Live && gV7.timCnt;
  gV7Perf = gV7.accCnt || gV7.brkCnt;

  if (gV7Live) {
    wasLost = false;
    if (gV7.fastCnt != lastFast) {
      lastFast = gV7.fastCnt;
      const VehFastPkt &f = gV7.fast; uint32_t v = V.valid & (VB_VBAT | VB_ECT | VB_BTFL | VB_BTFR | VB_RIDE);
      // v7.3: EVERY field is checked against its INVALID sentinel (the STM32 sends INV_U16 for a sensor the
      // DAQ marks invalid even while the DAQ link is up). Before, INV showed as 65535 rpm / 655 km/h / 32 g.
      if (f.speed_x100 != INV_U16) { V.spdF = f.speed_x100 / 100.0f; v |= VB_SPD; }
      if (f.flags & VF_DAQ_OK) {
        if (f.rpm != INV_U16)       { V.rpm = f.rpm; v |= VB_RPM; }
        if (f.tps_x10 != INV_U16)   { V.tps = f.tps_x10 / 10.0f; v |= VB_TPS; }
        if (f.bps_f_kpa != INV_U16) { V.brkF = f.bps_f_kpa / 100.0f; v |= VB_BF; }
        if (f.bps_r_kpa != INV_U16) { V.brkR = f.bps_r_kpa / 100.0f; v |= VB_BR; }
        if (f.ax_mg != INV_I16 && f.ay_mg != INV_I16) {
          V.gLong = f.ax_mg / 1000.0f; V.gLat = -f.ay_mg / 1000.0f;   // ISO 8855 +y = left -> show right turn +
          v |= VB_IMU;
        }
        if (f.brake_bias_x10 != INV_U16) { V.bias = f.brake_bias_x10 / 10.0f; v |= VB_BIAS; }
      }
      if (f.gear != 0xFF) { V.gear = f.gear; v |= VB_GEAR; }
      V.fix = f.flags & VF_GPS_FIX; V.sdLog = f.flags & VF_LOGGING;
      V.valid = v; dataSeq++;
      graphSample(GS_FAST, gV7.fastMs);                           // v8.2: graph history at the 50 Hz frame rate
    }
    if (gV7.slowCnt != lastSlow) {
      lastSlow = gV7.slowCnt;
      const VehSlowPkt &s = gV7.slow; uint32_t v = V.valid & ~(VB_VBAT | VB_ECT | VB_BTFL | VB_BTFR | VB_RIDE);
      if (s.ect_c_x10 != INV_I16) { V.ect = s.ect_c_x10 / 10.0f; v |= VB_ECT; }
      if (s.bat_mv != INV_U16) { V.vbat = s.bat_mv / 1000.0f; v |= VB_VBAT; }
      if (s.temp_c_x10[0] != INV_I16) { V.btFL = s.temp_c_x10[0] / 10.0f; v |= VB_BTFL; }
      if (s.temp_c_x10[1] != INV_I16) { V.btFR = s.temp_c_x10[1] / 10.0f; v |= VB_BTFR; }
      if (s.ride_mm[0] != INV_U16) { V.ride = s.ride_mm[1] != INV_U16 ? (s.ride_mm[0] + s.ride_mm[1]) * 0.5f : s.ride_mm[0]; v |= VB_RIDE; }
      if (s.lat_e7 != INV_I32 && s.lon_e7 != INV_I32) { V.lat = s.lat_e7 / 1e7; V.lon = s.lon_e7 / 1e7; }
      V.sats = s.sats == 0xFF ? 0 : s.sats; V.fix = s.gps_fix >= 2 && s.gps_fix != 0xFF;
      V.hacc = s.hacc_dm == INV_U16 ? 0 : s.hacc_dm / 10.0f; V.gpsHz = s.gps_rate_x10 == 0xFF ? 0 : s.gps_rate_x10 / 10.0f;
      V.sdOk = s.sd_state >= SDST_READY && s.sd_state <= SDST_SYNCING; V.sdLog = s.sd_state == SDST_LOGGING; V.rows = s.rows;
      V.valid = v; dataSeq++;
      graphSample(GS_SLOW, gV7.slowMs);                           // v8.2: graph history at the 5 Hz frame rate
    }
    if (gV7.trkCnt != lastTrk) {
      lastTrk = gV7.trkCnt; const TrackPkt &t = gV7.trk;
      if (!gTrackFromV7 || t.track_seq != trkSeq) { trackClear(); trkSeq = t.track_seq; gTrackFromV7 = true; }
      if (t.valid) trackAdd(t.x_dm / 10.0f, t.y_dm / 10.0f);
      trSf = t.sf_x_dm != INV_I32; if (trSf) { trSfX = t.sf_x_dm / 10.0f; trSfY = t.sf_y_dm / 10.0f; }
    }
    return;
  }
  if (gTrackFromV7) { gTrackFromV7 = false; trackClear(); }

  // ---- v6 path: DisplayFramePkt (binary or $TLM) ----
  DisplayFramePkt f; uint32_t lastRx, seq; const bool have = medGetFrame(&f, &lastRx, &seq);
  const bool link = have && msSince(now, lastRx) <= MED_TIMEOUT_MS;
  if (!link) { if (!wasLost) { V.valid = 0; V.fix = false; V.sdOk = false; V.sdLog = false; dataSeq++; wasLost = true; } return; }
  wasLost = false;
  if (seq == lastSeq) return;
  lastSeq = seq;
  uint32_t v = 0;
  if (f.sys_flags & FLAG_DAQ_ONLINE) {
    V.rpm = f.daq.rpm; V.tps = f.daq.tps_x10 * 0.1f; V.brkF = f.daq.bps_x10 * 0.1f; V.brkR = 0;
    V.gear = f.daq.gear; V.vbat = f.daq.batt_mv * 0.001f; V.ect = f.daq.coolant_c_x10 * 0.1f;
    V.wFL = V.wFR = f.daq.wheel_speed_x10 * 0.1f;
    V.gLong = f.daq.accel_x_mg * 0.001f; V.gLat = f.daq.accel_y_mg * 0.001f;
    v = VB_RPM | VB_TPS | VB_BF | VB_GEAR | VB_VBAT | VB_ECT | VB_WFL | VB_WFR | VB_IMU;
  }
  V.fix = f.gps.fix_type >= 2; V.sats = f.gps.sats; V.spd = f.gps.speed_x10 * 0.1f; V.alt = f.gps.alt_dm * 0.1f;
  V.lat = f.gps.lat_1e7 / 1e7; V.lon = f.gps.lon_1e7 / 1e7; V.gpsHz = f.gps.update_hz; V.hacc = 0;
  V.sdOk = (f.sys_flags & FLAG_SD_MOUNTED) != 0; V.sdLog = (f.sys_flags & FLAG_SD_LOGGING) != 0; V.rows = f.sd.rows_logged;
  V.valid = v; dataSeq++;
  // v8.2: v6 frames carry everything at one rate; slow channels are decimated to <= 10 Hz (ring length)
  graphSample(GS_FAST, lastRx);
  if (!gGr[GS_SLOW].count || msSince(lastRx, gGr[GS_SLOW].lastMs) >= 95) graphSample(GS_SLOW, lastRx);
}
