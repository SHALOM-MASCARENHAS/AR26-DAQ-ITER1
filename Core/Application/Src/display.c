#include "display.h"

/*==============================================================================
 * Display module
 *
 * The 16x2/20x4 I2C LCD has been removed from the DAQ (project decision):
 *   - it was the largest I2C bus user (~25 ms of bus time per text row at
 *     100 kHz, holding the shared bus lock), which delayed sensor acquisition;
 *   - its float snprintf() calls ran concurrently with the logger's, and
 *     newlib-nano is not thread-safe in this build.
 *
 * The Display task is no longer created (see DAQ.ioc / freertos.c). This
 * module is kept as the home for a future non-blocking output (e.g. UART
 * telemetry to a dash or laptop). The LCD driver (Core/Drivers/LCD) is no
 * longer called and is left in the tree for reference only.
 *============================================================================*/

void Display_Init(void)
{
    /* Intentionally empty: no display hardware fitted. */
}

void Display_Task(void)
{
    /* Intentionally empty: no display hardware fitted. */
}
