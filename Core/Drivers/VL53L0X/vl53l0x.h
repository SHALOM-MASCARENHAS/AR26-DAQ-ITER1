#ifndef VL53L0X_H
#define VL53L0X_H

#ifdef __cplusplus
extern "C" {
#endif

#include "main.h"
#include <stdint.h>

/* Status codes */
typedef enum
{
    VL53L0X_OK = 0,
    VL53L0X_ERROR,
    VL53L0X_TIMEOUT,
    VL53L0X_NOT_PRESENT,
    VL53L0X_NOT_READY,      /* continuous mode: no new sample yet (normal)   */
    VL53L0X_RANGE_INVALID   /* sample ready but out of range / low signal    */
} VL53L0X_Status_t;

/**
 * @brief Initialize the VL53L0X sensor.
 *
 * @param hi2c Pointer to the I2C peripheral used by the sensor.
 * @return VL53L0X_Status_t
 */
VL53L0X_Status_t VL53L0X_Init(I2C_HandleTypeDef *hi2c);

/**
 * @brief Set the timing budget and start back-to-back continuous ranging.
 *
 * Call once after VL53L0X_Init(). The sensor then ranges on its own; read
 * results with VL53L0X_Poll(). A new sample is available every ~budget_us.
 *
 * @param budget_us Measurement timing budget in microseconds (>= 20000).
 * @return VL53L0X_Status_t
 */
VL53L0X_Status_t VL53L0X_StartContinuous(uint32_t budget_us);

/**
 * @brief Non-blocking read of the latest continuous-mode sample.
 *
 * Costs one register read (~0.4 ms at 100 kHz) when no sample is ready, and
 * ~2-3 ms of bus time when a sample is ready. Never waits for a measurement.
 *
 * @param distance_mm Updated only when VL53L0X_OK is returned.
 * @return VL53L0X_OK, VL53L0X_NOT_READY, VL53L0X_RANGE_INVALID,
 *         VL53L0X_NOT_PRESENT (not initialised) or VL53L0X_ERROR (bus fault).
 */
VL53L0X_Status_t VL53L0X_Poll(uint16_t *distance_mm);

/**
 * @brief Read a single distance measurement (BLOCKING, ~35 ms).
 *
 * Kept for bench diagnostics only. Do not call from the acquisition loop.
 *
 * @param distance_mm Pointer to store measured distance in millimetres.
 * @return VL53L0X_Status_t
 */
VL53L0X_Status_t VL53L0X_ReadDistance(uint16_t *distance_mm);

#ifdef __cplusplus
}
#endif

#endif /* VL53L0X_H */
