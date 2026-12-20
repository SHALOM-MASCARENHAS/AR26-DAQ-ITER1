/* stm_side.c - compiled as C against the REAL STM32 Lib/proto.h + Lib/frame.c.
 * Builds frames exactly the way the STM32 does (frame_encode on proto.h structs), and decodes what the
 * ESP sends with the STM32's own receiver. host_main.cpp feeds these through the ESP parser (and back). */
#include <string.h>
#include "proto.h"
#include "frame.h"

static size_t enc(uint8_t *o, size_t cap, uint8_t id, const void *p, uint16_t n) { return frame_encode(o, cap, id, p, n); }

size_t stm_veh_fast(uint8_t *o, size_t cap)
{
  veh_fast_t f; memset(&f, 0, sizeof f);
  f.t_ms = 0x11223344u; f.speed_x100 = 14250; f.rpm = 9850; f.gear = 4; f.flags = 0x1F; f.tps_x10 = 873;
  f.bps_f_kpa = 2100; f.bps_r_kpa = INV_U16; f.ax_mg = -321; f.ay_mg = 456; f.lap_ms = 63450; f.delta_ms = -320;
  f.lap_no = 7; f.brake_bias_x10 = INV_U16;
  return enc(o, cap, ID_VEH_FAST, &f, sizeof f);
}
size_t stm_timing(uint8_t *o, size_t cap)
{
  timing_msg_t t; memset(&t, 0, sizeof t);
  t.lap_no = 6; t.n_sectors = 3; t.last_flags = 1; t.last_ms = 83650; t.best_ms = 83650; t.theo_best_ms = 82900; t.predicted_ms = 83100;
  for (int i = 0; i < 6; i++) { t.sector_ms[i] = 20000u + (uint32_t)i; t.best_sector_ms[i] = 19000u + (uint32_t)i; }
  t.track_id = 0x1234; t.lap_dist_m = 1500;
  return enc(o, cap, ID_TIMING, &t, sizeof t);
}
size_t stm_perf(uint8_t *o, size_t cap, int brake)
{
  perf_msg_t p; memset(&p, 0, sizeof p);
  p.kind = brake ? PERF_BRAKE : PERF_ACCEL; p.flags = 3; p.run_no = 5; p.t40_ms = 2100; p.t60_ms = 3900; p.t100_ms = 0; p.t75m_ms = 5600;
  p.v75m_x100 = 7600; p.v0_x100 = 6000; p.vend_x100 = 0; p.peak_bpsf_kpa = 3500; p.peak_bpsr_kpa = INV_U16;
  p.peak_decel_mg = -950; p.mean_decel_mg = -700; p.brake_dist_cm = 1840; p.brake_time_ms = 2210; p.brake_100_0_cm = 0; p.brake_60_0_cm = 1840;
  return enc(o, cap, ID_PERF, &p, sizeof p);
}
size_t stm_veh_slow(uint8_t *o, size_t cap)
{
  veh_slow_t s; memset(&s, 0, sizeof s);
  s.ect_c_x10 = 924; s.bat_mv = 13800; s.temp_c_x10[0] = 3120; s.temp_c_x10[1] = 2980; s.temp_c_x10[2] = INV_I16; s.temp_c_x10[3] = INV_I16;
  s.ride_mm[0] = 39; s.ride_mm[1] = INV_U16; s.lat_e7 = 129716000; s.lon_e7 = 775946000; s.gps_fix = 3; s.sats = 9; s.hacc_dm = 25;
  s.gps_rate_x10 = 100; s.sd_state = SDS_LOGGING; s.sd_free_mb = 29000; s.rows = 123456; s.session_no = 42; s.daq_state = 1; s.alerts = 0;
  s.vmax_lap_x100 = 15500; s.utc_hhmm = 1432; s.odo_m = 98765; s.wheel_circ_mm = 1610; s.gear_raw = 0x08; s.mode = 0;
  return enc(o, cap, ID_VEH_SLOW, &s, sizeof s);
}
size_t stm_track(uint8_t *o, size_t cap)
{
  track_msg_t t; t.x_dm = -1234; t.y_dm = 5678; t.heading_cdeg = 27000; t.valid = 1; t.track_seq = 3; t.sf_x_dm = 10; t.sf_y_dm = -20;
  return enc(o, cap, ID_TRACK, &t, sizeof t);
}
size_t stm_daq_diag(uint8_t *o, size_t cap)
{
  daq_diag_t d; memset(&d, 0, sizeof d);
  d.st.proto_ver = 1; d.st.fw_major = 2; d.st.fw_minor = 3; d.st.uptime_s = 3600; d.st.sd_state = DSD_LOGGING; d.st.sd_free_mb = 1000;
  d.st.sensor_ok = 0x07FF; d.st.rx_crc_errors = 2; d.link = 1; d.last_test_id = 7; d.last_test_result = 1; d.last_test_value[7] = -5;
  d.frames_ok = 100000; d.crc_err = 3; d.seq_gaps = 4; d.fast_hz = 100; d.slow_hz = 10; d.tps_diff_x10 = -12; d.rpm_diff = 35;
  return enc(o, cap, ID_DAQ_DIAG, &d, sizeof d);
}
size_t stm_cmd_ack(uint8_t *o, size_t cap, uint16_t seq, uint8_t cmd, uint8_t res)
{
  esp_cmd_ack_t a = { seq, cmd, res };
  return enc(o, cap, ID_ESP_CMD_ACK, &a, sizeof a);
}
size_t stm_sync_ack(uint8_t *o, size_t cap, uint32_t baud)
{
  sync_baud_t b = { baud };
  return enc(o, cap, ID_SYNC_ACK, &b, baud ? sizeof b : 0);
}
size_t stm_sys_event(uint8_t *o, size_t cap)
{
  sys_event_t e; memset(&e, 0, sizeof e); e.timestamp_ms = 5000; e.source = EVSRC_GPS; e.severity = SEV_WARN;
  strcpy(e.message, "GPS FIX LOST");
  return enc(o, cap, ID_SYS_EVENT, &e, sizeof e);
}

/* ---- ESP -> STM: decode with the STM32 receiver ---- */
typedef struct { int n; uint8_t id[32]; uint16_t len[32]; esp_cmd_t cmd; uint32_t sync_baud; int sync_has_baud; } stm_rx_result_t;
void stm_decode(const uint8_t *p, size_t n, stm_rx_result_t *res)
{
  static uint8_t buf[ESP_LINK_MAX_PAYLOAD]; frame_rx_t r; frame_rx_init(&r, buf, sizeof buf);
  memset(res, 0, sizeof *res);
  for (size_t i = 0; i < n; i++)
    if (frame_rx_byte(&r, p[i], 0)) {
      if (res->n < 32) { res->id[res->n] = r.id; res->len[res->n] = r.len; res->n++; }
      if (r.id == ID_ESP_CMD && r.len >= sizeof(esp_cmd_t)) memcpy(&res->cmd, buf, sizeof res->cmd);
      if (r.id == ID_SYNC_ENTER) { res->sync_has_baud = r.len >= 4; if (r.len >= 4) memcpy(&res->sync_baud, buf, 4); }
    }
}
