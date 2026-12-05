#include "health.h"

#include <stddef.h>
#include "stm32f4xx_hal.h"
#include "FreeRTOS.h"
#include "task.h"
#include "i2c_manager.h"

/*==============================================================================
 * Device status
 *============================================================================*/

static DeviceStatus_t deviceStatus[DEVICE_COUNT];
static SystemState_t systemState;

/*==============================================================================
 * Runtime statistics
 *
 * CPU load uses the "idle counter" method with the DWT cycle counter:
 *   - The idle hook runs back-to-back whenever no task is ready. The shortest
 *     gap between two consecutive calls is the cost of one idle-loop pass.
 *   - Any task or ISR that runs in between makes that gap longer.
 *   - idle time ~= (idle passes in window) x (shortest pass)
 *   - load = 1 - idle / window
 * This counts interrupt time as load (unlike per-task run-time stats), which is
 * what we want to see (e.g. the ADC DMA interrupt rate).
 *============================================================================*/

#define HEALTH_MAX_TASKS        8U

static osThreadId_t registeredTasks[HEALTH_MAX_TASKS];
static uint32_t     registeredTaskCount = 0U;

/* Written by the idle hook only. */
static volatile uint32_t idlePasses      = 0U;
static volatile uint32_t idleMinPassCyc  = UINT32_MAX;
static uint32_t          idleLastCyc     = 0U;

/* Written by the acquisition task, consumed by Health_Task. */
static volatile uint32_t acqMaxCyclesWindow = 0U;

/* Published once per Health_Task window, read by the logger. */
static volatile uint32_t cpuLoadPermille  = 0U;
static volatile uint32_t acqMaxUs         = 0U;
static volatile uint32_t stackMinFree     = 0U;

static volatile uint32_t systemFlags      = 0U;

/* Health_Task window bookkeeping. */
static uint32_t windowStartCyc  = 0U;
static uint32_t windowStartIdle = 0U;

static void Health_EnableCycleCounter(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT       = 0U;
    DWT->CTRL        |= DWT_CTRL_CYCCNTENA_Msk;
}

/* Latch why we booted, then clear the RCC flags for the next reset. */
static void Health_CaptureResetCause(void)
{
    const bool powerOn = (__HAL_RCC_GET_FLAG(RCC_FLAG_PORRST) != 0U);

    if (__HAL_RCC_GET_FLAG(RCC_FLAG_SFTRST) != 0U)
    {
        systemFlags |= HEALTH_FLAG_RESET_SOFTWARE;
    }

    if ((__HAL_RCC_GET_FLAG(RCC_FLAG_IWDGRST) != 0U) ||
        (__HAL_RCC_GET_FLAG(RCC_FLAG_WWDGRST) != 0U))
    {
        systemFlags |= HEALTH_FLAG_RESET_WATCHDOG;
    }

    /* On STM32F4 a power-on also sets BORRSTF; only a BOR without POR is a
     * genuine brown-out. */
    if ((__HAL_RCC_GET_FLAG(RCC_FLAG_BORRST) != 0U) && !powerOn)
    {
        systemFlags |= HEALTH_FLAG_RESET_BROWNOUT;
    }

    __HAL_RCC_CLEAR_RESET_FLAGS();
}

/*==============================================================================
 * Public API
 *============================================================================*/

void Health_Init(void)
{
    for (uint32_t i = 0; i < DEVICE_COUNT; i++)
    {
        deviceStatus[i] = DEVICE_UNKNOWN;
    }

    systemState = SYSTEM_INIT;

    Health_CaptureResetCause();
    Health_EnableCycleCounter();

    windowStartCyc  = DWT->CYCCNT;
    windowStartIdle = 0U;
}

void Health_SetDeviceStatus(DeviceId_t device,
                            DeviceStatus_t status)
{
    if (device >= DEVICE_COUNT)
    {
        return;
    }

    deviceStatus[device] = status;

    systemState = SYSTEM_RUNNING;

    for (uint32_t i = 0; i < DEVICE_COUNT; i++)
    {
        if (deviceStatus[i] == DEVICE_ERROR)
        {
            systemState = SYSTEM_DEGRADED;
            return;
        }
    }
}

DeviceStatus_t Health_GetDeviceStatus(DeviceId_t device)
{
    if (device >= DEVICE_COUNT)
    {
        return DEVICE_UNKNOWN;
    }

    return deviceStatus[device];
}

SystemState_t Health_GetSystemState(void)
{
    return systemState;
}

void Health_RegisterTask(osThreadId_t task)
{
    if ((task != NULL) && (registeredTaskCount < HEALTH_MAX_TASKS))
    {
        registeredTasks[registeredTaskCount] = task;
        registeredTaskCount++;
    }
}

void Health_IdleHook(void)
{
    const uint32_t now = DWT->CYCCNT;
    const uint32_t gap = now - idleLastCyc;

    idleLastCyc = now;

    if (gap < idleMinPassCyc)
    {
        idleMinPassCyc = gap;
    }

    idlePasses++;
}

void Health_ReportAcquisitionCycles(uint32_t cycles)
{
    /* Single writer (acquisition task); Health_Task only reads + clears. */
    if (cycles > acqMaxCyclesWindow)
    {
        acqMaxCyclesWindow = cycles;
    }
}

void Health_SetSystemFlag(uint32_t flag)
{
    systemFlags |= flag;
}

/* Called every HEALTH_TASK_PERIOD_MS from the default task. */
void Health_Task(void)
{
    const uint32_t nowCyc    = DWT->CYCCNT;
    const uint32_t passes    = idlePasses;
    const uint32_t minPass   = idleMinPassCyc;
    const uint32_t windowCyc = nowCyc - windowStartCyc;
    const uint32_t idleCnt   = passes - windowStartIdle;

    windowStartCyc  = nowCyc;
    windowStartIdle = passes;

    /*---------------- CPU load ----------------*/
    if ((windowCyc > 0U) && (minPass != UINT32_MAX))
    {
        uint64_t idleCyc = (uint64_t)idleCnt * (uint64_t)minPass;

        if (idleCyc > windowCyc)
        {
            idleCyc = windowCyc;
        }

        cpuLoadPermille =
            (uint32_t)(1000U - ((idleCyc * 1000U) / windowCyc));
    }

    /*---------------- Acquisition worst case ----------------*/
    taskENTER_CRITICAL();
    const uint32_t acqMax = acqMaxCyclesWindow;
    acqMaxCyclesWindow = 0U;
    taskEXIT_CRITICAL();

    acqMaxUs = acqMax / (SystemCoreClock / 1000000U);

    /*---------------- Stack head-room ----------------*/
    uint32_t minFree = UINT32_MAX;

    for (uint32_t i = 0U; i < registeredTaskCount; i++)
    {
        const uint32_t freeWords =
            (uint32_t)uxTaskGetStackHighWaterMark(
                (TaskHandle_t)registeredTasks[i]);

        if (freeWords < minFree)
        {
            minFree = freeWords;
        }
    }

    stackMinFree = (minFree == UINT32_MAX) ? 0U : minFree;

    /*---------------- Sticky I2C recovery flag ----------------*/
    I2C_Stats_t i2c;
    I2C_Mgr_GetStats(&i2c);

    if (i2c.recoveryCount > 0U)
    {
        systemFlags |= HEALTH_FLAG_I2C_RECOVERED;
    }
}

uint32_t Health_GetCpuLoadPermille(void)
{
    return cpuLoadPermille;
}

uint32_t Health_GetAcquisitionMaxUs(void)
{
    return acqMaxUs;
}

uint32_t Health_GetStackMinFreeWords(void)
{
    return stackMinFree;
}

uint32_t Health_GetFaultFlags(void)
{
    uint32_t flags = systemFlags;

    for (uint32_t i = 0U; (i < DEVICE_COUNT) && (i < 16U); i++)
    {
        if (deviceStatus[i] == DEVICE_ERROR)
        {
            flags |= (1UL << i);
        }
    }

    return flags;
}
