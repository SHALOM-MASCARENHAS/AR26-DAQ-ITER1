#include "display.h"
#include "lcd_i2c.h"
#include "shared_data.h"
#include "app_config.h"

#include <stdio.h>
#include <string.h>
#include <stdint.h>

/*----------------------------------------------------------
 * Display States
 *---------------------------------------------------------*/

typedef enum
{
    DISPLAY_BOOT_ARION = 0,
    DISPLAY_BOOT_ARION_HOLD,
    DISPLAY_BOOT_READY,
    DISPLAY_BOOT_READY_HOLD,
    DISPLAY_DASHBOARD

} DisplayState_t;

/*----------------------------------------------------------
 * Private Variables
 *---------------------------------------------------------*/

static DisplayState_t displayState;

static uint32_t lastUpdate;
static uint32_t stateStart;
static uint32_t lastAnimation;

static uint8_t animationCol;
static uint8_t displayReady;

static const char arionText[] = "TEAM ARION";
static const char readyText[] = "WE BUILD WE RACE";

/*----------------------------------------------------------
 * Private Functions
 *---------------------------------------------------------*/

static void Display_ShowBootText(const char *text)
{
    uint8_t length;
    uint8_t visibleLength;
    char buffer[21];

    length = (uint8_t)strlen(text);

    LCD_Clear();

    if (animationCol >= 20U)
    {
        return;
    }

    visibleLength = length;

    if (visibleLength > (20U - animationCol))
    {
        visibleLength = 20U - animationCol;
    }

    memset(buffer, 0, sizeof(buffer));

    memcpy(buffer, text, visibleLength);

    LCD_PrintAt(0, animationCol, buffer);
}

/*----------------------------------------------------------
 * Display Initialization
 *---------------------------------------------------------*/

void Display_Init(void)
{
    displayReady = 0U;

    if (LCD_Init() != HAL_OK)
    {
        return;
    }

    LCD_Clear();

    displayState = DISPLAY_BOOT_ARION;

    lastUpdate = HAL_GetTick();
    stateStart = HAL_GetTick();
    lastAnimation = HAL_GetTick();

    /*
     * TEAM ARION:
     *
     * Length = 10
     * Center = (20 - 10) / 2 = 5
     *
     * Start completely outside the right side.
     */
    animationCol = 20U;

    displayReady = 1U;
}

/*----------------------------------------------------------
 * Display Task
 *---------------------------------------------------------*/

void Display_Task(void)
{
    uint32_t now;

    char line[21];

    float speedKph;

    if (displayReady == 0U)
    {
        return;
    }

    now = HAL_GetTick();

    if ((now - lastUpdate) < DISPLAY_TASK_PERIOD_MS)
    {
        return;
    }

    lastUpdate = now;

    /*======================================================
     * TEAM ARION ANIMATION
     *=====================================================*/

    if (displayState == DISPLAY_BOOT_ARION)
    {
        if ((now - lastAnimation) >= DISPLAY_TYPING_DELAY_MS)
        {
            lastAnimation = now;

            if (animationCol > 5U)
            {
                animationCol--;

                Display_ShowBootText(arionText);
            }
            else
            {
                /*
                 * Animation finished.
                 * Put TEAM ARION exactly in the center.
                 */
                animationCol = 5U;

                LCD_Clear();
                LCD_PrintAt(0, 5, arionText);

                /*
                 * Start 3-second hold.
                 */
                stateStart = now;

                displayState = DISPLAY_BOOT_ARION_HOLD;
            }
        }

        return;
    }

    /*======================================================
     * TEAM ARION HOLD
     *=====================================================*/

    if (displayState == DISPLAY_BOOT_ARION_HOLD)
    {
        if ((now - stateStart) >= DISPLAY_BOOT_HOLD_MS)
        {
            /*
             * Start WE BUILD WE RACE animation.
             *
             * Length = 16
             * Center = (20 - 16) / 2 = 2
             */
            animationCol = 20U;

            lastAnimation = now;

            displayState = DISPLAY_BOOT_READY;
        }

        return;
    }

    /*======================================================
     * WE BUILD WE RACE ANIMATION
     *=====================================================*/

    if (displayState == DISPLAY_BOOT_READY)
    {
        if ((now - lastAnimation) >= DISPLAY_TYPING_DELAY_MS)
        {
            lastAnimation = now;

            if (animationCol > 2U)
            {
                animationCol--;

                Display_ShowBootText(readyText);
            }
            else
            {
                /*
                 * Animation finished.
                 * Put WE BUILD WE RACE exactly in the center.
                 */
                animationCol = 2U;

                LCD_Clear();
                LCD_PrintAt(0, 2, readyText);

                /*
                 * Start 3-second hold.
                 */
                stateStart = now;

                displayState = DISPLAY_BOOT_READY_HOLD;
            }
        }

        return;
    }

    /*======================================================
     * WE BUILD WE RACE HOLD
     *=====================================================*/

    if (displayState == DISPLAY_BOOT_READY_HOLD)
    {
        if ((now - stateStart) >= DISPLAY_BOOT_HOLD_MS)
        {
            LCD_Clear();

            displayState = DISPLAY_DASHBOARD;
        }

        return;
    }

    /*======================================================
     * LIVE DASHBOARD
     *=====================================================*/

    /*
     * Vehicle speed:
     * Average of left and right wheel speeds.
     */
    speedKph =
        (g_daqData.wheelSpeedLeftKph +
         g_daqData.wheelSpeedRightKph) / 2.0f;

    /*------------------------------------------------------
     * Row 0: Speed
     *-----------------------------------------------------*/

    memset(line, ' ', sizeof(line));
    line[20] = '\0';

    snprintf(line,
             sizeof(line),
             "SPEED: %6.1f km/h",
             speedKph);

    LCD_PrintAt(0, 0, line);

    /*------------------------------------------------------
     * Row 1: RPM
     *-----------------------------------------------------*/

    memset(line, ' ', sizeof(line));
    line[20] = '\0';

    snprintf(line,
             sizeof(line),
             "RPM: %8lu",
             (unsigned long)g_daqData.engineRPM);

    LCD_PrintAt(1, 0, line);

    /*------------------------------------------------------
     * Row 2: Front Brake Pressure
     *-----------------------------------------------------*/

    memset(line, ' ', sizeof(line));
    line[20] = '\0';

    snprintf(line,
             sizeof(line),
             "BRAKE: %6.1f bar",
             g_daqData.frontBrakeBar);

    LCD_PrintAt(2, 0, line);

    /*------------------------------------------------------
     * Row 3: Throttle
     *-----------------------------------------------------*/

    memset(line, ' ', sizeof(line));
    line[20] = '\0';

    snprintf(line,
             sizeof(line),
             "THROTTLE: %6.1f %%",
             g_daqData.throttlePercent);

    LCD_PrintAt(3, 0, line);
}
