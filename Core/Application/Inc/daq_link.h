/* daq_link.h - UART link from the DAQ PCB to the display PCB (USART1, 500000 baud, 8N1).
 *
 * The link only READS the DAQ data (g_daqData, Health_...). It never changes a measurement, never
 * blocks the acquisition and keeps running when the display is not connected.
 *
 * Two hooks in Core/Src/freertos.c, both inside USER CODE sections, nothing else:
 *   1. USER CODE BEGIN RTOS_THREADS:    DaqLink_Start();
 *   2. first line of the LoggerTask loop: if (DaqLink_LoggerHook()) continue;
 */
#ifndef DAQ_LINK_H
#define DAQ_LINK_H

#include <stdbool.h>
#include <stdint.h>
#include "daq_link_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/*============================= Settings =============================*/

#define DAQ_LINK_FW_MAJOR          1U      /* your firmware version, shown on the display */
#define DAQ_LINK_FW_MINOR          0U

/* IMU: the display needs +x = forward, +y = left, +z = up. If the board is mounted another way,
 * change only these six lines (example: sensor X points backwards -> ACC_X (-(d)->accelLongitudinal)
 * and GYR_X (-(d)->rollRate)). If acquisition.c already corrects the axes, leave them as they are. */
#define DAQ_LINK_ACC_X(d)          ((d)->accelLongitudinal)
#define DAQ_LINK_ACC_Y(d)          ((d)->accelLateral)
#define DAQ_LINK_ACC_Z(d)          ((d)->accelVertical)
#define DAQ_LINK_GYR_X(d)          ((d)->rollRate)
#define DAQ_LINK_GYR_Y(d)          ((d)->pitchRate)
#define DAQ_LINK_GYR_Z(d)          ((d)->yawRate)

#define DAQ_LINK_SWAP_TEMPS        0       /* 1 = left and right tyre temperature are exchanged */

/* A 0.5..4.5 V brake sensor never gives less than 0.5 V. Below 0.25 V (310 counts) it is unplugged. */
#define DAQ_LINK_BRAKE_MIN_RAW     310U

/*============================= Live status (watch g_daqLink in Live Expressions) =============================*/

typedef struct
{
    const char *text;            /* "DISPLAY OK", "NO DISPLAY", "WIRES JOINED: DAQ SIDE OK", "PIT SYNC" */
    uint32_t   framesSent;       /* +100 per second or more                                             */
    uint32_t   framesReceived;   /* from the display, at least +1 per second                            */
    uint32_t   crcErrors;        /* must stay 0                                                         */
    uint32_t   framesDropped;    /* transmit buffer full, must stay 0                                   */
    uint32_t   txRecoveries;     /* transmit DMA had to be restarted, must stay 0                       */
    uint32_t   displayAgeMs;     /* time since the last good frame of the display                       */
    bool       displayPresent;   /* a frame arrived in the last 3 s                                     */
    bool       pitSync;          /* the display is reading the SD card, logging paused                  */
    bool       hookInstalled;    /* false = the LoggerTask line is missing                              */
    uint16_t   displaySession;   /* session number of the display's own log file                        */
    lap_mark_t lastLap;          /* last lap / sector event from the display                            */
    daq_cmd_t  lastCommand;
} DaqLink_Status_t;

extern volatile DaqLink_Status_t g_daqLink;

/*============================= API =============================*/

void DaqLink_Start(void);        /* creates the link task; call once from MX_FREERTOS_Init               */
bool DaqLink_LoggerHook(void);   /* call first in every LoggerTask pass; true = skip the logger this pass */

/* GPS time from the display, Unix ms (UTC). false = no GPS time received yet. */
bool DaqLink_GetUtcMs(int64_t *utcMs);

#ifdef __cplusplus
}
#endif

#endif /* DAQ_LINK_H */
