#include "vl53l0x.h"

#include "vl53l0x_api.h"

static VL53L0X_Dev_t vl53l0x_dev;
static VL53L0X_DEV Dev = &vl53l0x_dev;

/* Set only after a fully successful VL53L0X_Init(); prevents bus traffic to
 * an absent or half-initialised sensor. */
static uint8_t initialised = 0U;
static uint8_t continuousRunning = 0U;

VL53L0X_Status_t VL53L0X_Init(I2C_HandleTypeDef *hi2c)
{
    VL53L0X_Error status;

    uint32_t refSpadCount;
    uint8_t isApertureSpads;
    uint8_t VhvSettings;
    uint8_t PhaseCal;

    if (hi2c == NULL)
    {
        return VL53L0X_ERROR;
    }

    initialised = 0U;
    continuousRunning = 0U;

    Dev->I2cHandle = hi2c;
    Dev->I2cDevAddr = 0x52;

    status = VL53L0X_DataInit(Dev);
    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    status = VL53L0X_StaticInit(Dev);
    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    status = VL53L0X_PerformRefCalibration(
        Dev,
        &VhvSettings,
        &PhaseCal);
    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    status = VL53L0X_PerformRefSpadManagement(
        Dev,
        &refSpadCount,
        &isApertureSpads);
    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    status = VL53L0X_SetDeviceMode(
        Dev,
        VL53L0X_DEVICEMODE_SINGLE_RANGING);
    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    initialised = 1U;

    return VL53L0X_OK;
}

VL53L0X_Status_t VL53L0X_StartContinuous(uint32_t budget_us)
{
    VL53L0X_Error status;

    if (initialised == 0U)
    {
        return VL53L0X_NOT_PRESENT;
    }

    status = VL53L0X_SetMeasurementTimingBudgetMicroSeconds(Dev, budget_us);
    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    /* Back-to-back mode: a new measurement starts as soon as the previous
     * one ends, so the sample period equals the timing budget. */
    status = VL53L0X_SetDeviceMode(Dev, VL53L0X_DEVICEMODE_CONTINUOUS_RANGING);
    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    status = VL53L0X_StartMeasurement(Dev);
    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    continuousRunning = 1U;

    return VL53L0X_OK;
}

VL53L0X_Status_t VL53L0X_Poll(uint16_t *distance_mm)
{
    VL53L0X_Error status;
    VL53L0X_RangingMeasurementData_t rangingData;
    uint8_t dataReady = 0U;

    if (distance_mm == NULL)
    {
        return VL53L0X_ERROR;
    }

    if ((initialised == 0U) || (continuousRunning == 0U))
    {
        return VL53L0X_NOT_PRESENT;
    }

    /* One register read: RESULT_INTERRUPT_STATUS. */
    status = VL53L0X_GetMeasurementDataReady(Dev, &dataReady);

    if (status == VL53L0X_ERROR_RANGE_ERROR)
    {
        /* Device flagged a range error for this sample: discard it and
         * re-arm, the bus itself is fine. */
        (void)VL53L0X_ClearInterruptMask(Dev, 0);
        return VL53L0X_RANGE_INVALID;
    }

    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    if (dataReady == 0U)
    {
        return VL53L0X_NOT_READY;
    }

    status = VL53L0X_GetRangingMeasurementData(Dev, &rangingData);

    /* Always clear the interrupt so the next sample can be flagged. */
    if (VL53L0X_ClearInterruptMask(Dev, 0) != VL53L0X_ERROR_NONE)
    {
        status = VL53L0X_ERROR_CONTROL_INTERFACE;
    }

    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    if (rangingData.RangeStatus != 0U)
    {
        /* Sigma / signal / phase fail: valid communication, invalid range
         * (e.g. target out of range). Not a device fault. */
        return VL53L0X_RANGE_INVALID;
    }

    *distance_mm = rangingData.RangeMilliMeter;

    return VL53L0X_OK;
}

VL53L0X_Status_t VL53L0X_ReadDistance(uint16_t *distance_mm)
{
    VL53L0X_Error status;
    VL53L0X_RangingMeasurementData_t rangingData;

    if (distance_mm == NULL)
    {
        return VL53L0X_ERROR;
    }

    if (initialised == 0U)
    {
        return VL53L0X_NOT_PRESENT;
    }

    status = VL53L0X_PerformSingleRangingMeasurement(Dev, &rangingData);

    if (status != VL53L0X_ERROR_NONE)
    {
        return VL53L0X_ERROR;
    }

    if (rangingData.RangeStatus != 0)
    {
        return VL53L0X_ERROR;
    }

    *distance_mm = rangingData.RangeMilliMeter;

    return VL53L0X_OK;
}
