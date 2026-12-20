/* shiftlight.h - ONE definition of the shift-light styles, shared byte-for-byte by
 *   - the STM32 (Lib/shiftlight.h, drives the 8-LED strip in app_diag.c)
 *   - the ESP32 display (DISPLAYCODE/shiftlight.h, draws the on-screen RPM bar the same way)
 * The host test compiles both copies and checks they are identical, so the screen always mirrors the strip.
 *
 * shift_led(style, rpm, lo, hi, i, n, now_ms) -> colour of LED i of n as 0xRRGGBB (0 = off).
 *   rpm <  lo  : dark
 *   lo..hi     : progressive fill, lit = (rpm - lo) * n / (hi - lo) + 1 LEDs, colour by style
 *   rpm >= hi  : SHIFT NOW pattern over the whole strip, always red (v7.2: no blue anywhere)
 * Pure integer maths, no state, no allocation: safe in any task, deterministic, < 1 us per LED.
 */
#ifndef SHIFTLIGHT_H
#define SHIFTLIGHT_H
#include <stdint.h>

enum { SLS_SPORT = 0, SLS_F1, SLS_RED, SLS_CHASE, SLS_FLASH, SLS_OFF, SLS_COUNT };

#define SL_GREEN  0x00FF00u
#define SL_AMBER  0xFFB400u
#define SL_RED    0xFF0000u
#define SL_DKRED  0x400000u
#define SL_PURPLE 0xA000FFu
#define SL_WHITE  0xFFFFFFu

static inline const char *shift_style_name(uint8_t s)
{
  static const char *const nm[SLS_COUNT] = { "SPORT", "F1", "RED", "CHASE", "FLASH", "OFF" };
  return s < SLS_COUNT ? nm[s] : "?";
}

/* colour of a lit LED in the progressive zone (position-based, like a real shift strip) */
static inline uint32_t shift_zone_col(uint8_t style, unsigned i, unsigned n)
{
  switch (style) {
    case SLS_SPORT: case SLS_CHASE:
      return (i * 8u < n * 3u) ? SL_GREEN : ((i * 8u < n * 6u) ? SL_AMBER : SL_RED);
    case SLS_F1:
      return (i * 3u < n) ? SL_GREEN : ((i * 3u < n * 2u) ? SL_RED : SL_PURPLE);
    case SLS_RED:
      return SL_RED;
    default:
      return 0u;                                    /* FLASH / OFF: nothing before the shift point */
  }
}

static inline uint32_t shift_dim(uint32_t c, unsigned num, unsigned den)
{
  return ((((c >> 16) & 0xFFu) * num / den) << 16) | ((((c >> 8) & 0xFFu) * num / den) << 8) | ((c & 0xFFu) * num / den);
}

static inline uint32_t shift_led(uint8_t style, uint16_t rpm, uint16_t lo, uint16_t hi,
                                 unsigned i, unsigned n, uint32_t now_ms)
{
  if (style >= SLS_OFF || n == 0u || i >= n) return 0u;
  if (hi <= lo) hi = (uint16_t)(lo + 1u);
  if (rpm >= hi) {                                              /* SHIFT NOW */
    switch (style) {
      case SLS_SPORT: return ((now_ms / 125u) & 1u) ? SL_RED : SL_DKRED;      /* v7.2: 4 Hz red pulse, never dark, no blue */
      case SLS_F1:    (void)now_ms; return SL_RED;                            /* solid red */
      case SLS_RED:   return ((now_ms / 50u) & 1u) ? SL_RED : 0u;             /* red strobe */
      case SLS_CHASE: return ((i + now_ms / 30u) % 3u) == 0u ? SL_RED : 0u;   /* fast running red */
      default:        return ((now_ms / 60u) & 1u) ? SL_RED : SL_WHITE;      /* FLASH: red / white */
    }
  }
  if (rpm < lo) return 0u;
  unsigned lit = (unsigned)(((uint32_t)(rpm - lo) * n) / (uint32_t)(hi - lo)) + 1u;
  if (lit > n) lit = n;
  if (i >= lit) return 0u;
  const uint32_t c = shift_zone_col(style, i, n);
  if (style == SLS_CHASE && c) {                                /* dim fill + a bright comet running through it */
    const unsigned head = (unsigned)((now_ms / 60u) % lit);
    return i == head ? SL_WHITE : shift_dim(c, 2u, 5u);
  }
  return c;
}
#endif
