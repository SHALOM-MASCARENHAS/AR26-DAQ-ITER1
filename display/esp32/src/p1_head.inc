// =====================================================================
//  ARION DAQ - DISPLAY ESP32                                UI v8.3 (GRAPHS AI + freeze; themes, AA)
//
//  v7 (this build):
//   * New design system. Pure black background, dark graphite cards, grey labels, big white values.
//     The mode colour is a single segmented bar on the left edge (no top band, no dots, no page names).
//   * New racing typeface: Saira Condensed (SIL OFL 1.1) pre-rendered as 4-bit anti-aliased glyphs in
//     flash, 12 sizes from 9 to 116 px cap height (fonts_saira.h). Tabular digits: a changing number
//     never moves sideways. The renderer blends straight into the RGB565 frame buffer (no readback of
//     the panel, no per-pixel library calls).
//   * MAIN redesigned: huge gear (never turns red, N is green), huge speed, RPM bar with shift marker,
//     lap time + live delta, full-width horizontal THROTTLE and BRAKE bars, coolant and battery.
//   * v7 data from the display STM32: VEH_FAST 0x60 (25 Hz), TIMING 0x61, PERF 0x62, VEH_SLOW 0x63,
//     TRACK 0x64, DAQ_DIAG 0x65, ESP_CMD 0x70 / ACK 0x71. New screens: TIMER (live delta, sectors,
//     last/best/predicted/ideal), MAP (track from the STM32 local frame), PERF (0-40/60/100, 75 m,
//     braking distance), DAQ (DAQ PCB link + sensors). Legacy $TLM is still understood (v6 STM32).
//   * Fast PIT SYNC: SYNC_ENTER {2000000} -> STM32 ACK {baud} -> both switch -> SYNC_PING confirm,
//     1.5 s fallback to the normal rate. 4 KB file chunks, HTTP Range (resume), live KB/s.
//   * Host preview build (-DHOST_PREVIEW): the same drawing code renders every screen to PNG on Linux
//     and runs layout checks (text inside the screen, no overlapping text, no missing glyphs).
//
//  v6: grid UI (5 colour modes x screens), TEST mode (9 PCB test screens), split-core tasks, TWDT.
//  v5: $UI nav link with checksums + heartbeat. v4: double PSRAM frame buffer + tile diff at 40 MHz.
//
//  Board: ESP32-S3 (CrowPanel 3.5" ILI9488 SPI + GT911), PSRAM = OPI. LovyanGFX 1.2.x, core 3.0.7.
//  Controls (unchanged): LEFT/RIGHT = mode, UP/DOWN = screen, knob = focus / value, PUSH = act,
//  hold PUSH = MAIN <-> SETUP. Swipes do the same on the touch panel.
// ---------------- USER SETTINGS: match to your board ----------------
#define MED_UART_RX_PIN 18        // ESP32 RX  <- display STM32 USART2 TX (PA2)
#define MED_UART_TX_PIN 17        // ESP32 TX  -> display STM32 USART2 RX (PA3)
// MUST equal ESP_LINK_BAUD in the STM32 app_config.h. The delivered STM32 v7 build uses 115200 so the
// v6 sketch keeps working; rebuild BOTH sides with 500000 for more headroom (see NOTES.md).
#ifndef MED_UART_BAUD
#define MED_UART_BAUD   115200
#endif
#define PIT_FAST_BAUD   2000000   // PIT SYNC fast rate (STM32 accepts 500000 / 1000000 / 2000000)
#define PIT_SSID   "ARION_DAQ"
#define PIT_PASS   "arion390"
#define PIT_IP_STR "192.168.4.1"

#define UI_INPUT_DEBUG_BADGE 1    // 1 = bench nav monitor available (SETTINGS > INPUT MONITOR), 0 = compiled out
#define UI_NAV_MONITOR       1
#define UI_REQUIRE_CHECKSUM  1    // 1 = $UI lines without *HH are rejected
#define NAV_HB_TIMEOUT_MS    1500 // no $UI,HB for this long -> NAV LOST (edit mode is cancelled)
#define MED_FRAME_GAP_MS     50   // a binary frame silent this long mid-frame is abandoned (resync)
#define UI_TZ_OFFSET_MIN     330  // clock = GPS UTC + this (IST = +330)
// =====================================================================
#define LGFX_USE_V1
#ifndef HOST_PREVIEW
#include <Arduino.h>
#if !defined(BOARD_HAS_PSRAM)
#error "PSRAM is OFF. Arduino IDE: Tools > PSRAM > \"OPI PSRAM\" (also Flash Size 16MB, Partition Scheme 16M Flash (3MB APP/9.9MB FATFS))"
#endif
#if !defined(ESP_ARDUINO_VERSION_MAJOR) || ESP_ARDUINO_VERSION_MAJOR < 3
#error "Needs the esp32 board package 3.x or newer (Tools > Board > Boards Manager > esp32 by Espressif)"
#endif
#include <LovyanGFX.hpp>
#include <WiFi.h>
#include <WebServer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include <esp_system.h>
#else
#include "host_stubs.h"
#include <LovyanGFX.hpp>
#endif
#include "fonts_saira.h"
#include "fonts_theme.h"

// ---- pins ----
#define LCD_SCLK 42
#define LCD_MOSI 39
#define LCD_MISO -1
#define LCD_DC   41
#define LCD_CS   40
#define LCD_RST  -1
#define LCD_BL   38
#define I2C_SDA  15
#define I2C_SCL  16
#define TOUCH_ADDR 0x5D

// ---- tune ----
static constexpr float RPM_MAX       = 12000.0f;
static constexpr float RPM_LED_START = 6000.0f;
static constexpr float SHIFT_RPM     = 10500.0f;
static constexpr float BRAKE_MAX_BAR = 60.0f;      // full-scale of the brake bars (line pressure, bar)
static constexpr float BT_MAX   = 400.0f;
static constexpr float BT_COLD  = 80.0f;
static constexpr float BT_AMBER = 300.0f;
static constexpr float BT_RED   = 350.0f;
static constexpr float PARKED_KMH = 5.0f;

// SPI write clock: 40 MHz is the known-good value for this panel (80 MHz corrupted it in v4). Do NOT raise.
#ifndef LCD_SPI_HZ
#define LCD_SPI_HZ 40000000
#endif
// ---- geometry ----
static constexpr int SCR_W = 480, SCR_H = 320;

#include "shiftlight.h"
struct Rect { int16_t x, y, w, h; };
// ---- UI types: declared before the first function so Arduino's auto-generated prototypes compile ----
enum : uint8_t { PG_MAIN, PG_TRACK, PG_TIMER, PG_MAP, PG_PERF,                         // RACE
                 PG_ENGINE, PG_GRAPH, PG_BRAKE, PG_DYN, PG_GPS, PG_DAQ, PG_SYSTEM,     // DATA (v8.2: GRAPHS)
                 PG_PIT, PG_SD, PG_EVENTS,                                             // PIT
                 PG_SETTINGS, PG_SET_SHIFT, PG_SET_ALERT,                              // SETUP (3 screens, no scrolling)
                 PG_T_HEALTH, PG_T_NAV, PG_T_INPUT, PG_T_PULSE, PG_T_POWER, PG_T_SD, PG_T_LED, PG_T_LINK, PG_T_DISP,
                 PG_COUNT };
enum : uint8_t { MD_RACE, MD_DATA, MD_PIT, MD_TEST, MD_SETUP, MD_COUNT };
struct ModeDef { uint16_t col; const uint8_t *pg; uint8_t n; };
enum Verdict : uint8_t { VD_NONE, VD_LIVE, VD_PASS, VD_WARN, VD_FAIL };
enum UiKey : uint8_t { UK_UP, UK_DOWN, UK_LEFT, UK_RIGHT, UK_PUSH, UK_LPUSH, UK_ENC,
                       UK_HB, UK_RAW, UK_FAULT, UK_BAD };
enum UiChk : uint8_t { CHK_NONE, CHK_OK, CHK_ERR, CHK_REJ };
struct UiCmd { uint8_t key; int8_t val; uint8_t chk; };
struct BoardDiag {
  uint8_t keys, stuck, gears, noise; int32_t enc;
  uint16_t brake_mv, thr_mv, ect_mv, bat_mv, vdda_mv; uint32_t wheelR_hz, wheelL_hz, rpm_hz;
  uint32_t up_s, gps_Bps, nmea_ok, nmea_bad, sd_wr_ms, sd_rd_ms, sd_cap_mb, sd_worst_ms, link_drop, link_err, nav_events;
  uint8_t reset, sd_test, sd_err, daq, rgb_mode;
  uint32_t dio_ms, dst_ms, dio_count, dst_count, bad;
};
enum Align : uint8_t { AL_L, AL_C, AL_R };
enum BtnStyle : uint8_t { BS_NORMAL, BS_GO, BS_DANGER, BS_ARMED, BS_OFF };
enum WKind : uint8_t { WK_BUTTON, WK_TOGGLE, WK_SLIDER };
enum WId : uint8_t { W_SET_SF, W_SET_SECTOR, W_RESET_BEST, W_CLEAR_TRACK, W_ARM_PERF, W_RESET_RUNS, W_RESET_PEAKS,
                     W_DAQ_TEST, W_LOG, W_SOURCE, W_PIT,
                     S_BRIGHT, S_SHIFT, S_LEDSTART, S_CLT, S_VBAT, S_BT, S_ALERTS, S_FAST, S_SOURCE, S_BADGE,
                     S_LEDTEST, S_DEFAULTS, S_EXIT, S_LEDSTYLE, S_HOME, S_THEME, S_DIAL,
                     T_RUN_ALL, T_SD_RUN, T_DAQ_RUN, T_RGB0, T_RGB1, T_RGB2, T_RGB3, T_RGB4, T_RGB5, T_PIXEL,
                     T_GO0, T_GO1, T_GO2, T_GO3, T_GO4, T_GO5, T_GO6, T_GO7, T_GO8, T_GO9, T_GO10, T_GO11,
                     G_SLOT0, G_SLOT1, G_SLOT2, G_SLOT3, G_SLOT4, G_WIN, G_MODE,   // v8.2 DATA > GRAPHS
                     G_FREEZE, G_PRED,                                           // v8.3 plot (freeze / scrub), AI prediction on/off
                     W_NONE };
static_assert(W_NONE < 127, "WId must fit NavState::armedId (int8_t)");
struct Widget { WId id; WKind kind; Rect r; bool confirm; };
struct PageGroup { const Widget *w; uint8_t n; };
struct SetItem { WId id; WKind kind; const char *label; uint8_t pg; Rect r; bool confirm; };
struct FocusInfo { WId id; WKind kind; bool confirm; };
struct NavState {
  int8_t   focus[PG_COUNT];
  bool     ring, edit;
  int8_t   armedId;
  uint32_t armedUntil, lastNavMs;
};
struct Cfg {
  uint8_t  brt; uint16_t shift, ledStart; uint8_t cltAlert, vbatAlert10; uint16_t btAlert;
  bool     alerts, badge, fastSync;
  uint8_t  ledStyle, home;      // v7.1: shift-light style (SL_*), home screen (0 = MAIN, 1 = TRACK)
  uint8_t  theme, dial;         // v8: UI theme (TH_*), ARC dial style (DIAL_*)
  uint8_t  gp[5], gwin, gmode;  // v8.2: GRAPHS slot parameters (GP_*, 0 = off), window index, 0 = ROLL / 1 = SWEEP
  uint8_t  gpred;               // v8.3: GRAPHS AI prediction 1 = on
};
// shift-light styles SLS_*: shiftlight.h (shared with the STM32 so the screen mirrors the LED strip)
inline bool inRect(const Rect &r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

#ifndef HOST_PREVIEW
class LGFX_CrowPanel : public lgfx::LGFX_Device
{
  lgfx::Panel_ILI9488 _panel;
  lgfx::Bus_SPI       _bus;
  lgfx::Light_PWM     _light;
  lgfx::Touch_GT911   _touch;
public:
  LGFX_CrowPanel()
  {
    {
      auto cfg = _bus.config();
      cfg.spi_host = SPI2_HOST; cfg.spi_mode = 0;
      cfg.freq_write = LCD_SPI_HZ; cfg.freq_read = 16000000;
      cfg.pin_sclk = LCD_SCLK; cfg.pin_mosi = LCD_MOSI;
      cfg.pin_miso = LCD_MISO; cfg.pin_dc = LCD_DC;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs = LCD_CS; cfg.pin_rst = LCD_RST; cfg.pin_busy = -1;
      cfg.memory_width = 320; cfg.memory_height = 480;
      cfg.panel_width = 320;  cfg.panel_height = 480;
      cfg.offset_x = 0; cfg.offset_y = 0; cfg.offset_rotation = 0;
      cfg.readable = false; cfg.invert = true; cfg.rgb_order = false;
      cfg.dlen_16bit = false; cfg.bus_shared = false;
      _panel.config(cfg);
    }
    {
      auto cfg = _light.config();
      cfg.pin_bl = LCD_BL; cfg.invert = false; cfg.freq = 12000; cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
    {
      auto cfg = _touch.config();
      cfg.x_min = 0; cfg.x_max = 319; cfg.y_min = 0; cfg.y_max = 479;
      cfg.pin_int = -1; cfg.bus_shared = false; cfg.offset_rotation = 0;
      cfg.i2c_port = 0; cfg.i2c_addr = TOUCH_ADDR;
      cfg.pin_sda = I2C_SDA; cfg.pin_scl = I2C_SCL; cfg.freq = 400000;
      _touch.config(cfg);
      _panel.setTouch(&_touch);
    }
    setPanel(&_panel);
  }
};
#else
class LGFX_CrowPanel : public lgfx::LGFX_Device { public: LGFX_CrowPanel() {} };
#endif
extern LGFX_CrowPanel lcd;

enum EvType : uint8_t { EV_NONE, EV_TAP, EV_SWIPE_L, EV_SWIPE_R, EV_PRESS, EV_MOVE, EV_RELEASE, EV_SWIPE_U, EV_SWIPE_D };
struct Ev { EvType type; int16_t x, y; };
void inputStart();
bool inputPoll(Ev &e);
void bootPlay();

// ===================== protocol.h (must match the STM32 Lib/proto.h) =====================
#define PROTO_SOF1 0xAA
#define PROTO_SOF2 0x55
#define FILE_CHUNK_SIZE   4096          // v7: STM32 pitsrv serves up to FILE_CHUNK_MAX = 4096 per request
#define PROTO_MAX_PAYLOAD (FILE_CHUNK_SIZE + 16)
enum MsgId : uint8_t {
  MSG_DISPLAY_FRAME = 0x02, MSG_SYS_EVENT = 0x04,
  MSG_SYNC_ENTER = 0x10, MSG_SYNC_EXIT = 0x11, MSG_SYNC_ACK = 0x12, MSG_SYNC_PING = 0x13,
  MSG_FILE_LIST_REQ = 0x20, MSG_FILE_LIST_ENTRY = 0x21, MSG_FILE_OPEN_REQ = 0x22, MSG_FILE_OPEN_RESP = 0x23,
  MSG_FILE_CHUNK_REQ = 0x24, MSG_FILE_CHUNK_RESP = 0x25, MSG_FILE_CLOSE_REQ = 0x26,
  MSG_VEH_FAST = 0x60, MSG_TIMING = 0x61, MSG_PERF = 0x62, MSG_VEH_SLOW = 0x63, MSG_TRACK = 0x64, MSG_DAQ_DIAG = 0x65,
  MSG_ESP_CMD = 0x70, MSG_ESP_CMD_ACK = 0x71 };
enum SysFlag : uint8_t { FLAG_DAQ_ONLINE = 1, FLAG_GPS_FIX = 2, FLAG_SD_MOUNTED = 4, FLAG_SD_LOGGING = 8,
  FLAG_SYNC_MODE = 16, FLAG_OVER_TEMP = 32, FLAG_LOW_BATT = 64, FLAG_FAULT_ACTIVE = 128 };
enum SdSt : uint8_t { SDST_NO_CARD, SDST_INIT_ERR, SDST_READY, SDST_LOGGING, SDST_SYNCING, SDST_WRITE_ERR };
enum Sev : uint8_t { SEV_INFO = 0, SEV_WARN = 1, SEV_ERROR = 2 };
#define INV_I16 ((int16_t)0x7FFF)
#define INV_U16 ((uint16_t)0xFFFFu)
#define INV_I32 ((int32_t)0x7FFFFFFF)
// VEH_FAST flags / VEH_SLOW alerts / ESP commands (same values as the STM32 proto.h)
enum : uint8_t { VF_DAQ_OK = 1, VF_GPS_FIX = 2, VF_LOGGING = 4, VF_TIMING = 8, VF_DELTA = 16, VF_ALERT = 32, VF_PIT = 64, VF_SPEED_DEGRADED = 128 };
enum : uint8_t { AL7_ECT_HOT = 1, AL7_BAT_LOW = 2, AL7_BAT_HIGH = 4, AL7_DAQ_LOST = 8, AL7_GPS_LOST = 16, AL7_SD_ERR = 32, AL7_TEMP_HOT = 64, AL7_DAQ_SD = 128 };
enum : uint8_t { ECMD_SET_SF_HERE = 1, ECMD_CLEAR_TRACK, ECMD_RESET_BEST, ECMD_ARM_PERF, ECMD_RESET_RUNS,
                 ECMD_LOG_START, ECMD_LOG_STOP, ECMD_DAQ, ECMD_SET_SECTOR_HERE, ECMD_DAQ_TEST, ECMD_GPS_DYN,
                 ECMD_SHIFT_CFG };   // v7.1: arg8 = style, arg32 = start rpm | shift rpm << 16
enum : uint8_t { PERF_ACCEL = 1, PERF_BRAKE = 2 };

#pragma pack(push, 1)
struct DaqTelemetryPkt { uint32_t timestamp_ms; uint16_t rpm, wheel_speed_x10, tps_x10, bps_x10; int16_t coolant_c_x10;
  uint16_t batt_mv; int16_t accel_x_mg, accel_y_mg; uint8_t gear, daq_flags; };
struct GpsTelemetryPkt { int32_t lat_1e7, lon_1e7; int16_t alt_dm; uint16_t speed_x10, hdop_x100; uint32_t utc_hhmmss, pkt_count;
  uint8_t sats, fix_type, update_hz, reserved; };
struct SdStatusPkt { uint32_t free_mb, rows_logged, bytes_written, flush_count; uint8_t state, fatfs_err; char active_file[16]; };
struct DisplayFramePkt { DaqTelemetryPkt daq; GpsTelemetryPkt gps; SdStatusPkt sd; uint32_t med_uptime_ms, daq_rx_count;
  uint16_t daq_crc_err; uint8_t sys_flags, reserved; };
struct SysEventPkt { uint32_t timestamp_ms; uint8_t source, severity; char message[48]; };
struct FileListEntryPkt { uint16_t index, total; uint32_t size; char name[16]; };
struct FileOpenReqPkt   { char name[16]; };
struct FileOpenRespPkt  { uint8_t status; uint32_t size; };
struct FileChunkReqPkt  { uint32_t seq; uint16_t max_len; };
struct FileChunkRespHdr { uint32_t seq; uint16_t len; uint8_t status; };
struct SyncBaudPkt      { uint32_t baud; };
// ---- v7 frames from the display STM32 ----
struct VehFastPkt { uint32_t t_ms; uint16_t speed_x100, rpm; uint8_t gear, flags; uint16_t tps_x10, bps_f_kpa, bps_r_kpa;
  int16_t ax_mg, ay_mg; int32_t lap_ms, delta_ms; uint16_t lap_no, brake_bias_x10; };
struct TimingPkt { uint16_t lap_no; uint8_t n_sectors, last_flags; uint32_t last_ms, best_ms, theo_best_ms, predicted_ms;
  uint32_t sector_ms[6], best_sector_ms[6]; uint16_t track_id, lap_dist_m; };
struct PerfPkt { uint8_t kind, flags; uint16_t run_no; uint32_t t40_ms, t60_ms, t100_ms, t75m_ms; uint16_t v75m_x100, v0_x100, vend_x100;
  uint16_t peak_bpsf_kpa, peak_bpsr_kpa; int16_t peak_decel_mg, mean_decel_mg; uint16_t reserved;
  uint32_t brake_dist_cm, brake_time_ms, brake_100_0_cm, brake_60_0_cm; };
struct VehSlowPkt { int16_t ect_c_x10; uint16_t bat_mv; int16_t temp_c_x10[4]; uint16_t ride_mm[2]; int32_t lat_e7, lon_e7;
  uint8_t gps_fix, sats; uint16_t hacc_dm; uint8_t gps_rate_x10, sd_state; uint16_t sd_free_mb; uint32_t rows; uint16_t session_no;
  uint8_t daq_state, alerts; uint16_t vmax_lap_x100, utc_hhmm; uint32_t odo_m; uint16_t wheel_circ_mm; uint8_t gear_raw, mode; };
struct TrackPkt { int32_t x_dm, y_dm; uint16_t heading_cdeg; uint8_t valid, track_seq; int32_t sf_x_dm, sf_y_dm; };
struct DaqStatusPkt { uint8_t proto_ver, fw_major, fw_minor, reset_cause; uint32_t uptime_s; uint8_t sd_state, reserved0;
  uint16_t sd_free_mb, log_file_no, sensor_ok, rx_crc_errors, rx_frames_ok, tx_frames_dropped, loop_overruns; uint32_t reserved1; };
struct DaqDiagPkt { DaqStatusPkt st; uint8_t link, last_test_id, last_test_result, reserved; int32_t last_test_value[8];
  uint32_t frames_ok, crc_err, seq_gaps; uint16_t fast_hz, slow_hz; int16_t tps_diff_x10; uint16_t rpm_diff; };
struct EspCmdPkt { uint16_t seq; uint8_t cmd, arg8; int32_t arg32; };
struct EspCmdAckPkt { uint16_t seq; uint8_t cmd, result; };
#pragma pack(pop)
static_assert(sizeof(DisplayFramePkt) == 94, "frame");      static_assert(sizeof(SysEventPkt) == 54, "event");
static_assert(sizeof(VehFastPkt) == 32, "veh_fast");        static_assert(sizeof(TimingPkt) == 72, "timing");
static_assert(sizeof(PerfPkt) == 52, "perf");               static_assert(sizeof(VehSlowPkt) == 52, "veh_slow");
static_assert(sizeof(TrackPkt) == 20, "track");             static_assert(sizeof(DaqStatusPkt) == 28, "daq_status");
static_assert(sizeof(DaqDiagPkt) == 84, "daq_diag");        static_assert(sizeof(EspCmdPkt) == 8, "esp_cmd");
static_assert(sizeof(FileChunkRespHdr) == 7, "chunk hdr");

inline uint16_t crc16_update(uint16_t crc, uint8_t b)
{ crc ^= (uint16_t)b << 8; for (int i = 0; i < 8; i++) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1); return crc; }
inline uint16_t crc16_ccitt(const uint8_t *d, size_t n, uint16_t crc = 0xFFFF)
{ while (n--) crc = crc16_update(crc, *d++); return crc; }

// ===================== uart_bridge.h =====================
#define MED_TIMEOUT_MS      500
// v7.3: age of a timestamp written by ANOTHER task (UART RX task, touch task). That task can stamp a
// newer millis() than the `now` the reader captured a moment earlier; plain (now - t) then wraps to
// ~49 days and reads as "link lost" for one pass (track map cleared, values flicker to '--').
static inline uint32_t msSince(uint32_t now, uint32_t t) { const int32_t d = (int32_t)(now - t); return d > 0 ? (uint32_t)d : 0u; }
#define V7_TIMEOUT_MS       400         // VEH_FAST is 50 Hz: 20 missed frames = stale
#define MED_FLUSH_PULSE_MS  150
#define MED_UART_RX_BUF     8192
#define MED_EVENT_COUNT     10
struct MedEvent { uint32_t ts_ms; uint8_t source, severity; char msg[49]; };
struct MedSnapshot {
  DisplayFramePkt frame; bool hasFrame; uint32_t lastRxMs, frameSeq, espCrcErr, flushPulseUntilMs;
  uint8_t eventCount; uint32_t eventSeq; MedEvent events[MED_EVENT_COUNT];
};
// v7 store: last message of each kind + receive time (display millis) + count
struct V7Store {
  VehFastPkt fast; uint32_t fastMs, fastCnt;
  TimingPkt tim;   uint32_t timMs, timCnt;
  PerfPkt acc;     uint32_t accCnt;
  PerfPkt brk;     uint32_t brkCnt;
  VehSlowPkt slow; uint32_t slowMs, slowCnt;
  TrackPkt trk;    uint32_t trkMs, trkCnt;
  DaqDiagPkt daq;  uint32_t daqMs, daqCnt;
  EspCmdAckPkt ack; uint32_t ackMs, ackCnt;
};
void uartBridgeStart();
void medGetSnapshot(void *out);
bool medGetFrame(void *out, uint32_t *lastRxMs = nullptr, uint32_t *seq = nullptr);
void v7Get(V7Store &out);
void medApplyToVehicle();
bool uartBridgeSend(uint8_t id, const void *payload, uint16_t len);
void uartBridgeFlushResponses();
bool uartBridgeAwait(uint8_t expectId, void *buf, uint16_t cap, uint16_t *outLen, uint32_t timeoutMs);
bool uartSendLine(const char *body);
bool espCmd(uint8_t cmd, uint8_t arg8 = 0, int32_t arg32 = 0);
void uartSetBaud(uint32_t baud);
uint32_t uartBaud();

// ===================== pit_sync_wifi.h =====================
enum PitState : uint8_t { PIT_IDLE, PIT_ENTERING, PIT_ACTIVE, PIT_EXITING, PIT_ERROR };
struct PitXfer { bool active; char name[16]; uint32_t total, done; float kbps; };
struct PitStatus { PitState state; uint8_t clients; PitXfer xfer; uint32_t baud; uint32_t files, bytes; };
void pitSyncStart();
void pitSyncRequestEnter();
void pitSyncRequestExit();
PitStatus pitSyncStatus();

constexpr uint16_t RGB(uint8_t r, uint8_t g, uint8_t b)
{ return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)); }

// ---- v8 THEMES: the palette is a runtime table (one row per theme); every drawing call reads TH.* ----
// v7 "APEX" values are theme 0, so theme 0 renders exactly like v7.
enum ThemeId : uint8_t { TH_APEX, TH_READY, TH_ARC, TH_WHEEL, TH_STEALTH, TH_NEON, TH_DAY, TH_TELEM, TH_GT, TH_LCD, TH_COUNT };
enum CardStyle : uint8_t { CS_ROUND, CS_SKEW, CS_CHAMFER, CS_TAB, CS_LINE, CS_GLOW, CS_LIGHT, CS_BRACKET, CS_BEZEL, CS_LCD };
enum : uint8_t { DIAL_RING, DIAL_SWEEP, DIAL_OFFSET, DIAL_COUNT };
struct Theme {
  const char *name; uint8_t style, font;           // font: TFONT_* index (0 = Saira only)
  uint16_t bg, panel, panel2, track, line, label, dim, fg, silver;
  uint16_t green, amber, red, purple, accent, goBg, stopBg, ink;   // ink = text on bright chips
  uint8_t rad;                                     // card corner radius
};
enum : uint8_t { TF_SAIRA, TF_BARBI, TF_CHAKRA, TF_RAJ, TF_OXA, TF_TEKO };
static constexpr Theme THEMES[TH_COUNT] = {
  // name        style       font       bg                 panel              panel2             track              line               label                dim                fg                 silver              green           amber             red              purple            accent            goBg            stopBg           ink  rad
  {"APEX",      CS_ROUND,   TF_SAIRA,  0x0000,            RGB(17, 20, 25),  RGB(30, 35, 43),  RGB(36, 41, 50),  RGB(52, 59, 70),  RGB(140, 148, 160), RGB(80, 87, 98),  0xFFFF,           RGB(200, 205, 212), RGB(0, 224, 96), RGB(255, 168, 0), RGB(255, 36, 36), RGB(176, 92, 255), RGB(255, 36, 36), RGB(0, 112, 56), RGB(130, 18, 24), 0x0000, 8},
  {"READY",     CS_SKEW,    TF_BARBI,  RGB(8, 8, 8),     RGB(23, 23, 23),  RGB(38, 38, 38),  RGB(44, 44, 44),  RGB(64, 64, 64),  RGB(156, 156, 156), RGB(86, 86, 86),  0xFFFF,           RGB(230, 230, 230), RGB(60, 227, 122), RGB(255, 196, 0), RGB(255, 43, 43), RGB(192, 123, 255), RGB(255, 106, 0), RGB(0, 112, 56), RGB(130, 18, 24), 0x0000, 0},
  {"ARC",       CS_CHAMFER, TF_CHAKRA, RGB(5, 6, 7),     RGB(16, 18, 21),  RGB(30, 34, 40),  RGB(34, 38, 46),  RGB(35, 39, 46),  RGB(141, 149, 162), RGB(80, 87, 98),  RGB(244, 246, 248), RGB(232, 236, 241), RGB(46, 229, 126), RGB(255, 176, 32), RGB(255, 59, 48), RGB(181, 108, 255), RGB(255, 59, 48), RGB(0, 112, 56), RGB(130, 18, 24), 0x0000, 0},
  {"WHEEL",     CS_TAB,     TF_RAJ,    0x0000,            RGB(14, 15, 18),  RGB(29, 31, 36),  RGB(34, 36, 42),  RGB(52, 55, 61),  RGB(160, 164, 171), RGB(80, 84, 91),  0xFFFF,           RGB(220, 222, 226), RGB(0, 230, 118), RGB(255, 196, 0), RGB(255, 23, 68), RGB(208, 92, 255), RGB(0, 229, 192), RGB(0, 112, 56), RGB(130, 18, 24), 0x0000, 4},
  {"STEALTH",   CS_LINE,    TF_SAIRA,  0x0000,            0x0000,           RGB(22, 22, 22),  RGB(26, 26, 26),  RGB(38, 38, 38),  RGB(110, 110, 110), RGB(70, 70, 70),  0xFFFF,           RGB(210, 210, 210), RGB(43, 234, 131), RGB(255, 179, 26), RGB(255, 48, 48), RGB(178, 109, 255), RGB(255, 255, 255), RGB(0, 90, 45), RGB(110, 16, 20), 0x0000, 0},
  {"NEON",      CS_GLOW,    TF_OXA,    RGB(5, 4, 11),    RGB(12, 10, 24),  RGB(27, 21, 48),  RGB(27, 21, 48),  RGB(42, 31, 69),  RGB(164, 143, 208), RGB(72, 62, 106), 0xFFFF,           RGB(240, 232, 255), RGB(57, 255, 138), RGB(255, 176, 32), RGB(255, 45, 85), RGB(197, 123, 255), RGB(255, 43, 214), RGB(0, 110, 64), RGB(130, 16, 50), 0x0000, 6},
  {"DAYLIGHT",  CS_LIGHT,   TF_TEKO,   RGB(221, 225, 230), 0xFFFF,           RGB(236, 238, 241), RGB(208, 213, 219), RGB(185, 192, 201), RGB(93, 102, 114), RGB(160, 167, 176), RGB(11, 13, 16), RGB(42, 47, 54), RGB(10, 154, 72), RGB(224, 134, 0), RGB(211, 20, 28), RGB(122, 43, 214), RGB(11, 13, 16), RGB(10, 154, 72), RGB(211, 20, 28), 0x0000, 6},
  {"TELEMETRY", CS_BRACKET, TF_OXA,    RGB(5, 7, 6),     RGB(11, 15, 13),  RGB(22, 30, 26),  RGB(22, 32, 27),  RGB(74, 90, 80),  RGB(125, 148, 134), RGB(70, 84, 76),  RGB(232, 243, 236), RGB(200, 215, 206), RGB(61, 255, 143), RGB(255, 176, 0), RGB(255, 70, 70), RGB(197, 140, 255), RGB(255, 176, 0), RGB(0, 110, 56), RGB(130, 20, 20), 0x0000, 0},
  {"GT",        CS_BEZEL,   TF_SAIRA,  0x0000,            RGB(13, 15, 18),  RGB(27, 31, 37),  RGB(34, 38, 46),  RGB(58, 64, 74),  RGB(140, 148, 160), RGB(80, 87, 98),  0xFFFF,           RGB(205, 210, 216), RGB(34, 224, 122), RGB(255, 176, 32), RGB(255, 45, 58), RGB(180, 107, 255), RGB(255, 90, 31), RGB(0, 112, 56), RGB(130, 18, 24), 0x0000, 10},
  {"LCD",       CS_LCD,     TF_SAIRA,  RGB(10, 7, 0),    RGB(20, 14, 2),   RGB(40, 29, 6),   RGB(36, 26, 6),   RGB(70, 50, 12),  RGB(150, 112, 40), RGB(80, 60, 20),  RGB(255, 178, 28), RGB(255, 200, 90), RGB(80, 240, 120), RGB(255, 178, 28), RGB(255, 50, 40), RGB(196, 120, 255), RGB(255, 178, 28), RGB(0, 100, 40), RGB(130, 20, 16), 0x0000, 2},
};
static Theme TH = THEMES[0];                       // current theme (render/loop context; set by themeApply)
static uint8_t gDial = DIAL_RING;                  // ARC dial sub-style

#define C_BG      (TH.bg)                          // screen background
#define C_PANEL   (TH.panel)                       // cards
#define C_PANEL2  (TH.panel2)                      // raised / pressed / button face
#define C_TRACK   (TH.track)                       // empty bar track
#define C_LINE    (TH.line)                        // dividers, grid, ticks
#define C_LABEL   (TH.label)                       // labels
#define C_DIM     (TH.dim)                         // missing values "--"
#define C_WHITE   (TH.fg)                          // values / primary foreground (dark on DAYLIGHT)
#define C_SILVER  (TH.silver)
#define C_GREEN   (TH.green)
#define C_AMBER   (TH.amber)
#define C_RED     (TH.red)
#define C_PURPLE  (TH.purple)
#define C_FOCUS   (TH.fg)
#define C_GO_BG   (TH.goBg)
#define C_STOP_BG (TH.stopBg)
#define C_INK     (TH.ink)                         // text on a bright chip (always dark)
static constexpr uint16_t C_YELLOW  = RGB(255, 214, 0);
static constexpr uint16_t C_ORANGE  = RGB(255, 104, 0);
static constexpr uint16_t C_DKRED   = RGB(120, 14, 18);
static constexpr uint16_t C_CYAN    = RGB(0, 200, 255);
static constexpr uint16_t C_BLUE    = RGB(48, 120, 255);
static constexpr uint16_t C_MAGENTA = RGB(236, 40, 210);
static constexpr uint16_t C_DARK    = 0x0000;
// fixed mode colours (navigation edge; identical in every theme so the driver always knows the mode)
static constexpr uint16_t K_RED = RGB(255, 36, 36), K_CYAN = RGB(0, 200, 255), K_AMBER = RGB(255, 168, 0),
                          K_GREEN = RGB(0, 224, 96), K_PURPLE = RGB(176, 92, 255);

inline uint32_t H(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
void fmtLap(uint32_t ms, char *out, size_t n);

// ===================== vehicle.h =====================
enum : uint32_t { VB_RPM = 1u << 0, VB_TPS = 1u << 1, VB_BF = 1u << 2, VB_BR = 1u << 3, VB_WFL = 1u << 4, VB_WFR = 1u << 5,
  VB_GEAR = 1u << 6, VB_VBAT = 1u << 7, VB_BTFL = 1u << 8, VB_BTFR = 1u << 9, VB_RIDE = 1u << 10, VB_IMU = 1u << 11,
  VB_ECT = 1u << 12, VB_SPD = 1u << 13, VB_BIAS = 1u << 14, VB_ALL = (1u << 15) - 1 };
struct Vehicle {
  float rpm, tps, brkF, brkR, wFL, wFR, vbat, btFL, btFR, ride, gLat, gLong, spd, alt, ect, spdF, bias, hacc, gpsHz;
  int gear, sats; double lat, lon; bool fix, sdOk, sdLog; uint32_t rows, valid;
};
// Lap timing as the pages see it (v7 STM32 timing when present, else the local model)
struct LapView {
  bool v7, timing, hasDelta, lastBest; int32_t lapMs, deltaMs; uint16_t lapNo, distM;
  uint32_t lastMs, bestMs, theoMs, predMs; uint8_t nSec; uint32_t sec[6], bestSec[6];
};
struct PerfView {
  bool accOk, brkOk; uint16_t accRun, brkRun; uint8_t accFlags, brkFlags;
  uint32_t t40, t60, t100, t75; float v75;
  float brkDist, brkTime, d100, d60, v0, peakDecel, meanDecel, peakBpsF;
};
static constexpr int GN = 40, TN = 1024;
extern Vehicle V; extern bool simEnabled; extern uint32_t dataSeq; extern float peakF, peakG;
extern float gLatH[GN], gLongH[GN]; extern int gHead;
extern float trX[TN], trY[TN]; extern int trCount, trHead;
extern float trSfX, trSfY; extern bool trSf;
inline bool isOk(uint32_t m) { return (V.valid & m) == m; }
bool speedValid(); float dispSpeed(); bool parked(); bool linkAlive();
void setSource(bool sim); void logToggle();
void vehicleInit(); void vehicleTick(float dt); void historyUpdate(uint32_t now, float dt); void historyReset();
void simInit(); void simStep(float dt);
void lapViewGet(LapView &o); void perfViewGet(PerfView &o);
void splitLap(); void resetRuns(); void timingUpdate(uint32_t now, float dt);
extern uint32_t lapCount;

#include "boot_assets.h"

// ===================== ui.h =====================
extern const char *const PAGE_NAMES[PG_COUNT];
extern uint8_t uiPage;
bool uiInit(); void uiSetPage(int p); void uiHandle(const Ev &e);
static constexpr int UI_QUEUE_LEN = 16;
void uiInputInit();
bool uiCmdPoll(UiCmd &c);
void uiCommand(const UiCmd &c, uint32_t now);
void uiService(uint32_t now);
void uiSettingsLoad();
void uiBacklightBoot();
