#include "i2c_manager.h"

#include "cmsis_os2.h"
#include "FreeRTOS.h"
#include "task.h"
#include "i2c.h"

/*==============================================================================
 * Hardware binding
 *
 * I2C1 pins as configured by CubeMX in i2c.c (HAL_I2C_MspInit):
 *   PB6 -> I2C1_SCL, PB7 -> I2C1_SDA, open-drain, external pull-ups.
 * If the pins are ever moved in CubeMX, update these two lines.
 *============================================================================*/

#define I2C_BUS_HANDLE        (&hi2c1)
#define I2C_SCL_PORT          GPIOB
#define I2C_SCL_PIN           GPIO_PIN_6
#define I2C_SDA_PORT          GPIOB
#define I2C_SDA_PIN           GPIO_PIN_7

/* 100 kHz bus -> 5 us half period for the manual recovery clock. */
#define I2C_RECOVERY_HALF_PERIOD_US   5U
#define I2C_RECOVERY_CLOCKS           9U
/* Max time a slave may stretch SCL during recovery before we give up. */
#define I2C_RECOVERY_STRETCH_US     100U

/*==============================================================================
 * Private data
 *============================================================================*/

static osMutexId_t i2cMutex = NULL;

static const osMutexAttr_t i2cMutexAttributes =
{
    .name = "I2CMutex"
};

/* Written only by the bus owner while holding the lock; read as 32-bit words
 * (atomic on Cortex-M4) by the health/logger tasks. */
static volatile I2C_Stats_t stats;

/*==============================================================================
 * Private helpers
 *============================================================================*/

static bool I2C_SchedulerRunning(void)
{
    return (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);
}

/* Busy-wait in microseconds using the DWT cycle counter.
 * Only used inside bus recovery (~100 us total, rare event). */
static void I2C_DelayUs(uint32_t us)
{
    const uint32_t start  = DWT->CYCCNT;
    const uint32_t cycles = us * (SystemCoreClock / 1000000U);

    while ((DWT->CYCCNT - start) < cycles)
    {
    }
}

static void I2C_EnableCycleCounter(void)
{
    /* Idempotent: also enabled by the health module for CPU-load stats. */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL        |= DWT_CTRL_CYCCNTENA_Msk;
}

static uint32_t I2C_TimeoutFor(uint16_t length)
{
    return I2C_TIMEOUT_BASE_MS + ((uint32_t)length * I2C_TIMEOUT_PER_BYTE_MS);
}

/* Classify a failed transfer and recover the bus when needed. */
static HAL_StatusTypeDef I2C_HandleResult(HAL_StatusTypeDef status)
{
    if (status == HAL_OK)
    {
        return HAL_OK;
    }

    stats.errorCount++;

    const uint32_t err = HAL_I2C_GetError(I2C_BUS_HANDLE);

    if ((status == HAL_ERROR) && (err == HAL_I2C_ERROR_AF))
    {
        /* Plain NACK: device absent or busy. HAL already issued STOP,
         * the bus is healthy, no recovery required. */
        stats.nackCount++;
        return status;
    }

    /* HAL_TIMEOUT, HAL_BUSY (BUSY flag stuck), bus error, arbitration lost,
     * overrun: the bus or the peripheral state is suspect. */
    I2C_Mgr_RecoverBus();

    return status;
}

/*==============================================================================
 * Public API
 *============================================================================*/

void I2C_Manager_Init(void)
{
    I2C_EnableCycleCounter();
    i2cMutex = osMutexNew(&i2cMutexAttributes);
}

bool I2C_Lock(void)
{
    /* Before the scheduler starts only main() runs: no lock needed. */
    if (!I2C_SchedulerRunning() || (i2cMutex == NULL))
    {
        return true;
    }

    const uint32_t ticks =
        (I2C_LOCK_TIMEOUT_MS * osKernelGetTickFreq()) / 1000U;

    if (osMutexAcquire(i2cMutex, (ticks == 0U) ? 1U : ticks) != osOK)
    {
        stats.lockTimeouts++;
        return false;
    }

    return true;
}

void I2C_Unlock(void)
{
    if (I2C_SchedulerRunning() && (i2cMutex != NULL))
    {
        (void)osMutexRelease(i2cMutex);
    }
}

HAL_StatusTypeDef I2C_Mgr_Transmit(uint16_t devAddr,
                                   uint8_t *data,
                                   uint16_t length)
{
    return I2C_HandleResult(
        HAL_I2C_Master_Transmit(I2C_BUS_HANDLE, devAddr, data, length,
                                I2C_TimeoutFor(length)));
}

HAL_StatusTypeDef I2C_Mgr_Receive(uint16_t devAddr,
                                  uint8_t *data,
                                  uint16_t length)
{
    return I2C_HandleResult(
        HAL_I2C_Master_Receive(I2C_BUS_HANDLE, devAddr, data, length,
                               I2C_TimeoutFor(length)));
}

HAL_StatusTypeDef I2C_Mgr_MemRead(uint16_t devAddr,
                                  uint8_t reg,
                                  uint8_t *data,
                                  uint16_t length)
{
    return I2C_HandleResult(
        HAL_I2C_Mem_Read(I2C_BUS_HANDLE, devAddr, reg, I2C_MEMADD_SIZE_8BIT,
                         data, length, I2C_TimeoutFor(length + 1U)));
}

HAL_StatusTypeDef I2C_Mgr_MemWrite(uint16_t devAddr,
                                   uint8_t reg,
                                   uint8_t *data,
                                   uint16_t length)
{
    return I2C_HandleResult(
        HAL_I2C_Mem_Write(I2C_BUS_HANDLE, devAddr, reg, I2C_MEMADD_SIZE_8BIT,
                          data, length, I2C_TimeoutFor(length + 1U)));
}

/**
 * Bus recovery. Caller must hold the bus lock (or be pre-scheduler).
 *
 * 1. Release the peripheral and take SCL/SDA as open-drain GPIO.
 * 2. Clock SCL up to 9 times until the slave releases SDA (a slave stuck
 *    mid-byte needs at most 9 clocks to finish and see a NACK).
 * 3. Generate a STOP condition.
 * 4. Re-initialise I2C1 (HAL_I2C_Init performs SWRST, which clears a stuck
 *    BUSY flag) and restore the alternate-function pin mux via MspInit.
 */
void I2C_Mgr_RecoverBus(void)
{
    GPIO_InitTypeDef gpio = {0};

    stats.recoveryCount++;

    I2C_EnableCycleCounter();

    (void)HAL_I2C_DeInit(I2C_BUS_HANDLE);

    __HAL_RCC_GPIOB_CLK_ENABLE();

    HAL_GPIO_WritePin(I2C_SCL_PORT, I2C_SCL_PIN, GPIO_PIN_SET);
    HAL_GPIO_WritePin(I2C_SDA_PORT, I2C_SDA_PIN, GPIO_PIN_SET);

    gpio.Mode  = GPIO_MODE_OUTPUT_OD;
    gpio.Pull  = GPIO_NOPULL;            /* external pull-ups on the bus */
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;

    gpio.Pin = I2C_SCL_PIN;
    HAL_GPIO_Init(I2C_SCL_PORT, &gpio);
    gpio.Pin = I2C_SDA_PIN;
    HAL_GPIO_Init(I2C_SDA_PORT, &gpio);

    I2C_DelayUs(I2C_RECOVERY_HALF_PERIOD_US);

    for (uint32_t i = 0U; i < I2C_RECOVERY_CLOCKS; i++)
    {
        if (HAL_GPIO_ReadPin(I2C_SDA_PORT, I2C_SDA_PIN) == GPIO_PIN_SET)
        {
            break;  /* slave released SDA */
        }

        HAL_GPIO_WritePin(I2C_SCL_PORT, I2C_SCL_PIN, GPIO_PIN_RESET);
        I2C_DelayUs(I2C_RECOVERY_HALF_PERIOD_US);
        HAL_GPIO_WritePin(I2C_SCL_PORT, I2C_SCL_PIN, GPIO_PIN_SET);

        /* Honour clock stretching, but bounded. */
        for (uint32_t t = 0U;
             (t < I2C_RECOVERY_STRETCH_US) &&
             (HAL_GPIO_ReadPin(I2C_SCL_PORT, I2C_SCL_PIN) == GPIO_PIN_RESET);
             t++)
        {
            I2C_DelayUs(1U);
        }

        I2C_DelayUs(I2C_RECOVERY_HALF_PERIOD_US);
    }

    /* STOP: SDA rising while SCL is high. */
    HAL_GPIO_WritePin(I2C_SCL_PORT, I2C_SCL_PIN, GPIO_PIN_RESET);
    I2C_DelayUs(I2C_RECOVERY_HALF_PERIOD_US);
    HAL_GPIO_WritePin(I2C_SDA_PORT, I2C_SDA_PIN, GPIO_PIN_RESET);
    I2C_DelayUs(I2C_RECOVERY_HALF_PERIOD_US);
    HAL_GPIO_WritePin(I2C_SCL_PORT, I2C_SCL_PIN, GPIO_PIN_SET);
    I2C_DelayUs(I2C_RECOVERY_HALF_PERIOD_US);
    HAL_GPIO_WritePin(I2C_SDA_PORT, I2C_SDA_PIN, GPIO_PIN_SET);
    I2C_DelayUs(I2C_RECOVERY_HALF_PERIOD_US);

    /* MspInit re-applies AF4 open-drain on PB6/PB7 and re-enables the IRQs.
     * A failure here is left to the next transfer (it will fail fast and
     * trigger another recovery); never Error_Handler() for a bus fault. */
    (void)HAL_I2C_Init(I2C_BUS_HANDLE);
}

void I2C_Mgr_GetStats(I2C_Stats_t *out)
{
    if (out == NULL)
    {
        return;
    }

    out->errorCount    = stats.errorCount;
    out->nackCount     = stats.nackCount;
    out->recoveryCount = stats.recoveryCount;
    out->lockTimeouts  = stats.lockTimeouts;
}
