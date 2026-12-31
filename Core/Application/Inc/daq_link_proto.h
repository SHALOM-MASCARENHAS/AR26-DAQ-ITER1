/* daq_link_proto.h - messages on the UART between the DAQ PCB and the display PCB.
 * The display firmware uses the same layouts. Do not reorder, resize or renumber anything here.
 * All fields little-endian, packed, no floats. See DAQ_UART_INSTRUCTIONS.md for every field.
 */
#ifndef DAQ_LINK_PROTO_H
#define DAQ_LINK_PROTO_H

#include <stdint.h>

#define PACKED __attribute__((packed))

#define DAQ_LINK_BAUD        500000u     /* 8N1 */
#define DAQ_LINK_PROTO_VER   1u

/* "no value": a sensor that is missing, broken or not measured. Never send 0 for that. */
#define INV_U16  0xFFFFu
#define INV_I16  0x7FFF
#define INV_I32  0x7FFFFFFF

enum {
  ID_DAQ_FAST   = 0x40, ID_DAQ_SLOW = 0x41, ID_DAQ_STATUS = 0x42, ID_DAQ_ACK = 0x43,
  ID_DAQ_TEST   = 0x44, ID_DAQ_BER  = 0x45,
  ID_TIME_SYNC  = 0x50, ID_DAQ_CMD  = 0x51, ID_LAP_MARK   = 0x52,
  /* SD card files, only during PIT SYNC */
  ID_DAQ_FILE_ENTRY = 0x46, ID_DAQ_FILE_OPEN_RESP = 0x47, ID_DAQ_FILE_DATA = 0x48,            /* DAQ -> display */
  ID_DAQ_FILE_LIST  = 0x53, ID_DAQ_FILE_OPEN = 0x54, ID_DAQ_FILE_READ = 0x55, ID_DAQ_FILE_CLOSE = 0x56,   /* display -> DAQ */
};
#define DAQ_LINK_MAX_PAYLOAD 256u

/* DAQ_FAST valid bits */
enum { DV_RPM = 1u << 0, DV_TPS = 1u << 1, DV_BPSF = 1u << 2, DV_BPSR = 1u << 3,
       DV_WFL = 1u << 4, DV_WFR = 1u << 5, DV_ACC = 1u << 6, DV_GYR = 1u << 7 };
/* DAQ_FAST flags */
enum { DF_LOGGING = 1u << 0, DF_SD_ERROR = 1u << 1, DF_IMU_SAT = 1u << 2, DF_TIME_SYNCED = 1u << 3 };

typedef struct PACKED {
  uint16_t seq;
  uint32_t t_ms;
  uint16_t rpm;
  uint16_t tps_x10;            /* % x10, 0..1000 */
  uint16_t bps_f_kpa;
  uint16_t bps_r_kpa;
  uint16_t wheel_fl_hz_x10;
  uint16_t wheel_fr_hz_x10;
  int16_t  ax_mg, ay_mg, az_mg;              /* vehicle frame, ISO 8855: +x fwd, +y left, +z up */
  int16_t  gx_dps_x10, gy_dps_x10, gz_dps_x10;
  uint8_t  valid;
  uint8_t  flags;
} daq_fast_t;

typedef struct PACKED {
  uint16_t seq;
  uint32_t t_ms;
  int16_t  temp_c_x10[4];
  uint16_t ride_mm[2];
  int16_t  imu_temp_c_x10;
  uint16_t daq_vdd_mv;
  uint16_t reserved;
} daq_slow_t;

enum { DSD_NO_CARD = 0, DSD_INIT_ERR, DSD_READY, DSD_LOGGING, DSD_WRITE_ERR, DSD_FULL };

typedef struct PACKED {
  uint8_t  proto_ver, fw_major, fw_minor, reset_cause;
  uint32_t uptime_s;
  uint8_t  sd_state, reserved0;
  uint16_t sd_free_mb;
  uint16_t log_file_no;
  uint16_t sensor_ok;          /* bit 0 IMU, 1 mux, 2 temp0, 3 temp1, 4 ride, 5 TPS, 6 BPSF, 7 BPSR, 8 WFL, 9 WFR, 10 RPM */
  uint16_t rx_crc_errors;
  uint16_t rx_frames_ok;
  uint16_t tx_frames_dropped;
  uint16_t loop_overruns;
  uint32_t reserved1;
} daq_status_t;

typedef struct PACKED { uint16_t cmd_seq; uint8_t cmd; uint8_t result; uint16_t detail; } daq_ack_t;
typedef struct PACKED { uint8_t test_id; uint8_t result; uint16_t reserved; int32_t value[8]; } daq_test_t;

typedef struct PACKED {
  uint32_t disp_ms;
  int64_t  utc_ms;             /* Unix ms, 0 = unknown */
  uint16_t session_no;
  uint8_t  flags;              /* bit0 gps time valid, bit1 display logging, bit2 pit sync active */
  uint8_t  reserved;
} time_sync_t;

enum { DCMD_LOG_START = 1, DCMD_LOG_STOP, DCMD_PIT_ENTER, DCMD_PIT_EXIT, DCMD_ZERO_TPS, DCMD_CAL_TPS_WOT,
       DCMD_ZERO_BPS, DCMD_IMU_LEVEL, DCMD_TEST_RUN, DCMD_LED, DCMD_SET_FAST_RATE };
typedef struct PACKED { uint16_t cmd_seq; uint8_t cmd; uint8_t arg8; int32_t arg32; } daq_cmd_t;

enum { LM_LAP = 0, LM_SECTOR, LM_PERF_START, LM_BRAKE };
typedef struct PACKED { uint16_t lap_no; uint8_t kind; uint8_t index; uint32_t lap_time_ms; uint32_t disp_ms; } lap_mark_t;

/* ---- SD card files, only between PIT_ENTER and PIT_EXIT ---- */
#define DAQ_FILE_NAME_LEN   16u      /* 8.3 name, NUL padded; names over 13 chars are not offered to the app */
#define DAQ_FILE_DATA_MAX   240u     /* data bytes per DAQ_FILE_DATA frame (9 + 240 <= DAQ_LINK_MAX_PAYLOAD) */
#define DAQ_FILE_READ_MAX   4096u    /* bytes per DAQ_FILE_READ request */
typedef struct PACKED { uint16_t req_id; } daq_file_list_t;                                        /* 2 B */
typedef struct PACKED { uint16_t req_id; uint16_t index, total; uint32_t size; char name[DAQ_FILE_NAME_LEN]; } daq_file_entry_t;   /* 26 B, total 0 = empty */
typedef struct PACKED { uint16_t req_id; char name[DAQ_FILE_NAME_LEN]; } daq_file_open_t;          /* 18 B */
typedef struct PACKED { uint16_t req_id; uint8_t status; uint32_t size; } daq_file_open_resp_t;     /* 7 B: 0 ok, 1 not found, 2 error/not in PIT */
typedef struct PACKED { uint16_t req_id; uint32_t offset; uint16_t len; } daq_file_read_t;          /* 8 B */
typedef struct PACKED { uint16_t req_id; uint32_t offset; uint16_t len; uint8_t status; } daq_file_data_hdr_t;   /* 9 B + len data:
                                     status 0 = more frames follow, 1 = last frame of this request (done or EOF), 2 = error */
typedef struct PACKED { uint16_t req_id; } daq_file_close_t;

#define PROTO_ASSERT(c, m) typedef char proto_assert_##m[(c) ? 1 : -1]
PROTO_ASSERT(sizeof(daq_fast_t) == 32, daq_fast_t);
PROTO_ASSERT(sizeof(daq_slow_t) == 24, daq_slow_t);
PROTO_ASSERT(sizeof(daq_status_t) == 28, daq_status_t);
PROTO_ASSERT(sizeof(daq_ack_t) == 6, daq_ack_t);
PROTO_ASSERT(sizeof(daq_test_t) == 36, daq_test_t);
PROTO_ASSERT(sizeof(time_sync_t) == 16, time_sync_t);
PROTO_ASSERT(sizeof(daq_cmd_t) == 8, daq_cmd_t);
PROTO_ASSERT(sizeof(lap_mark_t) == 12, lap_mark_t);
PROTO_ASSERT(sizeof(daq_file_entry_t) == 26, daq_file_entry_t);
PROTO_ASSERT(sizeof(daq_file_open_t) == 18, daq_file_open_t);
PROTO_ASSERT(sizeof(daq_file_open_resp_t) == 7, daq_file_open_resp_t);
PROTO_ASSERT(sizeof(daq_file_read_t) == 8, daq_file_read_t);
PROTO_ASSERT(sizeof(daq_file_data_hdr_t) == 9, daq_file_data_hdr_t);

#endif /* DAQ_LINK_PROTO_H */
