/* daq_link.c - see daq_link.h and DAQ_UART_INSTRUCTIONS.md
 *
 * How it works
 *   TX: frames are copied into a ring buffer, DMA2 Stream7 sends it. The DMA interrupt (already
 *       enabled by CubeMX) starts the next piece. Nobody waits for the UART.
 *   RX: DMA2 Stream2 writes every byte into a ring buffer (circular). The link task reads it every 5 ms.
 *   One task of its own, priority AboveNormal: below AcquisitionTask (High), above LoggerTask (Normal),
 *   so an SD write cannot delay the 100 Hz data and the link cannot delay the sensors.
 *   The SD card is only touched from LoggerTask (DaqLink_LoggerHook), because FatFs is not thread safe here.
 *   No USART1 interrupt and no HAL_UART_... call is needed: the driver sets baud, pull-up and DMA mode
 *   itself, so it works with the CubeMX values of the project as they are.
 */
#include "daq_link.h"

#include <math.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "cmsis_os2.h"
#include "app_config.h"
#include "shared_data.h"
#include "health.h"
#include "usart.h"
#include "fatfs.h"

extern DMA_HandleTypeDef hdma_usart1_rx;
extern DMA_HandleTypeDef hdma_usart1_tx;

/*============================= Private defines =============================*/

#define LINK_PERIOD_MS           5U
#define FAST_PERIOD_MS          10U
#define SLOW_PERIOD_MS         100U
#define STATUS_PERIOD_MS      1000U

#define DATA_STALE_MS          250U    /* AcquisitionTask stopped: everything is sent as "no value"    */
#define SAMPLE_LATE_MS          30U    /* newest sample older than this = one missed acquisition loop  */
#define DISPLAY_LOST_MS       3000U
#define PIT_ABORT_MS        120000U    /* display gone during PIT SYNC: go back to logging             */
#define LOG_REOPEN_MS         5000U    /* after PIT SYNC the logger needs a moment for its new file    */
#define RX_GAP_MS               20U    /* a frame that stops half way is thrown away                   */
#define TX_STUCK_MS             50U

#define FRAME_OVERHEAD           7U    /* AA 55 id len len ... crc crc                                 */
#define TX_SIZE               1024U    /* power of two; 20 ms at 500000 baud                           */
#define RX_SIZE               1024U
#define TX_FILE_RESERVE        128U    /* file data always leaves room for STATUS and ACK              */
#define RX_MAX_PAYLOAD          64U    /* longest frame the display sends is 32 bytes                  */

#define ACC_SATURATED_G       15.9f    /* MPU6500 range +-16 g                                         */
#define GYR_SATURATED_DPS   1990.0f    /* +-2000 deg/s                                                 */

/* sensor_ok bits of DAQ_STATUS */
enum { SOK_IMU = 1U << 0, SOK_MUX = 1U << 1, SOK_TEMP0 = 1U << 2, SOK_TEMP1 = 1U << 3, SOK_RIDE = 1U << 4,
       SOK_TPS = 1U << 5, SOK_BPSF = 1U << 6, SOK_BPSR = 1U << 7, SOK_WFL = 1U << 8, SOK_WFR = 1U << 9, SOK_RPM = 1U << 10 };

enum { ACK_OK = 0, ACK_BUSY = 1, ACK_UNSUPPORTED = 2, ACK_FAILED = 3, ACK_BAD_ARG = 4 };
enum { TEST_PASS = 0, TEST_FAIL = 1, TEST_NOT_FITTED = 2, TEST_ID_ALL = 9 };

/*============================= Private data =============================*/

volatile DaqLink_Status_t g_daqLink = { .text = "NOT STARTED" };

/* transmit ring: head written by tasks (in a critical section), tail by the DMA interrupt */
static uint8_t           txRing[TX_SIZE];
static volatile uint16_t txHead, txTail, txChunk;
static volatile bool     txBusy;
static volatile uint32_t txProgress;

static uint8_t  rxRing[RX_SIZE];
static uint16_t rxTail;

typedef struct { uint8_t state, id; uint16_t len, idx, crc, crcRx; uint32_t lastMs; uint8_t buf[RX_MAX_PAYLOAD]; } Parser_t;
static Parser_t parser;

static uint32_t lastRxMs;                    /* last good frame from the display             */
static uint8_t  fastPeriodMs = FAST_PERIOD_MS;
static bool     pitEnded;
static uint32_t pitEndMs;
static bool     seenRpm, seenWheelL, seenWheelR, seenSdOk;
static uint16_t sampleOverruns;
static uint8_t  pitFlagCount;                /* TIME_SYNC frames in a row that disagree with us */

static bool     utcValid;
static int64_t  utcBaseMs;
static uint32_t utcBaseTick;

/* link task <-> LoggerTask */
static volatile bool     pitRequested;       /* written by the link task                     */
static volatile bool     pitActive;          /* written by LoggerTask: log closed, card free */
static volatile uint16_t logFileNumber = INV_U16;
static struct { volatile bool pending; uint8_t id; uint16_t len; uint8_t data[sizeof(daq_file_open_t)]; } fileRequest;

static StaticTask_t linkTcb;
static StackType_t  linkStack[256];

/*============================= CRC and frames =============================*/

/* CRC-16/CCITT-FALSE: poly 0x1021, start 0xFFFF. "123456789" gives 0x29B1. */
static uint16_t Crc16(const uint8_t *data, uint32_t length, uint16_t crc)
{
    while (length-- > 0U)
    {
        crc = (uint16_t)((crc >> 8) | (crc << 8));
        crc ^= *data++;
        crc ^= (uint16_t)((crc & 0xFFU) >> 4);
        crc ^= (uint16_t)(crc << 12);
        crc ^= (uint16_t)((crc & 0xFFU) << 5);
    }
    return crc;
}

static uint16_t TxFree(void)
{
    return (uint16_t)(TX_SIZE - 1U - ((uint16_t)(txHead - txTail) & (TX_SIZE - 1U)));
}

/* Start the DMA on the next piece without a gap in the ring. Call with interrupts masked or from the DMA interrupt. */
static void TxKick(void)
{
    const uint16_t head = txHead;
    const uint16_t tail = txTail;

    if (txBusy || (head == tail))
    {
        return;
    }

    txChunk = (head > tail) ? (uint16_t)(head - tail) : (uint16_t)(TX_SIZE - tail);
    txBusy = true;

    if (HAL_DMA_Start_IT(&hdma_usart1_tx, (uint32_t)&txRing[tail], (uint32_t)&USART1->DR, txChunk) != HAL_OK)
    {
        txBusy = false;                      /* the link task tries again within 5 ms */
    }
}

static void TxDone(DMA_HandleTypeDef *hdma)  /* DMA2 Stream7 interrupt: piece sent, or DMA error (piece lost) */
{
    (void)hdma;
    txTail = (uint16_t)((txTail + txChunk) & (TX_SIZE - 1U));
    txBusy = false;
    txProgress++;
    TxKick();
}

static void TxCopy(uint16_t *head, const uint8_t *src, uint16_t length)
{
    const uint16_t first = (uint16_t)(TX_SIZE - *head);

    if (length <= first)
    {
        memcpy(&txRing[*head], src, length);
    }
    else
    {
        memcpy(&txRing[*head], src, first);
        memcpy(txRing, &src[first], (size_t)length - first);
    }
    *head = (uint16_t)((*head + length) & (TX_SIZE - 1U));
}

/* Queue one complete frame, or nothing at all. Never waits. Callable from any task. */
static bool SendFrame(uint8_t id, const void *payload, uint16_t length, uint16_t reserve)
{
    const uint8_t header[5] = { 0xAAU, 0x55U, id, (uint8_t)length, (uint8_t)(length >> 8) };
    const uint16_t crc = Crc16(payload, length, Crc16(&header[2], 3U, 0xFFFFU));
    const uint8_t trailer[2] = { (uint8_t)crc, (uint8_t)(crc >> 8) };
    bool queued = false;

    taskENTER_CRITICAL();
    if (TxFree() >= (length + FRAME_OVERHEAD + reserve))
    {
        uint16_t head = txHead;
        TxCopy(&head, header, sizeof(header));
        TxCopy(&head, payload, length);
        TxCopy(&head, trailer, sizeof(trailer));
        txHead = head;
        g_daqLink.framesSent++;
        TxKick();
        queued = true;
    }
    taskEXIT_CRITICAL();

    return queued;
}

static void Send(uint8_t id, const void *payload, uint16_t length)
{
    if (!SendFrame(id, payload, length, 0U))
    {
        g_daqLink.framesDropped++;
    }
}

/* File data (LoggerTask only): wait for room, so no piece of a file is lost. */
static bool SendWait(uint8_t id, const void *payload, uint16_t length)
{
    for (uint32_t tries = 0U; tries < 300U; tries++)
    {
        if (SendFrame(id, payload, length, TX_FILE_RESERVE))
        {
            return true;
        }
        if (!pitRequested)
        {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
    g_daqLink.framesDropped++;
    return false;
}

/*============================= UART hardware =============================*/

static void RxStart(void)
{
    (void)HAL_DMA_Abort(&hdma_usart1_rx);
    hdma_usart1_rx.Init.Mode = DMA_CIRCULAR;
    hdma_usart1_rx.Init.Priority = DMA_PRIORITY_MEDIUM;
    (void)HAL_DMA_Init(&hdma_usart1_rx);
    rxTail = 0U;
    parser.state = 0U;
    (void)HAL_DMA_Start(&hdma_usart1_rx, (uint32_t)&USART1->DR, (uint32_t)rxRing, RX_SIZE);
}

static void UartStart(void)
{
    GPIO_InitTypeDef gpio = {0};

    /* RX pull-up: an unplugged cable reads as "idle" and not as noise */
    gpio.Pin = GPIO_PIN_10;
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Pull = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(GPIOA, &gpio);

    USART1->CR1 &= ~USART_CR1_UE;
    USART1->CR1 &= ~(USART_CR1_OVER8 | USART_CR1_M | USART_CR1_PCE | USART_CR1_RXNEIE | USART_CR1_IDLEIE |
                     USART_CR1_TXEIE | USART_CR1_TCIE | USART_CR1_PEIE);
    USART1->CR3 &= ~USART_CR3_EIE;
    USART1->BRR = UART_BRR_SAMPLING16(HAL_RCC_GetPCLK2Freq(), DAQ_LINK_BAUD);   /* 96 MHz: exactly 12.0 */
    USART1->CR3 |= USART_CR3_DMAR | USART_CR3_DMAT;
    USART1->CR1 |= USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;

    hdma_usart1_tx.XferCpltCallback = TxDone;
    hdma_usart1_tx.XferErrorCallback = TxDone;
    hdma_usart1_tx.XferHalfCpltCallback = NULL;

    RxStart();
}

/* Called every 5 ms: restart whatever has stopped. Normally does nothing. */
static void UartSupervise(uint32_t now)
{
    static uint32_t lastProgress, progressMs;

    if (!txBusy || (txProgress != lastProgress))
    {
        lastProgress = txProgress;
        progressMs = now;
        taskENTER_CRITICAL();
        TxKick();
        taskEXIT_CRITICAL();
    }
    else if ((now - progressMs) > TX_STUCK_MS)
    {
        (void)HAL_DMA_Abort(&hdma_usart1_tx);
        taskENTER_CRITICAL();
        txTail = txHead;
        txBusy = false;
        taskEXIT_CRITICAL();
        g_daqLink.txRecoveries++;
        progressMs = now;
    }

    if ((USART1->SR & USART_SR_ORE) != 0U)
    {
        (void)USART1->DR;                    /* SR then DR clears the overrun */
    }
    if ((hdma_usart1_rx.Instance->CR & DMA_SxCR_EN) == 0U)
    {
        RxStart();                           /* a DMA bus error switches the stream off */
    }
}

/*============================= Unit conversion =============================*/

static uint16_t ToU16(float value, float scale)
{
    const float x = value * scale;
    if (!isfinite(x)) { return INV_U16; }
    if (x <= 0.0f)    { return 0U; }
    return (x >= 65534.0f) ? 65534U : (uint16_t)(x + 0.5f);
}

static int16_t ToI16(float value, float scale)
{
    const float x = value * scale;
    if (!isfinite(x))   { return INV_I16; }
    if (x >= 32766.0f)  { return 32766; }
    if (x <= -32767.0f) { return -32767; }
    return (int16_t)((x >= 0.0f) ? (x + 0.5f) : (x - 0.5f));
}

static bool DeviceOk(DeviceId_t device)
{
    return Health_GetDeviceStatus(device) == DEVICE_OK;
}

/* Copy of the shared data. Single values are never torn; AcquisitionTask may be half way through its
 * loop (it waits for I2C), so analog and IMU values can be one 10 ms cycle apart. */
static bool GetData(DAQ_Data_t *data, uint32_t now)
{
    taskENTER_CRITICAL();
    *data = g_daqData;
    taskEXIT_CRITICAL();

    /* signed: AcquisitionTask can run between reading "now" and copying */
    const int32_t age = (int32_t)(now - data->timestamp_ms);
    return (data->timestamp_ms != 0U) && (age <= (int32_t)DATA_STALE_MS);
}

static uint8_t SdState(void)
{
    const DeviceStatus_t sd = Health_GetDeviceStatus(DEVICE_SD_CARD);

    if (pitRequested || pitActive) { return (sd == DEVICE_OK) ? DSD_READY : DSD_NO_CARD; }
    if (sd == DEVICE_OK)           { seenSdOk = true; return DSD_LOGGING; }
    if (pitEnded && ((HAL_GetTick() - pitEndMs) < LOG_REOPEN_MS)) { return DSD_READY; }
    return seenSdOk ? DSD_WRITE_ERR : DSD_NO_CARD;
}

/*============================= Messages to the display =============================*/

static uint8_t FastValid(const DAQ_Data_t *d, bool fresh)
{
    const bool adc = fresh && DeviceOk(DEVICE_ADC);
    const bool imu = fresh && DeviceOk(DEVICE_IMU);
    uint8_t valid = 0U;

    /* Pulse inputs count as fitted after their first pulse. Until then "no value", so the display uses
     * its own inputs instead of a wrong 0. After the first pulse 0 really means standing still. */
    if (d->engineRPM > 0U)            { seenRpm = true; }
    if (d->wheelSpeedLeftHz > 0.0f)   { seenWheelL = true; }
    if (d->wheelSpeedRightHz > 0.0f)  { seenWheelR = true; }

    if (fresh && seenRpm)                                         { valid |= DV_RPM; }
    if (adc && isfinite(d->throttlePercent))                      { valid |= DV_TPS; }
    if (adc && (d->frontBrakeRaw >= DAQ_LINK_BRAKE_MIN_RAW))      { valid |= DV_BPSF; }
    if (adc && (d->rearBrakeRaw >= DAQ_LINK_BRAKE_MIN_RAW))       { valid |= DV_BPSR; }
    if (fresh && seenWheelL)                                      { valid |= DV_WFL; }
    if (fresh && seenWheelR)                                      { valid |= DV_WFR; }
    if (imu && isfinite(d->accelLongitudinal) && isfinite(d->accelLateral) && isfinite(d->accelVertical)) { valid |= DV_ACC; }
    if (imu && isfinite(d->rollRate) && isfinite(d->pitchRate) && isfinite(d->yawRate))                   { valid |= DV_GYR; }
    return valid;
}

static void SendFast(uint32_t now)
{
    static uint16_t seq;
    static bool late;
    DAQ_Data_t d;
    daq_fast_t f;
    const bool fresh = GetData(&d, now);
    const uint8_t valid = FastValid(&d, fresh);
    const bool lateNow = ((int32_t)(now - d.timestamp_ms) > (int32_t)SAMPLE_LATE_MS);

    if (lateNow && !late) { sampleOverruns++; }
    late = lateNow;

    f.seq   = seq++;
    f.t_ms  = d.timestamp_ms;
    f.rpm   = ((valid & DV_RPM) != 0U) ? (uint16_t)((d.engineRPM > 65534U) ? 65534U : d.engineRPM) : INV_U16;
    f.tps_x10   = ((valid & DV_TPS) != 0U)  ? ToU16(d.throttlePercent, 10.0f) : INV_U16;
    f.bps_f_kpa = ((valid & DV_BPSF) != 0U) ? ToU16(d.frontBrakeBar, 100.0f) : INV_U16;      /* bar -> kPa */
    f.bps_r_kpa = ((valid & DV_BPSR) != 0U) ? ToU16(d.rearBrakeBar, 100.0f) : INV_U16;
    f.wheel_fl_hz_x10 = ((valid & DV_WFL) != 0U) ? ToU16(d.wheelSpeedLeftHz, 10.0f) : INV_U16;
    f.wheel_fr_hz_x10 = ((valid & DV_WFR) != 0U) ? ToU16(d.wheelSpeedRightHz, 10.0f) : INV_U16;

    f.ax_mg = f.ay_mg = f.az_mg = INV_I16;
    f.gx_dps_x10 = f.gy_dps_x10 = f.gz_dps_x10 = INV_I16;
    if ((valid & DV_ACC) != 0U)
    {
        f.ax_mg = ToI16(DAQ_LINK_ACC_X(&d), 1000.0f);                                       /* g -> mg */
        f.ay_mg = ToI16(DAQ_LINK_ACC_Y(&d), 1000.0f);
        f.az_mg = ToI16(DAQ_LINK_ACC_Z(&d), 1000.0f);
    }
    if ((valid & DV_GYR) != 0U)
    {
        f.gx_dps_x10 = ToI16(DAQ_LINK_GYR_X(&d), 10.0f);
        f.gy_dps_x10 = ToI16(DAQ_LINK_GYR_Y(&d), 10.0f);
        f.gz_dps_x10 = ToI16(DAQ_LINK_GYR_Z(&d), 10.0f);
    }
    f.valid = valid;

    const uint8_t sd = SdState();
    f.flags = 0U;
    if (sd == DSD_LOGGING)   { f.flags |= DF_LOGGING; }
    if (sd == DSD_WRITE_ERR) { f.flags |= DF_SD_ERROR; }
    if (utcValid)            { f.flags |= DF_TIME_SYNCED; }
    if ((((valid & DV_ACC) != 0U) && ((fabsf(d.accelLongitudinal) > ACC_SATURATED_G) ||
         (fabsf(d.accelLateral) > ACC_SATURATED_G) || (fabsf(d.accelVertical) > ACC_SATURATED_G))) ||
        (((valid & DV_GYR) != 0U) && ((fabsf(d.rollRate) > GYR_SATURATED_DPS) ||
         (fabsf(d.pitchRate) > GYR_SATURATED_DPS) || (fabsf(d.yawRate) > GYR_SATURATED_DPS))))
    {
        f.flags |= DF_IMU_SAT;
    }
    Send(ID_DAQ_FAST, &f, sizeof(f));
}

static void SendSlow(uint32_t now)
{
    static uint16_t seq;
    DAQ_Data_t d;
    daq_slow_t s;
    const bool fresh = GetData(&d, now);
    int16_t left  = (fresh && DeviceOk(DEVICE_MLX90614_LEFT))  ? ToI16(d.tireTempLeft, 10.0f)  : INV_I16;
    int16_t right = (fresh && DeviceOk(DEVICE_MLX90614_RIGHT)) ? ToI16(d.tireTempRight, 10.0f) : INV_I16;

#if DAQ_LINK_SWAP_TEMPS
    const int16_t swap = left; left = right; right = swap;
#endif

    memset(&s, 0, sizeof(s));
    s.seq  = seq++;
    s.t_ms = d.timestamp_ms;
    s.temp_c_x10[0] = left;
    s.temp_c_x10[1] = right;
    s.temp_c_x10[2] = INV_I16;                       /* not fitted */
    s.temp_c_x10[3] = INV_I16;
    s.ride_mm[0] = (fresh && DeviceOk(DEVICE_VL53L0X)) ? ToU16(d.rideHeightMm, 1.0f) : INV_U16;
    s.ride_mm[1] = INV_U16;                          /* not fitted */
    s.imu_temp_c_x10 = (fresh && DeviceOk(DEVICE_IMU)) ? ToI16(d.imuTemperature, 10.0f) : INV_I16;
    s.daq_vdd_mv = INV_U16;                          /* not measured by this firmware */
    Send(ID_DAQ_SLOW, &s, sizeof(s));
}

static uint16_t SensorOk(uint32_t now)
{
    DAQ_Data_t d;
    const bool fresh = GetData(&d, now);
    const uint8_t v = FastValid(&d, fresh);
    uint16_t ok = 0U;

    if ((v & DV_ACC) != 0U)                      { ok |= SOK_IMU; }
    if (DeviceOk(DEVICE_I2C_MUX))                { ok |= SOK_MUX; }
    if (DeviceOk(DEVICE_MLX90614_LEFT))          { ok |= DAQ_LINK_SWAP_TEMPS ? SOK_TEMP1 : SOK_TEMP0; }
    if (DeviceOk(DEVICE_MLX90614_RIGHT))         { ok |= DAQ_LINK_SWAP_TEMPS ? SOK_TEMP0 : SOK_TEMP1; }
    if (DeviceOk(DEVICE_VL53L0X))                { ok |= SOK_RIDE; }
    if ((v & DV_TPS) != 0U)                      { ok |= SOK_TPS; }
    if ((v & DV_BPSF) != 0U)                     { ok |= SOK_BPSF; }
    if ((v & DV_BPSR) != 0U)                     { ok |= SOK_BPSR; }
    if ((v & DV_WFL) != 0U)                      { ok |= SOK_WFL; }
    if ((v & DV_WFR) != 0U)                      { ok |= SOK_WFR; }
    if ((v & DV_RPM) != 0U)                      { ok |= SOK_RPM; }
    return ok;
}

/* Free space from FatFs' own counter (no card access). Unknown until FatFs knows it. */
static uint16_t SdFreeMb(void)
{
    const DWORD freeClusters = SDFatFS.free_clst;

    if ((SDFatFS.fs_type == 0U) || (freeClusters > (SDFatFS.n_fatent - 2U)))
    {
        return INV_U16;
    }
    const uint32_t mb = (uint32_t)(((uint64_t)freeClusters * SDFatFS.csize) / 2048U);        /* 512 B sectors */
    return (mb > 65534U) ? 65534U : (uint16_t)mb;
}

static uint8_t ResetCause(void)
{
    const uint32_t flags = Health_GetFaultFlags();

    if ((flags & HEALTH_FLAG_RESET_WATCHDOG) != 0U) { return 4U; }
    if ((flags & HEALTH_FLAG_RESET_SOFTWARE) != 0U) { return 3U; }
    if ((flags & HEALTH_FLAG_RESET_BROWNOUT) != 0U) { return 5U; }
    return 1U;                                       /* power-on or reset button: health.c does not tell them apart */
}

static void SendStatus(uint32_t now)
{
    daq_status_t s;

    memset(&s, 0, sizeof(s));
    s.proto_ver   = DAQ_LINK_PROTO_VER;
    s.fw_major    = DAQ_LINK_FW_MAJOR;
    s.fw_minor    = DAQ_LINK_FW_MINOR;
    s.reset_cause = ResetCause();
    s.uptime_s    = now / 1000U;
    s.sd_state    = SdState();
    s.sd_free_mb  = SdFreeMb();
    s.log_file_no = logFileNumber;
    s.sensor_ok   = SensorOk(now);
    s.rx_crc_errors = (g_daqLink.crcErrors > 65535U) ? 65535U : (uint16_t)g_daqLink.crcErrors;
    s.rx_frames_ok  = (uint16_t)g_daqLink.framesReceived;
    s.tx_frames_dropped = (g_daqLink.framesDropped > 65535U) ? 65535U : (uint16_t)g_daqLink.framesDropped;
    s.loop_overruns = sampleOverruns;
    Send(ID_DAQ_STATUS, &s, sizeof(s));
}

static int32_t AdcMillivolt(uint16_t raw)
{
    return (int32_t)(((uint32_t)raw * 3300U + 2047U) / 4095U);
}

static bool RunTest(uint8_t test, uint32_t now)
{
    DAQ_Data_t d;
    daq_test_t t;
    const bool fresh = GetData(&d, now);
    const uint16_t ok = SensorOk(now);

    memset(&t, 0, sizeof(t));
    t.test_id = test;
    t.result = TEST_FAIL;

    switch (test)
    {
        case 0:                                      /* RUN DAQ TEST button: everything that can be judged at standstill */
        case TEST_ID_ALL:
        {
            const uint16_t need = SOK_IMU | SOK_MUX | SOK_TEMP0 | SOK_TEMP1 | SOK_RIDE | SOK_TPS | SOK_BPSF | SOK_BPSR;
            const uint8_t sd = SdState();
            t.test_id = TEST_ID_ALL;                 /* the display does not show a test with number 0 */
            t.result = (((ok & need) == need) && ((sd == DSD_LOGGING) || (sd == DSD_READY))) ? TEST_PASS : TEST_FAIL;
            t.value[0] = ok;
            t.value[1] = need & (uint16_t)~ok;       /* the parts that failed */
            t.value[2] = sd;
            break;
        }
        case 1:                                      /* IMU: total acceleration at standstill must be about 1 g */
            if (fresh && ((ok & SOK_IMU) != 0U))
            {
                const float g = sqrtf((d.accelLongitudinal * d.accelLongitudinal) + (d.accelLateral * d.accelLateral) +
                                      (d.accelVertical * d.accelVertical));
                t.value[0] = (int32_t)(g * 1000.0f);
                t.value[1] = ToI16(DAQ_LINK_ACC_X(&d), 1000.0f);
                t.value[2] = ToI16(DAQ_LINK_ACC_Y(&d), 1000.0f);
                t.value[3] = ToI16(DAQ_LINK_ACC_Z(&d), 1000.0f);
                t.result = ((g > 0.85f) && (g < 1.15f)) ? TEST_PASS : TEST_FAIL;
            }
            break;
        case 2:
            t.value[0] = (int32_t)((ok >> 2) & 3U);  /* mux channels with a sensor that answers */
            t.result = ((ok & SOK_MUX) != 0U) ? TEST_PASS : TEST_FAIL;
            break;
        case 3:
            t.value[0] = ToI16(d.tireTempLeft, 10.0f);
            t.value[1] = ToI16(d.tireTempRight, 10.0f);
            t.value[2] = t.value[3] = INV_I16;
            t.result = ((ok & (SOK_TEMP0 | SOK_TEMP1)) == (SOK_TEMP0 | SOK_TEMP1)) ? TEST_PASS : TEST_FAIL;
            break;
        case 4:
            t.value[0] = ToU16(d.rideHeightMm, 1.0f);
            t.value[1] = INV_U16;
            t.result = ((ok & SOK_RIDE) != 0U) ? TEST_PASS : TEST_FAIL;
            break;
        case 5:                                      /* the logger writes all the time: its state is the test */
            t.value[0] = SdState();
            t.value[1] = SdFreeMb();
            t.value[2] = logFileNumber;
            t.result = ((t.value[0] == DSD_LOGGING) || (t.value[0] == DSD_READY)) ? TEST_PASS : TEST_FAIL;
            break;
        case 6:                                      /* pin voltages in mV */
            t.value[0] = AdcMillivolt(d.tpsRaw);
            t.value[1] = AdcMillivolt(d.frontBrakeRaw);
            t.value[2] = AdcMillivolt(d.rearBrakeRaw);
            t.result = (fresh && DeviceOk(DEVICE_ADC)) ? TEST_PASS : TEST_FAIL;
            break;
        case 7:                                      /* pass = pulses were seen on all three since power-on */
            t.value[0] = ToU16(d.wheelSpeedLeftHz, 10.0f);
            t.value[1] = ToU16(d.wheelSpeedRightHz, 10.0f);
            t.value[2] = (int32_t)d.engineRPM;
            t.result = (seenRpm && seenWheelL && seenWheelR) ? TEST_PASS : TEST_FAIL;
            break;
        default:
            return false;
    }
    Send(ID_DAQ_TEST, &t, sizeof(t));
    return true;
}

/*============================= Messages from the display =============================*/

static void PitSet(bool on)
{
    if (on && !g_daqLink.hookInstalled)
    {
        return;                                      /* nobody could close the log file */
    }
    if (pitRequested && !on)
    {
        pitEndMs = HAL_GetTick();
        pitEnded = true;
    }
    pitRequested = on;
    pitFlagCount = 0U;
}

static void OnCommand(const daq_cmd_t *c, uint32_t now)
{
    static daq_ack_t last;
    static uint32_t lastMs;
    static bool haveLast;
    daq_ack_t ack = { c->cmd_seq, c->cmd, ACK_OK, 0U };
    int test = -1;

    /* the display repeats a command when our answer got lost: answer again, do not execute twice */
    if (haveLast && (c->cmd_seq == last.cmd_seq) && (c->cmd == last.cmd) && ((now - lastMs) < 1000U))
    {
        Send(ID_DAQ_ACK, &last, sizeof(last));
        return;
    }
    memcpy((void *)&g_daqLink.lastCommand, c, sizeof(*c));

    switch (c->cmd)
    {
        case DCMD_LOG_START:                         /* this board logs from power-on, always */
            ack.result = (SdState() == DSD_LOGGING) ? ACK_OK : ACK_FAILED;
            ack.detail = logFileNumber;
            break;
        case DCMD_PIT_ENTER:
            PitSet(true);
            ack.result = pitRequested ? ACK_OK : ACK_UNSUPPORTED;
            break;
        case DCMD_PIT_EXIT:
            PitSet(false);
            break;
        case DCMD_TEST_RUN:
            if (c->arg8 <= 7U || c->arg8 == TEST_ID_ALL) { test = c->arg8; }
            else { ack.result = ACK_UNSUPPORTED; }
            break;
        case DCMD_SET_FAST_RATE:
            if ((c->arg8 == 50U) || (c->arg8 == 100U)) { fastPeriodMs = (uint8_t)(1000U / c->arg8); }
            else { ack.result = ACK_BAD_ARG; }
            break;
        case DCMD_LOG_STOP:                          /* refused on purpose: the DAQ always keeps its own log */
        case DCMD_ZERO_TPS:                          /* calibration lives in acquisition.c / app_config.h     */
        case DCMD_CAL_TPS_WOT:
        case DCMD_ZERO_BPS:
        case DCMD_IMU_LEVEL:
        case DCMD_LED:                               /* the LEDs belong to logger.c                           */
        default:
            ack.result = ACK_UNSUPPORTED;
            break;
    }

    last = ack;
    lastMs = now;
    haveLast = true;
    Send(ID_DAQ_ACK, &ack, sizeof(ack));
    if (test >= 0)
    {
        (void)RunTest((uint8_t)test, now);
    }
}

static void OnTimeSync(const time_sync_t *t, uint32_t now)
{
    const bool displayInPit = (t->flags & 4U) != 0U;

    g_daqLink.displaySession = t->session_no;
    if (((t->flags & 1U) != 0U) && (t->utc_ms > 0))
    {
        taskENTER_CRITICAL();
        utcBaseMs = t->utc_ms;
        utcBaseTick = now;
        utcValid = true;
        taskEXIT_CRITICAL();
    }

    /* A PIT command can get lost, or this board can restart during PIT SYNC: two TIME_SYNC in a row decide. */
    if (displayInPit == pitRequested) { pitFlagCount = 0U; }
    else if (++pitFlagCount >= 2U)    { PitSet(displayInPit); }
}

/* Outside PIT SYNC the card belongs to the logger: refuse, never leave the display waiting. */
static void RefuseFile(uint8_t id, const uint8_t *p, uint16_t len)
{
    uint16_t requestId = 0U;

    if (len >= sizeof(requestId)) { memcpy(&requestId, p, sizeof(requestId)); }

    if (id == ID_DAQ_FILE_LIST)
    {
        daq_file_entry_t e;
        memset(&e, 0, sizeof(e));
        e.req_id = requestId;                        /* total = 0: no files */
        Send(ID_DAQ_FILE_ENTRY, &e, sizeof(e));
    }
    else if (id == ID_DAQ_FILE_OPEN)
    {
        const daq_file_open_resp_t r = { requestId, 2U, 0U };
        Send(ID_DAQ_FILE_OPEN_RESP, &r, sizeof(r));
    }
    else if (id == ID_DAQ_FILE_READ)
    {
        daq_file_data_hdr_t h = { requestId, 0U, 0U, 2U };
        if (len >= sizeof(daq_file_read_t)) { memcpy(&h.offset, &p[2], sizeof(h.offset)); }
        Send(ID_DAQ_FILE_DATA, &h, sizeof(h));
    }
}

static void OnFrame(uint8_t id, const uint8_t *p, uint16_t len, uint32_t now)
{
    if ((id >= ID_DAQ_FAST) && (id <= ID_DAQ_FILE_DATA) && (id != ID_DAQ_BER))
    {
        g_daqLink.text = "WIRES JOINED: DAQ SIDE OK"; /* our own frames come back: TX and RX pin work */
        return;
    }

    g_daqLink.framesReceived++;
    lastRxMs = now;

    switch (id)
    {
        case ID_TIME_SYNC:
            if (len >= sizeof(time_sync_t)) { time_sync_t t; memcpy(&t, p, sizeof(t)); OnTimeSync(&t, now); }
            break;
        case ID_DAQ_CMD:
            if (len >= sizeof(daq_cmd_t)) { daq_cmd_t c; memcpy(&c, p, sizeof(c)); OnCommand(&c, now); }
            break;
        case ID_LAP_MARK:
            if (len >= sizeof(lap_mark_t)) { memcpy((void *)&g_daqLink.lastLap, p, sizeof(lap_mark_t)); }
            break;
        case ID_DAQ_FILE_LIST:
        case ID_DAQ_FILE_OPEN:
        case ID_DAQ_FILE_READ:
        case ID_DAQ_FILE_CLOSE:
            if (!pitRequested)
            {
                RefuseFile(id, p, len);
            }
            else if (len <= sizeof(fileRequest.data))
            {
                taskENTER_CRITICAL();                /* a newer request replaces one that was not served yet */
                fileRequest.id = id;
                fileRequest.len = len;
                memcpy(fileRequest.data, p, len);
                fileRequest.pending = true;
                taskEXIT_CRITICAL();
            }
            break;
        default:                                     /* DAQ_BER test pattern and ids of newer versions: ignore */
            break;
    }
}

static void ParseByte(uint8_t b, uint32_t now)
{
    Parser_t *r = &parser;

    if ((r->state != 0U) && ((now - r->lastMs) > RX_GAP_MS)) { r->state = 0U; }
    r->lastMs = now;

    switch (r->state)
    {
        case 0U: if (b == 0xAAU) { r->state = 1U; } break;
        case 1U: r->state = (b == 0x55U) ? 2U : ((b == 0xAAU) ? 1U : 0U); break;
        case 2U: r->id = b; r->crc = Crc16(&b, 1U, 0xFFFFU); r->state = 3U; break;
        case 3U: r->len = b; r->crc = Crc16(&b, 1U, r->crc); r->state = 4U; break;
        case 4U:
            r->len |= (uint16_t)((uint16_t)b << 8);
            r->crc = Crc16(&b, 1U, r->crc);
            r->idx = 0U;
            r->state = (r->len == 0U) ? 6U : 5U;
            if (r->len > RX_MAX_PAYLOAD) { r->state = 0U; g_daqLink.crcErrors++; }
            break;
        case 5U:
            r->buf[r->idx++] = b;
            r->crc = Crc16(&b, 1U, r->crc);
            if (r->idx >= r->len) { r->state = 6U; }
            break;
        case 6U: r->crcRx = b; r->state = 7U; break;
        default:
            r->crcRx |= (uint16_t)((uint16_t)b << 8);
            r->state = 0U;
            if (r->crcRx == r->crc) { OnFrame(r->id, r->buf, r->len, now); }
            else                    { g_daqLink.crcErrors++; }
            break;
    }
}

static void Receive(uint32_t now)
{
    const uint16_t head = (uint16_t)((RX_SIZE - __HAL_DMA_GET_COUNTER(&hdma_usart1_rx)) & (RX_SIZE - 1U));

    while (rxTail != head)
    {
        const uint8_t b = rxRing[rxTail];
        rxTail = (uint16_t)((rxTail + 1U) & (RX_SIZE - 1U));
        ParseByte(b, now);
    }
}

/*============================= Link task =============================*/

static void LinkTask(void *argument)
{
    (void)argument;
    TickType_t wake = xTaskGetTickCount();
    uint32_t fastMs, slowMs, statusMs;

    UartStart();
    fastMs = slowMs = statusMs = HAL_GetTick();
    lastRxMs = fastMs - DISPLAY_LOST_MS - 1U;
    g_daqLink.text = "NO DISPLAY";

    for (;;)
    {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(LINK_PERIOD_MS));
        const uint32_t now = HAL_GetTick();

        UartSupervise(now);
        Receive(now);

        g_daqLink.displayAgeMs = now - lastRxMs;
        g_daqLink.displayPresent = (now - lastRxMs) <= DISPLAY_LOST_MS;
        g_daqLink.pitSync = pitRequested;
        if (pitRequested)                  { g_daqLink.text = "PIT SYNC"; }
        else if (g_daqLink.displayPresent) { g_daqLink.text = "DISPLAY OK"; }
        else if ((now - parser.lastMs) > DISPLAY_LOST_MS) { g_daqLink.text = "NO DISPLAY"; }

        if (pitRequested && ((now - lastRxMs) > PIT_ABORT_MS))
        {
            PitSet(false);                           /* cable pulled during PIT SYNC: log again */
        }

        /* FAST and SLOW stop during PIT SYNC, STATUS never does (the display needs it to keep asking) */
        if ((now - fastMs) >= fastPeriodMs)
        {
            fastMs = ((now - fastMs) > 50U) ? now : (fastMs + fastPeriodMs);
            if (!pitRequested) { SendFast(now); }
        }
        if ((now - slowMs) >= SLOW_PERIOD_MS)
        {
            slowMs = now;
            if (!pitRequested) { SendSlow(now); }
        }
        if ((now - statusMs) >= STATUS_PERIOD_MS)
        {
            statusMs = now;
            SendStatus(now);
        }
    }
}

void DaqLink_Start(void)
{
    static const osThreadAttr_t attributes = {
        .name = "DaqLinkTask",
        .cb_mem = &linkTcb,
        .cb_size = sizeof(linkTcb),
        .stack_mem = linkStack,
        .stack_size = sizeof(linkStack),
        .priority = (osPriority_t)osPriorityAboveNormal,
    };

    Health_RegisterTask(osThreadNew(LinkTask, NULL, &attributes));    /* static memory: cannot fail */
}

bool DaqLink_GetUtcMs(int64_t *utcMs)
{
    bool valid;

    taskENTER_CRITICAL();
    valid = utcValid;
    if (valid) { *utcMs = utcBaseMs + (int64_t)(HAL_GetTick() - utcBaseTick); }
    taskEXIT_CRITICAL();
    return valid;
}

/*============================= SD card files for PIT SYNC (LoggerTask only) =============================*/

static FIL      pitFile;
static bool     pitFileOpen;
static uint8_t  pitBuffer[sizeof(daq_file_data_hdr_t) + DAQ_FILE_DATA_MAX];
static DIR      pitDir;                              /* static: with long names these are too big for the stack */
static FILINFO  pitInfo;

/* 1..13 characters of A-Z a-z 0-9 . _ - (the display adds "D-", its limit is 15) */
static bool NameOk(const char *name)
{
    uint32_t length = 0U;

    for (; name[length] != '\0'; length++)
    {
        const char c = name[length];
        const bool ok = ((c >= 'A') && (c <= 'Z')) || ((c >= 'a') && (c <= 'z')) || ((c >= '0') && (c <= '9')) ||
                        (c == '.') || (c == '_') || (c == '-');
        if (!ok || (length >= 13U) || ((c == '.') && (name[length + 1U] == '.'))) { return false; }
    }
    return length > 0U;
}

/* next file that can be offered; false = end of the directory */
static bool NextFile(void)
{
    while ((f_readdir(&pitDir, &pitInfo) == FR_OK) && (pitInfo.fname[0] != '\0'))
    {
        if (((pitInfo.fattrib & (AM_DIR | AM_HID | AM_SYS)) == 0U) && NameOk(pitInfo.fname)) { return true; }
    }
    return false;
}

static void CloseFile(void)
{
    if (pitFileOpen) { (void)f_close(&pitFile); pitFileOpen = false; }
}

static void ServeList(uint16_t requestId)
{
    daq_file_entry_t e;
    uint16_t total = 0U;

    if (f_opendir(&pitDir, SDPath) == FR_OK)
    {
        while (NextFile()) { total++; }
        (void)f_closedir(&pitDir);
    }

    memset(&e, 0, sizeof(e));
    e.req_id = requestId;
    e.total = total;
    if ((total == 0U) || (f_opendir(&pitDir, SDPath) != FR_OK))
    {
        e.total = 0U;
        (void)SendWait(ID_DAQ_FILE_ENTRY, &e, sizeof(e));
        return;
    }
    for (uint16_t i = 0U; (i < total) && NextFile(); i++)
    {
        e.index = i;
        e.size = (uint32_t)pitInfo.fsize;
        memset(e.name, 0, sizeof(e.name));
        memcpy(e.name, pitInfo.fname, strlen(pitInfo.fname));
        if (!SendWait(ID_DAQ_FILE_ENTRY, &e, sizeof(e))) { break; }
    }
    (void)f_closedir(&pitDir);
}

static void ServeOpen(const uint8_t *data, uint16_t length)
{
    daq_file_open_t q;
    char path[sizeof(SDPath) + DAQ_FILE_NAME_LEN];

    memset(&q, 0, sizeof(q));
    memcpy(&q, data, (length < sizeof(q)) ? length : sizeof(q));
    q.name[DAQ_FILE_NAME_LEN - 1U] = '\0';
    daq_file_open_resp_t r = { q.req_id, 1U, 0U };

    CloseFile();
    if (NameOk(q.name))
    {
        strcpy(path, SDPath);                        /* "0:/" */
        strcat(path, q.name);
        const FRESULT result = f_open(&pitFile, path, FA_READ);
        if (result == FR_OK)
        {
            pitFileOpen = true;
            r.status = 0U;
            r.size = (uint32_t)f_size(&pitFile);
        }
        else if ((result != FR_NO_FILE) && (result != FR_NO_PATH) && (result != FR_INVALID_NAME))
        {
            r.status = 2U;
        }
    }
    (void)SendWait(ID_DAQ_FILE_OPEN_RESP, &r, sizeof(r));
}

static void ServeRead(const uint8_t *data, uint16_t length)
{
    daq_file_read_t q;

    if (length < sizeof(q)) { return; }
    memcpy(&q, data, sizeof(q));
    daq_file_data_hdr_t h = { q.req_id, q.offset, 0U, 2U };

    if (!pitFileOpen || (f_lseek(&pitFile, q.offset) != FR_OK))
    {
        (void)SendWait(ID_DAQ_FILE_DATA, &h, sizeof(h));
        return;
    }

    const uint32_t size = (uint32_t)f_size(&pitFile);
    uint32_t left = (q.len > DAQ_FILE_READ_MAX) ? DAQ_FILE_READ_MAX : q.len;
    if (q.offset >= size)               { left = 0U; }
    else if (left > (size - q.offset))  { left = size - q.offset; }

    do                                               /* at least one frame; the last one has status 1 */
    {
        const UINT want = (left > DAQ_FILE_DATA_MAX) ? DAQ_FILE_DATA_MAX : (UINT)left;
        UINT got = 0U;
        const bool ok = (want == 0U) || ((f_read(&pitFile, &pitBuffer[sizeof(h)], want, &got) == FR_OK) && (got == want));

        left -= want;
        h.len = ok ? (uint16_t)want : 0U;
        h.status = !ok ? 2U : ((left == 0U) ? 1U : 0U);
        memcpy(pitBuffer, &h, sizeof(h));
        if (!SendWait(ID_DAQ_FILE_DATA, pitBuffer, (uint16_t)(sizeof(h) + h.len)) || !ok) { return; }
        h.offset += want;
    } while (left > 0U);
}

/* Number of the open log (DAQ12.CSV -> 12). FatFs has the directory sector of the open file in its buffer
 * after every f_sync, so this only looks there: no card access, nothing changed in logger.c. */
static void FindLogNumber(void)
{
    static DWORD knownEntry;
    static uint32_t knownSector;

    if (SDFile.obj.fs == NULL)
    {
        logFileNumber = INV_U16;
        knownSector = 0U;
        return;
    }
    const uint32_t offset = (uint32_t)(SDFile.dir_ptr - SDFatFS.win);
    if ((SDFile.dir_sect == knownSector) && (offset == knownEntry)) { return; }
    logFileNumber = INV_U16;
    if ((SDFatFS.winsect != SDFile.dir_sect) || (offset > (_MAX_SS - 32U))) { return; }

    const BYTE *entry = SDFile.dir_ptr;              /* 11 characters: "DAQ12   CSV" */
    if (memcmp(entry, "DAQ", 3U) != 0) { return; }
    uint32_t number = 0U;
    for (uint32_t i = 3U; (i < 8U) && (entry[i] >= '0') && (entry[i] <= '9'); i++) { number = (number * 10U) + (entry[i] - '0'); }
    logFileNumber = (number < 65535U) ? (uint16_t)number : INV_U16;
    knownSector = SDFile.dir_sect;
    knownEntry = offset;
}

bool DaqLink_LoggerHook(void)
{
    uint8_t  id = 0U;
    uint16_t length = 0U;
    uint8_t  data[sizeof(fileRequest.data)];

    g_daqLink.hookInstalled = true;

    if (!pitRequested)
    {
        if (pitActive)
        {
            /* The logger still believes its file is open. Its next write fails, and its own error handling
             * mounts the card again and starts the next DAQn.CSV. */
            CloseFile();
            pitActive = false;
        }
        FindLogNumber();
        return false;
    }

    if (!pitActive)
    {
        if (SDFile.obj.fs != NULL) { (void)f_close(&SDFile); }        /* the log is complete on the card */
        taskENTER_CRITICAL();
        fileRequest.pending = false;
        taskEXIT_CRITICAL();
        pitActive = true;
    }

    taskENTER_CRITICAL();
    if (fileRequest.pending)
    {
        id = fileRequest.id;
        length = fileRequest.len;
        memcpy(data, fileRequest.data, length);
        fileRequest.pending = false;
    }
    taskEXIT_CRITICAL();

    switch (id)
    {
        case ID_DAQ_FILE_LIST:
        {
            uint16_t requestId = 0U;
            if (length >= sizeof(requestId)) { memcpy(&requestId, data, sizeof(requestId)); }
            ServeList(requestId);
            break;
        }
        case ID_DAQ_FILE_OPEN:  ServeOpen(data, length); break;
        case ID_DAQ_FILE_READ:  ServeRead(data, length); break;
        case ID_DAQ_FILE_CLOSE: CloseFile(); break;
        default:                vTaskDelay(pdMS_TO_TICKS(2U)); break;
    }
    return true;
}
