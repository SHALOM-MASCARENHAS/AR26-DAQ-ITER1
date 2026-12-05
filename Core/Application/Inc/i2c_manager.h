#ifndef I2C_MANAGER_H
#define I2C_MANAGER_H

#ifdef __cplusplus
extern "C" {
#endif

/*==============================================================================
 * I2C1 bus manager
 *
 * Single point of access to the shared I2C1 bus (MPU6500, VL53L0X, TCA9548A and
 * the devices behind it).
 *
 *  - Bus lock with a BOUNDED wait (never osWaitForever).
 *  - Every transfer uses a bounded HAL timeout (never HAL_MAX_DELAY).
 *  - On a bus-level fault (timeout, BUSY, bus error, arbitration lost) the bus
 *    is recovered: 9 SCL pulses + STOP + peripheral reset, as recommended for
 *    the STM32F4 I2C "BUSY flag stuck" condition (ST errata ES0287).
 *  - A NACK (device absent) is a normal, recoverable sensor fault: it is counted
 *    but does NOT trigger bus recovery.
 *
 * Before the scheduler starts (Acquisition_Init), the lock is a no-op because
 * only one context exists.
 *============================================================================*/

#include <stdbool.h>
#include <stdint.h>
#include "stm32f4xx_hal.h"

/* Bounded wait for the bus lock. Long enough for the longest legal sequence
 * (mux select + 14-byte read + mux deselect is ~3 ms at 100 kHz). */
#define I2C_LOCK_TIMEOUT_MS        20U

/* HAL timeout = base + per-byte budget. One byte at 100 kHz is ~0.09 ms, so
 * this is >10x margin while still bounding a stuck transfer to a few ms. */
#define I2C_TIMEOUT_BASE_MS         5U
#define I2C_TIMEOUT_PER_BYTE_MS     1U

typedef struct
{
    uint32_t errorCount;     /* every failed transfer, including NACK        */
    uint32_t nackCount;      /* device did not acknowledge                   */
    uint32_t recoveryCount;  /* bus recoveries performed                     */
    uint32_t lockTimeouts;   /* I2C_Lock() gave up waiting                   */
} I2C_Stats_t;

/* Call once from MX_FREERTOS_Init (creates the mutex). */
void I2C_Manager_Init(void);

/* Bounded bus lock. Returns false if the bus could not be acquired; the caller
 * must then skip the transaction and NOT call I2C_Unlock(). */
bool I2C_Lock(void);
void I2C_Unlock(void);

/* Bounded transfers on I2C1. Addresses are HAL style (7-bit << 1). */
HAL_StatusTypeDef I2C_Mgr_Transmit(uint16_t devAddr,
                                   uint8_t *data,
                                   uint16_t length);

HAL_StatusTypeDef I2C_Mgr_Receive(uint16_t devAddr,
                                  uint8_t *data,
                                  uint16_t length);

HAL_StatusTypeDef I2C_Mgr_MemRead(uint16_t devAddr,
                                  uint8_t reg,
                                  uint8_t *data,
                                  uint16_t length);

HAL_StatusTypeDef I2C_Mgr_MemWrite(uint16_t devAddr,
                                   uint8_t reg,
                                   uint8_t *data,
                                   uint16_t length);

/* Force a bus recovery (also called internally on bus-level faults). */
void I2C_Mgr_RecoverBus(void);

/* Snapshot of the counters (32-bit reads, safe from any task). */
void I2C_Mgr_GetStats(I2C_Stats_t *stats);

#ifdef __cplusplus
}
#endif

#endif
