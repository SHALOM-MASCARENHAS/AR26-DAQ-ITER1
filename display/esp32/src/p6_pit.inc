
// =====================================================================================
// ===================== PIT SYNC: Wi-Fi AP + HTTP file server (v7 fast link) ==========
// =====================================================================================
// Flow (pit task, core 0; the UI never blocks on any of this):
//  1. SYNC_ENTER {baud}  ->  STM32 parks the logger, answers SYNC_ACK {baud} at the OLD rate, switches.
//  2. ESP switches too and sends SYNC_PING; the STM32 echoes it. No echo within ~1.2 s -> ESP goes back
//     to MED_UART_BAUD; the STM32 does the same 1.5 s after its switch; ENTER is repeated without a
//     rate (plain ACK) and the transfer runs at the normal rate. A bad cable can cost speed, never data.
//  3. Wi-Fi AP + WebServer: GET /api/files (JSON list), GET /api/download?file=NAME (Range: bytes=N- for
//     resume -> 206), GET /api/info. Each 4 KB chunk is requested by sequence number (stateless on the
//     STM32: offset = seq * 4096) and retried 4x; CRC-bad frames are dropped and simply time out.
//  4. EXIT (button or the STM32 idle timeout): server + AP off, SYNC_EXIT, link back to MED_UART_BAUD.
static constexpr uint8_t BRT_MIN = 10, BRT_MAX = 100, BRT_STEP = 5, BRT_DEFAULT = 80;
// defaults: 80 % backlight, shift 10500, LEDs from 6000, coolant 110 C, battery 11.5 V, brake temp 350 C,
// alerts on, bench monitor off, fast PIT link on
static const Cfg CFG_DEFAULT = {BRT_DEFAULT, (uint16_t)SHIFT_RPM, (uint16_t)RPM_LED_START, 110, 115, (uint16_t)BT_RED, true, false, true, SLS_SPORT, 0, TH_APEX, DIAL_RING,
                                {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_OFF}, 1, 0, 1};   // v8.2 graphs: 4 traces, 20 s, ROLL; v8.3 prediction on
static Cfg cfg = CFG_DEFAULT;                           // settings (NVS section below)
#ifndef HOST_PREVIEW
namespace {
enum : uint8_t { REQ_NONE, REQ_ENTER, REQ_EXIT };
volatile PitState gPitState = PIT_IDLE; volatile uint8_t gReq = REQ_NONE; volatile uint8_t gClients = 0;
PitXfer gXfer{}; portMUX_TYPE gPitMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t gPitFiles = 0, gPitBytes = 0;
WebServer gServer(80); bool gRoutes = false;

void xferSet(const PitXfer &x) { portENTER_CRITICAL(&gPitMux); gXfer = x; portEXIT_CRITICAL(&gPitMux); }

// v7.4: files of the DAQ board's SD card are listed by the STM32 as "D-<name>" (see stm32 Lib/pitsrv.h)
bool isDaqName(const char *n) { return n[0] == 'D' && n[1] == '-'; }

bool nameOk(const String &n)
{
  if (n.length() == 0 || n.length() > 15 || n.indexOf("..") >= 0) return false;
  for (size_t i = 0; i < n.length(); i++) { char c = n[i]; if (!(isalnum(c) || c == '.' || c == '_' || c == '-')) return false; }
  return true;
}
// time for `bytes` on the wire at the current rate, x2 + SD margin
uint32_t wireMs(uint32_t bytes) { return 250u + (uint32_t)((uint64_t)bytes * 10u * 2000u / uartBaud()); }

void hInfo()
{
  char js[160];
  snprintf(js, sizeof js, "{\"fw\":\"display-esp v7.4\",\"baud\":%lu,\"chunk\":%u,\"range\":true,\"daq_prefix\":\"D-\"}", (unsigned long)uartBaud(), (unsigned)FILE_CHUNK_SIZE);
  gServer.send(200, "application/json", js);
}

void hFiles()
{
  uartBridgeFlushResponses(); uartBridgeSend(MSG_FILE_LIST_REQ, nullptr, 0);
  String js = "["; FileListEntryPkt e; uint16_t n; int cnt = 0;
  for (;;) {
    // v7.4: the STM32 first fetches the DAQ card's list over the DAQ link (up to 2 x 2 s) before entry 0
    if (!uartBridgeAwait(MSG_FILE_LIST_ENTRY, &e, sizeof e, &n, cnt ? wireMs(64) : 4500) || n < sizeof e) {
      gServer.send(504, "application/json", "{\"error\":\"logger timeout\"}"); return; }
    if (e.total == 0) break;
    char nm[17]; memcpy(nm, e.name, 16); nm[16] = 0;
    for (char *c = nm; *c; c++) if (*c == '"' || *c == '\\') *c = '_';
    if (cnt++) js += ',';
    // v7.4: "src" says which card (additive field: old app code that reads only name/size keeps working)
    js += "{\"name\":\""; js += nm; js += "\",\"size\":"; js += String((unsigned long)e.size);
    js += isDaqName(nm) ? ",\"src\":\"daq\"}" : ",\"src\":\"display\"}";
    if ((uint16_t)(e.index + 1) >= e.total) break;
  }
  js += "]"; gServer.send(200, "application/json", js);
}

bool fetchChunk(uint32_t seq, uint8_t *out, uint16_t &len, bool &eof, bool daq)
{
  static uint8_t rb[sizeof(FileChunkRespHdr) + FILE_CHUNK_SIZE];
  for (int attempt = 0; attempt < 4; attempt++) {              // first try + 3 retries, same seq
    FileChunkReqPkt rq{seq, FILE_CHUNK_SIZE};
    uartBridgeFlushResponses(); uartBridgeSend(MSG_FILE_CHUNK_REQ, &rq, sizeof rq);
    uint16_t n = 0;
    // DAQ card: the STM32 pulls the 4 KB over the 500 kbaud DAQ link first (~120 ms, gives up at 1 s)
    if (!uartBridgeAwait(MSG_FILE_CHUNK_RESP, rb, sizeof rb, &n, daq ? 1500 : wireMs(FILE_CHUNK_SIZE + 16))) continue;
    if (n < sizeof(FileChunkRespHdr)) continue;
    FileChunkRespHdr h; memcpy(&h, rb, sizeof h);
    if (h.seq != seq || h.status > 1 || h.len > FILE_CHUNK_SIZE || n < sizeof h + h.len) continue;
    memcpy(out, rb + sizeof h, h.len); len = h.len; eof = (h.status == 1) || h.len < FILE_CHUNK_SIZE;
    return true;
  }
  return false;
}

void hDownload()
{
  String name = gServer.arg("file");
  if (!nameOk(name)) { gServer.send(400, "text/plain", "bad file"); return; }
  const bool daqFile = isDaqName(name.c_str());
  FileOpenReqPkt rq{}; memcpy(rq.name, name.c_str(), name.length());
  FileOpenRespPkt rs; uint16_t n = 0;
  uartBridgeFlushResponses(); uartBridgeSend(MSG_FILE_OPEN_REQ, &rq, sizeof rq);
  if (!uartBridgeAwait(MSG_FILE_OPEN_RESP, &rs, sizeof rs, &n, 1500) || n < sizeof rs) { gServer.send(504, "text/plain", "logger timeout"); return; }
  if (rs.status != 0) { gServer.send(404, "text/plain", "open failed"); return; }

  uint32_t start = 0;                                          // "Range: bytes=N-" (resume), anything else = whole file
  const String rg = gServer.header("Range");
  if (rg.startsWith("bytes=")) { const long v = rg.substring(6).toInt(); if (v > 0 && (uint32_t)v < rs.size) start = (uint32_t)v; }
  const uint32_t len = rs.size - start;

  PitXfer x{}; x.active = true; x.total = len; strncpy(x.name, name.c_str(), 15); xferSet(x);
  gServer.setContentLength(len);
  gServer.sendHeader("Content-Disposition", "attachment; filename=" + name);
  gServer.sendHeader("Accept-Ranges", "bytes");
  gServer.sendHeader("Connection", "close");
  if (start) {
    gServer.sendHeader("Content-Range", "bytes " + String((unsigned long)start) + "-" + String((unsigned long)(rs.size - 1)) + "/" + String((unsigned long)rs.size));
    gServer.send(206, "text/csv", "");
  } else gServer.send(200, "text/csv", "");

  static uint8_t buf[FILE_CHUNK_SIZE];
  uint32_t seq = start / FILE_CHUNK_SIZE, skip = start % FILE_CHUNK_SIZE, sent = 0, tLast = millis(), bLast = 0;
  while (sent < len) {
    if (gReq == REQ_EXIT || !gServer.client().connected()) break;
    uint16_t cl = 0; bool eof = false;
    if (!fetchChunk(seq, buf, cl, eof, daqFile)) break;
    uint16_t off = 0;
    if (skip) { off = (uint16_t)(skip < cl ? skip : cl); skip = 0; }
    uint32_t take = (uint32_t)(cl - off); if (take > len - sent) take = len - sent;
    if (take) { gServer.sendContent((const char *)buf + off, take); if (!gServer.client().connected()) break; }
    sent += take; seq++;
    const uint32_t now = millis();
    if (now - tLast >= 500) { x.kbps = (sent - bLast) / 1024.0f / ((now - tLast) / 1000.0f); tLast = now; bLast = sent; }
    x.done = sent; xferSet(x);
    if (eof) break;
  }
  uartBridgeSend(MSG_FILE_CLOSE_REQ, nullptr, 0);
  if (sent < len) gServer.client().stop();                     // incomplete -> client sees a short download, can resume
  else { gPitFiles = gPitFiles + 1; }
  gPitBytes = gPitBytes + sent;
  x.active = false; x.kbps = 0; xferSet(x);
}

// SYNC_ENTER with an optional rate. true = ACKed; *ackBaud = rate in the ACK (0 = plain ACK)
bool enterOnce(uint32_t want, uint32_t *ackBaud)
{
  SyncBaudPkt b{want}; SyncBaudPkt a{0}; uint16_t n = 0;
  uartBridgeFlushResponses();
  uartBridgeSend(MSG_SYNC_ENTER, want ? &b : nullptr, want ? sizeof b : 0);
  if (!uartBridgeAwait(MSG_SYNC_ACK, &a, sizeof a, &n, 800)) return false;
  *ackBaud = n >= sizeof a ? a.baud : 0;
  return true;
}
bool pingOk()
{
  static const uint8_t P[4] = {'P', 'I', 'N', 'G'}; uint8_t r[8]; uint16_t n = 0;
  for (int i = 0; i < 4; i++) {                                // ~1.2 s total, inside the STM32 1.5 s window
    uartBridgeFlushResponses(); uartBridgeSend(MSG_SYNC_PING, P, sizeof P);
    if (uartBridgeAwait(MSG_SYNC_PING, r, sizeof r, &n, 300) && n == sizeof P && !memcmp(r, P, sizeof P)) return true;
  }
  return false;
}

// Back to the normal rate and re-enter without a rate change. The STM32 drops a fast rate 1.5 s after
// switching if it never heard us, or ESP_FAST_LINK_LOST_MS (5 s) after the last good frame if it did
// hear us (only our side failed): retry plain ENTER for up to ~8 s so both cases meet at 115200.
bool fallBackPlain()
{
  uartSetBaud(MED_UART_BAUD);
  vTaskDelay(pdMS_TO_TICKS(1700));
  uint32_t ab = 0;
  for (int i = 0; i < 8; i++) if (enterOnce(0, &ab)) return true;   // 800 ms each
  return false;
}

void doEnter()
{
  gPitState = PIT_ENTERING; bool ack = false; uint32_t ab = 0;
  const uint32_t want = cfg.fastSync ? (uint32_t)PIT_FAST_BAUD : 0;
  for (int i = 0; i < 3 && !ack; i++) ack = enterOnce(want, &ab);
  if (!ack) { gPitState = PIT_ERROR; return; }
  if (want && ab == want) {
    vTaskDelay(pdMS_TO_TICKS(5));                              // STM32 switches right after its ACK
    uartSetBaud(want);
    vTaskDelay(pdMS_TO_TICKS(20));
    if (!pingOk() && !fallBackPlain()) { gPitState = PIT_ERROR; return; }   // fast link unusable: both sides fall back
  }
  IPAddress ip(192, 168, 4, 1), mask(255, 255, 255, 0);
  WiFi.mode(WIFI_AP); WiFi.softAPConfig(ip, ip, mask);
  if (!WiFi.softAP(PIT_SSID, PIT_PASS, 1, 0, 2)) {
    WiFi.mode(WIFI_OFF); uartBridgeSend(MSG_SYNC_EXIT, nullptr, 0); uartSetBaud(MED_UART_BAUD); gPitState = PIT_ERROR; return;
  }
  if (!gRoutes) {
    static const char *HDRS[] = {"Range"};
    gServer.collectHeaders(HDRS, 1);
    gServer.on("/api/files", HTTP_GET, hFiles); gServer.on("/api/download", HTTP_GET, hDownload); gServer.on("/api/info", HTTP_GET, hInfo);
    gRoutes = true;
  }
  gServer.begin(); gPitFiles = 0; gPitBytes = 0; gPitState = PIT_ACTIVE;
}

void doExit()
{
  gPitState = PIT_EXITING; gServer.stop(); WiFi.softAPdisconnect(true); WiFi.mode(WIFI_OFF);
  uartBridgeSend(MSG_SYNC_EXIT, nullptr, 0);
  vTaskDelay(pdMS_TO_TICKS(10));
  uartSetBaud(MED_UART_BAUD);                                  // STM32 switches back when it handles EXIT
  PitXfer z{}; xferSet(z); gClients = 0; gPitState = PIT_IDLE;
}

void pitTask(void *)
{
  for (;;) {
    const uint8_t req = gReq;
    if (gPitState == PIT_ACTIVE) {
      if (req == REQ_EXIT) { gReq = REQ_NONE; doExit(); continue; }
      gServer.handleClient(); gClients = WiFi.softAPgetStationNum();
      // v7.3 keepalive at the fast rate: proves the link both ways once a second (the STM32 drops the fast
      // rate after 5 s without a good frame). 3 misses in a row -> both sides back to the normal rate.
      static uint32_t lastPing = 0; static uint8_t miss = 0;
      if (uartBaud() != MED_UART_BAUD && millis() - lastPing >= 1000) {
        lastPing = millis();
        static const uint8_t K[4] = {'K', 'A', 'L', 'V'}; uint8_t r[8]; uint16_t n = 0;
        uartBridgeFlushResponses(); uartBridgeSend(MSG_SYNC_PING, K, sizeof K);
        const bool ok = uartBridgeAwait(MSG_SYNC_PING, r, sizeof r, &n, 300) && n == sizeof K && !memcmp(r, K, sizeof K);
        miss = ok ? 0 : (uint8_t)(miss + 1);
        if (miss >= 3) { miss = 0; if (!fallBackPlain()) { gReq = REQ_EXIT; } }
      }
      vTaskDelay(2);
    } else {
      if (req == REQ_ENTER) { gReq = REQ_NONE; doEnter(); } else if (req == REQ_EXIT) gReq = REQ_NONE;
      vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
}
}  // namespace

void pitSyncStart() { xTaskCreatePinnedToCore(pitTask, "pitsync", 8192, nullptr, 1, nullptr, 0); }
void pitSyncRequestEnter() { if (gPitState == PIT_IDLE || gPitState == PIT_ERROR) gReq = REQ_ENTER; }
void pitSyncRequestExit()  { if (gPitState == PIT_ACTIVE) gReq = REQ_EXIT; }
PitStatus pitSyncStatus()
{
  PitStatus s; s.state = gPitState; s.clients = gClients; s.baud = uartBaud(); s.files = gPitFiles; s.bytes = gPitBytes;
  portENTER_CRITICAL(&gPitMux); s.xfer = gXfer; portEXIT_CRITICAL(&gPitMux);
  return s;
}
#else   // host preview: settable status
PitStatus gPitHost = {PIT_IDLE, 0, {false, "", 0, 0, 0}, MED_UART_BAUD, 0, 0};
PitStatus pitSyncStatus() { return gPitHost; }
void pitSyncStart() {}
void pitSyncRequestEnter() {}
void pitSyncRequestExit() {}
#endif
