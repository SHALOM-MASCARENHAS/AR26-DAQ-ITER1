# v8.3.1 (2026-12-20) - hold a slot to clear it
- GRAPHS: press and HOLD a slot chip for 0.6 s = that slot is cleared (OFF, "SLOT CLEARED" toast). An amber bar fills along
  the chip's bottom edge while you hold; sliding off the chip or lifting early cancels. A short tap still = next parameter,
  and the release after a hold does not also step it. Knob: unchanged (PUSH on the slot, turn to OFF); LONG PUSH stays HOME/SETUP.
- Host harness 554,487 checks, 0 failures.

# v8.3 (2026-12-20) - GRAPHS: bigger, TinyML prediction, freeze + scrub
- Bigger: chips 48 px (were 64) and the bottom WINDOW/MODE/REFRESH row is gone (controls are now pills in the plot's axis row:
  MODE, WINDOW, AI). Lanes: 5 traces 36 px (v8.2 33), 4 = 46 (45), 3 = 62, 1 = 199 (180), and the plot is wider.
- Gear markers: a dotted line at every gear change in the shown history, gear number in a strip above the lanes.
- AI prediction (TinyML, src/p7b_gcore.inc + src/p3c_model.inc): SPEED, THROTTLE, BRAKE, RPM 0.25 .. 2.0 s ahead.
  Look: violet hatched FUTURE ZONE right of a white NOW line, white dashed forecast with a violet +-1.5 sd cone, ring at +2 s,
  the +2 s value in a violet tag beside the lane, violet trend arrow on the chip, "AI +2 S" pill under the zone. Violet is
  used for nothing else. AI pill: tap / PUSH = on/off (NVS g9pred). ROLL only (SWEEP shows "AI: ROLL ONLY").
  Model: MLP 60 -> 24 ReLU -> 32 (2,264 float weights, 9.2 KB flash, 2,208 multiply-adds). Inputs: last 0.9 s at 10 Hz of
  speed, throttle, brake, rpm, G lat, G long from the graph history. Any missing / invalid / stale input = no forecast.
  Runs in the render task ONLY on GRAPHS with AI on: max 10 per second live, once per cursor move when frozen.
  Cost: estimated ~30-60 us per run on the S3 (float FPU, weights cached from flash) = < 0.1 % of a core at 10 Hz;
  the real number prints on USB serial: "[AI] inference N us" (first 3 runs after boot). Display aid only: alerts,
  shift light and logging never use it.
- SHIPPED MODEL IS TRAINED ON THE SIMULATOR (demo). It will be wrong on the real bike until you retrain on your logs:
  1) PIT SYNC -> download session CSVs (DAQ / display SD, 50 Hz), 2) on a PC with python3 + numpy + scikit-learn:
  python3 tools/tinyml/train.py logs/*.csv   (writes src/p3c_model.inc incl. a test vector; prints the error per channel),
  3) tools/assemble.sh, build, flash. Columns used: t_ms, speed_kmh, tps_pct, bps_front_kpa (/100 = bar), rpm, ay_g (G lat = -ay),
  ax_g. Runs with empty fields / gaps > 100 ms are cut out. More laps on more tracks = better; ~20 min of riding is a start.
  SIM accuracy, rms error at 2 s (host harness): speed 6.3 km/h (hold-value 25.7), throttle 21 % (38), brake 5.5 bar (37),
  rpm 634 (1550). Throttle is the hardest (rider intent).
- FREEZE: tap the plot or PUSH on it (focus ring on the plot) = FROZEN (mode pill amber). Recording pauses, so the frozen
  history is exactly what was on screen. Knob / UP / DOWN or drag = amber cursor (one detent = window / 80; range up to
  window - 1 s); chips show the values AT THE CURSOR in amber; at the cursor the model's forecast made at that moment is
  drawn over what really happened (check the model on your own data). Tap / PUSH again = live (the pause shows as a gap).
  The cursor never times out. LEFT/RIGHT ends cursor editing (stays frozen). Leaving the page = live.
- No overlapping text: every label in the axis row and gear strip is placed only where it touches no other label; the chip
  arrow, lane tags and pills have fixed slots. Host harness sweeps 538 frames (8 layouts x 40 s live + 21 cursor spots
  frozen + all 10 themes) through the layout checker (text vs text, text vs trace/arrow, text inside a card): 0 failures.
- Build: core 3.0.7, LovyanGFX 1.3.1: 0 warnings, 2,793,821 B of 3 MB (88 %), globals 84,360 B. Host harness 554,109 checks,
  0 failures. GRAPHS + AI, 5 traces at 50 Hz: ROLL ~54 tiles = 8.3 ms SPI per 20 ms frame; AA ~6.8k px (~4.3 ms CPU, pessimistic).

# v8.2 (2026-12-20) - DATA > GRAPHS + page work only on its page
- New screen DATA > GRAPHS (DATA screen 2, after ENGINE). 5 slot chips on top, big plot below. Pick up to 5 of 13
  parameters: RPM, SPEED, THROTTLE, BRAKE, G LAT, G LONG, GEAR, DELTA (50 Hz, VEH_FAST) and COOLANT, BATTERY,
  DISC FL, DISC FR, RIDE HT (5 Hz, VEH_SLOW). A parameter can only be in one slot; OFF frees a slot.
- Controls: knob walks the 5 slots + WINDOW + MODE. PUSH on a slot = edit, knob (or UP/DOWN) picks the parameter,
  PUSH or LEFT/RIGHT = done (edit also times out after 10 s). Touch: tap a slot = next parameter, tap WINDOW / MODE = next.
- Lanes: one per active slot, stacked; height adapts (1 trace 180 px .. 5 traces 33 px). Each lane has its own scale
  (RPM 0-12K, THROTTLE 0-100, GEAR 0-6 fixed; the rest auto with round steps, widen at once, narrow after 2 s).
- WINDOW 10 / 20 / 30 / 60 s. MODE ROLL (strip chart, newest at the right) or SWEEP (cursor writes over the oldest:
  ~4x less SPI traffic, no scroll tearing). Saved in NVS (g9p0..g9p4, g9win, g9mode). DEFAULTS keeps them.
- Sampling = the data's own rate: every sample is stored when its frame ARRIVES, with its receive time (50 Hz fast, 5 Hz
  slow; v6 STM32 = its frame rate). The page draws at the fastest selected parameter's interval or the 1-px scroll step
  if shorter, 16..100 ms (REFRESH card shows it). Gaps (sensor invalid / link lost) break the line.
- ENGINE: the old fixed "LAST 45 S" RPM/THROTTLE/SPEED graph now shows the same picks (compact).
- Page work only on its page: graph recording (GRAPHS/ENGINE), the DYNAMICS G-G trail, TELEMETRY-theme pedal/delta traces and
  the TEST PULSES/POWER 60 s traces now run only while their page is open, and start empty when it opens. Still always
  running (needed by the car, not by a page): link parsing, lap timing, perf runs, alerts, track map, brake/G peaks, shift light.
  Rendering was already only the open page (v7.2 per-page rates).
- Build: arduino-cli, core 3.0.7, LovyanGFX 1.3.1: 0 warnings, 2,777,845 B of 3 MB (88 %), RAM 83 KB globals; graph history
  ~83 KB in PSRAM (allocated at boot). Host harness 149,247 checks, 0 failures.
- Measured (host harness, SIM, 5 traces at 50 Hz): ROLL avg 65 tiles/frame = 10 ms SPI per 20 ms frame, SWEEP 17 tiles = 2.6 ms;
  trace AA ~5.4k px/frame (~3.4 ms CPU at a pessimistic 150 cycles/px). Check on hardware: TEST > DISPLAY RENDER ms on GRAPHS.

# v8.1 (2026-12-18) - sharper + smoother
- Anti-aliased drawing (src/p2_draw.inc: aaPoly / aaArc / aaLine / aaRRect / hFillF): every curve and diagonal edge
  (dial rings, sweeps, needles, ticks, hex gear, 7-segment digits, slanted/chamfered/rounded cards, LED pills, plots)
  is coverage-blended into the frame. The panel is still 480x320 (that is the glass); AA removes the stair steps.
  Shapes that share an edge are drawn as ONE polygon (seams otherwise). Dim NEON floor grid stays plain lines.
- STEALTH: RPM bar 28 px on MAIN (was 10), 30 px on TRACK (was 12), bigger tick numbers, 1000 rpm grid inside.
- Smoother: RPM bars and level bars have a sub-pixel end column (glide instead of 1 px steps); needles/arcs move
  in fractional degrees; TIMER/PERF/ENGINE/BRAKES/DYNAMICS/NAV/INPUT test pages now 60 fps (were 30).
- CPU: host counts AA edge pixels per frame; at a pessimistic 150 cycles/px the worst theme (GT) is ~7 ms of the
  16 ms frame. Check on hardware: TEST > DISPLAY "RENDER" ms (keep < 12 ms on MAIN in every theme).
- Size 2.77 MB / 3 MB, 0 warnings (LovyanGFX 1.3.1, core 3.0.7). Host harness 132,851 checks, 0 failures.

# ESP v8 display - themes (on top of v7.4)

## What v8 adds
- SETTINGS > DISPLAY: **THEME** (PUSH/tap cycles, saved in NVS key `theme8`) and **ARC DIAL** (RING / SWEEP / OFFSET, NVS `dial8`).
  DEFAULTS keeps the theme. Change applies on the next frame, no reboot.
- 10 themes: 1 APEX (= v7 exactly), 2 READY, 3 ARC (3 dial styles), 4 WHEEL, 5 STEALTH, 6 NEON, 7 DAYLIGHT, 8 TELEMETRY,
  9 GT CLUSTER, 10 LCD (7-segment, bigger digits: gear 96x156 px, speed 56x96, delta on TRACK 54x112).
- Whole system: every page takes the theme palette, card shape (src/p2 `shape()`) and number font. MAIN and TRACK have
  their own layout per theme (src/p10b_themes.inc). Other pages keep the v7 layout.
- Rules kept in all themes: gear never red (N green), no blue near redline, front brake only, no page animation; the RPM
  graphic uses `segCol()` = the same maths as the LED strip (shiftlight.h), so screen and strip always agree.
- Fonts: `fonts_theme.h` (tools/mkfont_theme.py; Barlow Condensed BI, Chakra Petch, Rajdhani, Oxanium, Teko, all OFL),
  sizes 25..116 only (digits for 52+). Smaller text stays Saira. Missing glyphs fall back to Saira.

## Build / size (verified 2026-12-17)
- arduino-cli, esp32 core 3.0.7, LovyanGFX 1.3.1 and 1.2.7: 0 warnings in our code, 2.77 MB of the 3 MB app partition
  (v7 was 1.75 MB; theme fonts ~0.94 MB). Same Tools menu as v7 (16MB flash, OPI PSRAM, 3MB APP partition).
- Host harness: 132,827 checks, 0 failures (every theme x every page + MAIN/TRACK states: cruise, shift, neutral, alert,
  no data, extreme). Redraw load MAIN max 9-17 ms, TRACK max <= 37.5 ms (lap-crossing frame, same as v7's 35.6 ms).
- Not yet run on hardware.

# ESP v7 display – notes

## Flash
- Arduino IDE / arduino-cli, ESP32 core 3.0.7, LovyanGFX 1.2.7, board "ESP32S3 Dev Module", PSRAM OPI, Flash 16 MB,
  partition "16M Flash (3MB APP/9.9MB FATFS)". Open `DISPLAYCODE/DISPLAYCODE.ino` (needs `fonts_saira.h`, `boot_assets.h` beside it).
- Or flash the prebuilt `build/DISPLAYCODE.ino.merged.bin` at 0x0: `esptool.py --chip esp32s3 write_flash 0x0 DISPLAYCODE.ino.merged.bin`.

## Must match the STM32
- `MED_UART_BAUD` (p1_head / top of .ino, default 115200) must equal STM32 `ESP_LINK_BAUD` (app_config.h, 115200).
  For headroom later rebuild BOTH at 500000.
- Display works with STM v6 (legacy $TLM lines) and v7 (binary frames 0x60-0x65); it auto-detects.

## Fast PIT SYNC
- PIT screen -> START (car parked). ESP sends SYNC_ENTER {baud=2000000}; STM ACKs and switches; ESP switches and
  confirms with SYNC_PING (4 x 300 ms). On failure both fall back to 115200 automatically.
- Toggle SETTINGS -> FAST PIT LINK off to force 115200 (use if the display cable is long/unshielded and transfers fail).
- WiFi AP `ARION_DAQ` / `arion390`, 192.168.4.1. Endpoints: `/api/files`, `/api/download?name=` (supports
  `Range: bytes=N-` -> 206, for resume), `/api/info` (link baud, state, versions). 4 KB chunks.
- Expected: ~150-180 KB/s at 2 Mbaud vs ~10 KB/s on v6. A 40 MB 1-hour log ~4-5 min (WiFi permitting). [Estimate, measure on hardware.]
- Tell the app (Antigravity) to use Range for resume and /api/info for link status.

## Source layout
- `src/p1..p12_*.inc` are the real source; `tools/assemble.sh` concatenates them into DISPLAYCODE.ino. Edit src, then assemble.
- `tools/mkfont.py` regenerates `fonts_saira.h` from the Saira TTFs (font licence: OFL.txt).
- `host/run.sh` builds the host preview harness (needs LovyanGFX built for Linux framebuffer), renders every screen to PNG
  into host/out and runs all checks.

## Changed vs v6
New font + design system, bigger MAIN, gear never red, horizontal TPS/BPS bars, no top band/dots, 4 new RACE screens
(TIMER, MAP, PERF), DATA/DAQ screens fed by v7 frames, fast PIT link with resume, safety gating on actions.
Unchanged: task/core split, UI mutex, 3 s task watchdog, PSRAM double framebuffer + tile diff, 40 MHz SPI cap, nav model.

## Bring-up checklist
1. Flash, boot with STM disconnected: MAIN shows NO LINK, no crash. 2. Connect STM v7: status clears, TEST > LINKS shows frames.
3. Nav every screen with joystick and knob. 4. PIT SYNC with FAST on: check /api/info shows 2000000; download a file, then
interrupt and resume. 5. If fast link fails repeatedly, check wiring/ground and use FAST off.

## v7.1 / v7.2: flash BOTH boards (v7.2 STM32 sends RPM at 50 Hz and has the no-blue shift patterns)
- The shift-light style and LED TEST are new STM32 commands (ESP_CMD 12 SHIFT_CFG). Flash stm32/arion_disp_v7.hex too,
  otherwise the strip keeps the old SPORT pattern and its CONFIG.TXT rpm values (the screen still works).
- shared/shiftlight.h is the master copy; tools/assemble.sh copies it into DISPLAYCODE/, and stm32/Lib/shiftlight.h must be
  identical (host/run.sh checks with cmp).

## v7.3 verification pass (2026-12-16 night): flash BOTH boards
No new features. Everything below was found by review + new tests, then fixed and re-tested.

| # | Where | Problem | Effect before | Fix |
|---|---|---|---|---|
| 1 | STM app_esp.c | PIT timers compared a fresh tick with a stale `now` -> unsigned wrap | 2 Mbaud PIT link was ALWAYS dropped in the same pass it was enabled (every transfer ran at ~10 KB/s); PIT could exit at once with "PIT SYNC TIMEOUT" | fresh tick + wrap-safe `ms_since()` |
| 2 | STM daq/diag/fusion/gps | same wrap when a higher-priority task stamps DAQ/GPS data just after a reader took `now` | rare one-frame "DAQ lost"/"GPS lost": RPM/TPS flicker to `--`, false GPS-lost alert edge | `ms_since()` for every cross-task age |
| 3 | ESP bridge/nav/system | same wrap on the ESP (UART RX task stamps vs logic task) | one-pass "link lost": TRACK map cleared at random, values flicker | `msSince()` everywhere a stamp comes from another task |
| 4 | ESP + STM PIT | if the STM heard the ESP's PING but the ESP never heard the echo, STM stayed at 2 Mbaud, ESP at 115200 | nav keys + display dead until power cycle | STM drops the fast rate after 5 s without a good frame; ESP sends a keepalive PING every 1 s, 3 misses -> both back to 115200; plain re-ENTER retried for ~8 s |
| 5 | STM set_link_baud | idle check and baud switch not atomic | fusion could start a DMA frame in between -> one corrupted frame at the switch | check + switch in one critical section |
| 6 | STM GPS | MON-VER / CFG-GNSS waits (up to 1.5 s) had no watchdog beat | GPS not answering after the baud change could trip the 1.5 s task watchdog -> STM reset | beats in every wait loop |
| 7 | STM ubx.c | gnssFixOK also set for a time-only fix (type 5) | position/speed used without a position fix | fix = gnssFixOK AND type 2..4 |
| 8 | ESP VEH_FAST/VEH_SLOW | INVALID sentinels not checked per field | a sensor the DAQ marks invalid showed 65535 rpm / 655 km/h / 32 g | every field checked; INV -> `--` |
| 9 | ESP parser | false start (bad id/len) dropped the 3 header bytes | a real frame starting inside them was lost | rescan like STM frame.c |
| 10 | ESP DYNAMICS / SYSTEM | v7 never sends per-wheel speeds | WHEEL FL/FR rows always `--`, WHEEL pill always red | v7: SPEED + SPEED SOURCE (FUSED/DEGRADED) rows; pill = DAQ self-check bit |

Verified OK (no change needed): every v7 struct byte-for-byte against proto.h (new cross-link test compiles the REAL
STM32 proto.h + frame.c and feeds its frames through the ESP parser, and ESP commands/SYNC_ENTER back through the STM32
receiver); NAV-PVT offsets vs u-blox 7 protocol 14 (84 B) and u-blox 8 (92 B); CFG-PRT/RATE/NAV5/MSG/GNSS layouts;
baud detect 9600/115200/38400/57600/19200 + re-detect after 3 s silence (GPS power loss); link load at 50 Hz VEH_FAST
~4.6 KB/s = 40 % of 115200 with an 8 KB ring and 256 B nav reserve; 2 Mbaud dividers exact on both MCUs.

Tests: ESP host harness 33,953 checks 0 fail (21 new cross-link/DYNAMICS checks); STM host tests 81/81 (11 new GPS
checks); STM build -Werror clean, flash 90.6 KB; ESP 0 sketch warnings, 1,750,163 B (core 3.3.13) / 1,820,531 B (4.0.0).
Still needs hardware: real NEO-7M at 10 Hz, 2 Mbaud over the actual cable, ILI9488 frame rate.

## v7.4: PIT SYNC downloads BOTH SD cards (flash both boards; DAQ side = your friend, DAQ_LINK_SPEC.md section 9)
- The app's API is unchanged. `/api/files` now also lists the DAQ card's files as `D-<name>` with `"src":"daq"`
  (display files get `"src":"display"`). `/api/info` reports `"daq_prefix":"D-"`. Download them like any other file (Range resume works).
- Path: app -> ESP (Wi-Fi) -> display STM (2 Mbaud) -> DAQ STM (500 kbaud, new messages 0x46-0x48 / 0x53-0x56) -> DAQ SD.
  The display STM gets the DAQ's list first and merges it, then pulls each 4 KB chunk from the DAQ as 18 frames of 240 B.
- Speed: display card ~150 KB/s; DAQ card ~33-35 KB/s (500 kbaud wire limit 45.6 KB/s at 93.4 % framing efficiency, measured
  in the host test; plus SD + ESP hop). A 30-40 MB DAQ log takes about 15-20 min. 2 Mbaud on the DAQ link in PIT would give ~75-80 KB/s.
- If the DAQ board is off or its firmware has no section 9 yet, the list just has no D- files (nothing breaks).
- DAQ side reference code: stm32/Lib/daqfile_srv.c (FatFS only) - tested end to end in stm32/test (102/102).
- ESP timeouts for D- files: list 4.5 s for the first entry, 1.5 s per chunk; STM gives up first (list 2 s, open 0.8 s, read 1 s).
