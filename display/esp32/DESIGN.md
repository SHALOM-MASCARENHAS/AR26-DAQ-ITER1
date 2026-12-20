# ARION display v7.1 – UI design and test plan ("APEX")

## v7.2 changes (optimize + refine)
- Per-page refresh rate: MAIN/TRACK 60 fps; TIMER/MAP/PERF/ENGINE/BRAKES/DYNAMICS and live TEST pages 30; GPS 20;
  status pages 10; SETUP and static TEST pages 5. Any input or page change redraws immediately; overlays run at 30.
  Background work (UART, vehicle model, lap timing, alerts, logging commands) always runs; only drawing follows the page.
- Redline: no blue anywhere. SPORT = 4 Hz red pulse (never dark), F1 = solid red (zone green/red/purple), RED strobe,
  CHASE running red, FLASH red/white.
- RPM: STM32 sends VEH_FAST at 50 Hz (was 25). Display extrapolates along the last slope for one sample (clamped
  +-1500 rpm/sample) + 18 ms filter; leading segment fades in 4 steps; digits update at 10 Hz in steps of 50.
- Anti-tear: TPS/brake bars slew at most 8 widths/s (full sweep 125 ms), so each frame pushes a narrow strip;
  delta-card glow has hysteresis so it never flips colour on a boundary. Panel refresh left at 60.76 Hz (datasheet
  table for faster FRMCTR1 values not verified).
- Measured load (sim, 2 s per page): MAIN avg 4 ms SPI/frame, TRACK avg 8.6 ms, all others < 6 ms avg.

## v7.1 changes (after first flash)
- Smoothness: page-transition wipe removed (pages appear in the next frame, ~0.1 s, bound by the 18-bit SPI panel);
  swipes fire while the finger is still moving (50 px) instead of after lift-off; release debounce 60 -> 40 ms.
- SETUP is 3 fixed screens (DISPLAY, SHIFT LIGHT, ALERTS), UP/DOWN or swipe between them. No scrolling list
  (it repainted ~90 % of the panel per drag step = 92 ms, which can never feel smooth on this panel).
- Shift-light styles SPORT / F1 / RED / CHASE / FLASH / OFF. shiftlight.h is shared byte-for-byte with the STM32,
  so the on-screen segmented RPM bar shows exactly what the LED strip does. LED TEST sweeps both.
- New RACE screen TRACK (racing-only): full-width shift bar, gear, giant delta (card glows green/red), lap, last, speed.
  SETTINGS > HOME SCREEN picks MAIN or TRACK as the hold-PUSH home.
- MAIN: RPM bar 44 px segmented, RPM number cap 32. BRAKES: front pressure only (car has one sensor), no rear/bias.
  Disc temp bars moved below the numbers. G-G circle sized to its card, trail clipped to 1.5 g.
- New automatic checks: no text crosses a bar/graphic; no pixel drawn outside a card; SETUP items on screen and
  non-overlapping; first frame after a swipe is already the complete page; shift-light maths; style reaches the STM32.

## Design rules (from your v6 feedback)
- Font: Saira Condensed (SIL OFL), 4-bit anti-aliased, 12 cap heights 9..116 px, tabular digits (numbers never jitter).
- Black background, dark cards (RGB 17,20,25, radius 8), grey labels, white values. Colour is for meaning only:
  green = good / throttle / gaining, red = brake / losing / alert, amber = warning / shift zone.
- Mode colour lives only on a 5 px segmented bar at the left edge (segments = screens in that mode, lit = current).
  No top band, no dots, no page names, no hint text.
- Grid: margins 13 px, 8 px gaps, every value inside a card. Values shrink to fit (`txtFit`), never overflow.
- Gear is never red. N is green. Only the RPM number and RPM bar go red at the shift point.
- Throttle and brake are full-width horizontal level bars (the card itself fills), with peak marker.
- "--" for missing data is drawn small so it never looks like a block.

## Screens
| Mode | Screen | Shows |
|---|---|---|
| RACE | MAIN | RPM bar + number, GEAR (116 px), SPEED (88 px) + status (REC / NO LINK / NO DAQ / NO GPS / SIM), coolant, battery, lap time, delta (+strip ±2 s), throttle, brake. Critical alerts replace the lower half. |
| RACE | TRACK | Racing-only: shift bar, gear, delta (cap 88), lap, last (purple = best), speed |
| RACE | TIMER | Current / last / best lap, live delta, 3 sector times with colour vs best, SET S/F, RESET BEST |
| RACE | MAP | Live track trace (decimated 3 m), car position, S/F line, CLEAR TRACK |
| RACE | PERF | 0-40, 0-60, braking distance/time, last run + best, ARM, RESET RUNS |
| DATA | ENGINE | RPM, coolant, throttle, battery, engine hours, peaks, RESET PEAKS |
| DATA | BRAKES | Front line pressure (peak), peak, last stop, disc temps FL/FR |
| DATA | DYNAMICS | Lat/long G (G-circle), ride height, wheel speeds |
| DATA | GPS | Fix, sats, HDOP, rate, speed, position, accuracy |
| DATA | DAQ | DAQ link health, sensor status, DAQ TEST |
| DATA | SYSTEM | Uptime, resets, link rates, SD, versions |
| PIT | PIT | PIT SYNC (WiFi AP + fast link), states idle/starting/active/error |
| PIT | SD CARD | Log state, size, free space, LOG start/stop |
| PIT | EVENTS | Event / fault list |
| SETUP | DISPLAY | Brightness, home screen, fast PIT link, data source, input monitor, defaults, exit |
| SETUP | SHIFT LIGHT | Style, shift point, LEDs start, live 8-LED + bar preview, TEST |
| SETUP | ALERTS | Coolant, battery, brake temp thresholds, alerts on MAIN |
| TEST | 9 screens | HEALTH, NAV, INPUTS, PULSES, POWER, SD, LEDS, LINKS, DISPLAY (v6 diagnostics, restyled) |

Safety gating: v7 commands need a live v7 link; SET S/F needs a GPS fix; destructive actions (reset best, clear track, reset runs/peaks, PIT) only when parked (< 5 km/h). Disabled buttons show why ("PARKED ONLY", "NO GPS", "NO LINK").

## Automated tests (host harness, real drawing + parser code)
Every screen is rendered in 5 data scenarios: normal v7, extreme v7 (max values, all faults), no data, legacy v6 $TLM, simulator.
Frames go through the real binary parser (`rxBytes`), not injected.

Checks per render: all text on screen; all text inside a card (except SETTINGS rows); no text overlaps other text;
no missing glyphs (font coverage); tabular digit widths; renderer byte order. Plus protocol tests (CRC, length
validation, malformed frames), the full navigation model (mode/screen/focus/push/hold/touch), PIT page states,
overlays (HUD, toast, alert banner, settings edit).

Result: **33,932 checks, 0 failures** (v7.2).

## Redraw load (sim, tile diff, 40 MHz SPI)
MAIN ~73 dirty tiles = 11 ms SPI per frame; TRACK up to 35 ms while the shift strobe runs; ENGINE ~11 ms; static TEST pages 0-0.5 ms. Well inside a 33 ms (30 fps) budget.

## ESP32-S3 build
arduino-esp32 3.0.7, LovyanGFX 1.2.7, FQBN `espressif:esp32:esp32s3:PSRAM=opi,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB`.
0 warnings in sketch code (`--warnings all`), cores 3.3.13 and 4.0.0, LovyanGFX 1.3.1. Flash 1.75 MB (55 % of 3 MB app).
