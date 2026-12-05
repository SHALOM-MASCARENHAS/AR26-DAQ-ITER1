#ifndef HEALTH_H
#define HEALTH_H

#ifdef __cplusplus
extern "C" {
#endif

#include "app_types.h"
#include "cmsis_os2.h"

/*=============================
    Device IDs
=============================*/

typedef enum
{
    DEVICE_ADC = 0,
    DEVICE_SD_CARD,
    DEVICE_LCD,
    DEVICE_IMU,
    DEVICE_RTC,
    DEVICE_VL53L0X,
    DEVICE_MLX90614_LEFT,
    DEVICE_MLX90614_RIGHT,
    DEVICE_I2C_MUX,
    DEVICE_ECU_UART,
	DEVICE_WHEEL_LEFT,
	DEVICE_WHEEL_RIGHT,
	DEVICE_ENGINE_RPM,

    DEVICE_COUNT

} DeviceId_t;

/*=============================
    API
=============================*/

/*=============================
    Fault flags (FaultFlags log column)

    bits  0..15 : one bit per DeviceId_t in DEVICE_ERROR state
    bits 16..31 : system flags below
=============================*/

#define HEALTH_FLAG_STACK_OVERFLOW   (1UL << 16)  /* hook hit (pre-reset)        */
#define HEALTH_FLAG_MALLOC_FAILED    (1UL << 17)  /* RTOS object creation failed */
#define HEALTH_FLAG_RESET_SOFTWARE   (1UL << 18)  /* last reset: NVIC_SystemReset
                                                     (stack overflow recovery)   */
#define HEALTH_FLAG_RESET_WATCHDOG   (1UL << 19)  /* last reset: IWDG / WWDG     */
#define HEALTH_FLAG_RESET_BROWNOUT   (1UL << 20)  /* last reset: supply dip      */
#define HEALTH_FLAG_I2C_RECOVERED    (1UL << 21)  /* >=1 I2C bus recovery so far */

/*=============================
    API
=============================*/

void Health_Init(void);
void Health_Task(void);

/* Runtime statistics (Step 0: measure before optimising). */
void Health_RegisterTask(osThreadId_t task);
void Health_IdleHook(void);                    /* from vApplicationIdleHook   */
void Health_ReportAcquisitionCycles(uint32_t cycles);
void Health_SetSystemFlag(uint32_t flag);       /* ISR/hook safe (single OR)  */

uint32_t Health_GetCpuLoadPermille(void);       /* 0..1000, last 500 ms window */
uint32_t Health_GetAcquisitionMaxUs(void);      /* worst loop time, last window*/
uint32_t Health_GetStackMinFreeWords(void);     /* min over registered tasks   */
uint32_t Health_GetFaultFlags(void);

void Health_SetDeviceStatus(DeviceId_t device,
                            DeviceStatus_t status);

DeviceStatus_t Health_GetDeviceStatus(DeviceId_t device);

SystemState_t Health_GetSystemState(void);

#ifdef __cplusplus
}
#endif

#endif
