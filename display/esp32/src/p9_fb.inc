
// =====================================================================================
// ===================== framebuffer pipeline (v4: double buffer + async flush) =========
// =====================================================================================
// Why: the ILI9488 on SPI only accepts 18-bit pixels (3 bytes/px), so the SPI link, not the
// CPU, bounds the frame rate: a full 480x320 frame = 3.69 Mbit = 46 ms @ 80 MHz (92 ms @ 40).
// How:
//  1. Two 300 KB PSRAM frames. Core 1 (loop) renders frame N+1 while a flush task on core 0
//     diffs + pushes frame N. Frame time = max(render, push) instead of render + push.
//  2. 16x16 tile hash diff against what is ON THE GLASS (gTileHash, owned by the flush task),
//     then greedy rectangle merge (horizontal runs extended downward) -> few setWindow calls.
//  3. LovyanGFX pushes through its DMA flip buffers (565 -> 666 conversion overlaps the DMA).
//  4. The render never blocks: if the back buffer is still being pushed, the frame is skipped
//     and input/UART/NVS work keeps running.
// Every page repaints the full frame, so alternating buffers can never show stale pixels.
#ifndef UI_FB_DOUBLE
#define UI_FB_DOUBLE 1          // 0 = single buffer, synchronous push (fallback / debugging)
#endif
#ifndef UI_PERF_LOG
#define UI_PERF_LOG 1           // 1 Hz "[PERF]" line on Serial (skipped if the USB TX FIFO is full)
#endif
static constexpr int FB_TW = 16, FB_TH = 16, FB_TX = SCR_W / FB_TW, FB_TY = SCR_H / FB_TH;   // 30 x 20 tiles
static_assert(SCR_W % FB_TW == 0 && SCR_H % FB_TH == 0, "tile grid must cover the screen");
static uint32_t gTileHash[FB_TY][FB_TX];         // flush-context only
static bool gFbOk = false, gFbDouble = false;
static uint16_t *gBuf[2] = {nullptr, nullptr};
// v4.1: each frame buffer is OWNED by its own LGFX_Sprite and is pushed with pushSprite(), the exact
// call path v3 used on your panel (sprite colour converter -> 18-bit). `fb` only borrows the buffer.
static LGFX_Sprite gSprA(&lcd), gSprB(&lcd);
static LGFX_Sprite *const gSpr[2] = {&gSprA, &gSprB};
static uint8_t gBack = 0;                        // buffer the renderer draws into next
static volatile bool gFbFull = true;             // next flush pushes everything (init / recovery)

struct FlushJob { uint8_t buf, txMin, txMax; };
static QueueHandle_t gFlushQ = nullptr;
static SemaphoreHandle_t gBufFree[2] = {nullptr, nullptr};

// perf counters: written by one context each, 32-bit aligned (atomic on Xtensa)
static volatile uint32_t pfFrames = 0, pfPushes = 0, pfTiles = 0, pfFlushUs = 0, pfFlushMax = 0,
                         pfRenderUs = 0, pfSkips = 0;
static uint16_t gFps = 0;                        // last measured pushed frames / s (shown on SYSTEM)
static volatile uint32_t gPushAvgUs = 0, gPushMaxUs = 0, gSkipsPs = 0;   // per second (TEST > DISPLAY)

static inline uint32_t tileHash(const uint16_t *buf, int tx, int ty)
{
  uint32_t h = 2166136261u;                      // FNV-1a over 32-bit words (2 px)
  const uint32_t *p = (const uint32_t *)(buf + (size_t)ty * FB_TH * SCR_W + tx * FB_TW);
  for (int r = 0; r < FB_TH; r++, p += SCR_W / 2)
    for (int k = 0; k < FB_TW / 2; k++) h = (h ^ p[k]) * 16777619u;
  return h;
}

// Diff + push columns [txMin, txMax) of `buf`. Runs in the flush task (or inline if single).
static void fbFlushBuf(LGFX_Sprite &spr, int txMin, int txMax)
{
  const uint16_t *buf = (const uint16_t *)spr.getBuffer();
  const uint32_t t0 = micros();
  static uint8_t dirty[FB_TY][FB_TX];
  const bool all = gFbFull && txMin == 0 && txMax == FB_TX;
  int changed = 0;
  for (int ty = 0; ty < FB_TY; ty++)
    for (int tx = 0; tx < FB_TX; tx++) {
      uint8_t d = 0;
      if (tx >= txMin && tx < txMax) {
        const uint32_t h = tileHash(buf, tx, ty);
        if (all || h != gTileHash[ty][tx]) { d = 1; gTileHash[ty][tx] = h; }
      }
      dirty[ty][tx] = d; changed += d;
    }
  // Self-healing refresh: re-send one full tile row per flush (whole glass every 20 flushes, ~0.35 s)
  // even if unchanged, so a transient SPI/EMI error on the panel can never stay on screen.
  static uint8_t healRow = 0;
  if (txMin == 0 && txMax == FB_TX && !all) {
    for (int tx = 0; tx < FB_TX; tx++) if (!dirty[healRow][tx]) { dirty[healRow][tx] = 1; changed++; }
    healRow = (uint8_t)((healRow + 1) % FB_TY);
  }
  if (changed) {
    lcd.startWrite();
    if (all || changed > FB_TX * FB_TY * 7 / 10) {
      spr.pushSprite(0, 0);                                        // mostly dirty: one burst
    } else {
      for (int ty = 0; ty < FB_TY; ty++)
        for (int tx = 0; tx < FB_TX;) {
          if (!dirty[ty][tx]) { tx++; continue; }
          const int s = tx; while (tx < FB_TX && dirty[ty][tx]) tx++;
          int ey = ty + 1;                                         // extend the run downward
          for (; ey < FB_TY; ey++) {
            bool full = true;
            for (int k = s; k < tx && full; k++) full = dirty[ey][k];
            if (!full) break;
            for (int k = s; k < tx; k++) dirty[ey][k] = 0;
          }
          lcd.setClipRect(s * FB_TW, ty * FB_TH, (tx - s) * FB_TW, (ey - ty) * FB_TH);
          spr.pushSprite(0, 0);                                     // LGFX sends only the clip window
          lcd.clearClipRect();
        }
    }
    lcd.endWrite();                                                // waits for the last DMA chunk
    pfPushes = pfPushes + 1; pfTiles = pfTiles + changed;
  }
  if (all) gFbFull = false;
  const uint32_t us = micros() - t0;
  pfFlushUs = pfFlushUs + us; if (us > pfFlushMax) pfFlushMax = us;
  pfFrames = pfFrames + 1;
}

static void flushTask(void *)
{
  esp_task_wdt_add(nullptr);                     // a wedged SPI push resets the display in TWDT_MS
  FlushJob j;
  for (;;) {
    esp_task_wdt_reset();
    if (xQueueReceive(gFlushQ, &j, pdMS_TO_TICKS(500)) != pdTRUE) continue;   // bounded: keeps feeding the WDT
    fbFlushBuf(*gSpr[j.buf], j.txMin, j.txMax);
    xSemaphoreGive(gBufFree[j.buf]);
    vTaskDelay(1);                               // leave a tick on core 0 between pushes
  }
}

// true = a buffer is free and bound to `fb`; false = skip this frame (never blocks)
static bool fbBegin()
{
  if (!gFbOk) return false;
  if (!gFbDouble) return true;
  if (xSemaphoreTake(gBufFree[gBack], 0) != pdTRUE) { pfSkips = pfSkips + 1; return false; }
  fb.setBuffer(gBuf[gBack], SCR_W, SCR_H, 16);
  return true;
}
static bool fbReady() { return gFbOk && (!gFbDouble || uxSemaphoreGetCount(gBufFree[gBack]) > 0); }

static void fbEnd(int txMin, int txMax)
{
  if (!gFbDouble) { fbFlushBuf(fb, txMin, txMax); return; }
  FlushJob j = {gBack, (uint8_t)txMin, (uint8_t)txMax};
  xQueueSend(gFlushQ, &j, portMAX_DELAY);      // depth 2 and each buffer queued once -> never waits
  gBack ^= 1;
}

static void perfService(uint32_t now)
{
  static uint32_t t0 = 0, f0 = 0, p0 = 0, ti0 = 0, us0 = 0, s0 = 0;
  if ((uint32_t)(now - t0) < 1000) return;
  const uint32_t f = pfFrames, p = pfPushes, ti = pfTiles, us = pfFlushUs, sk = pfSkips, dt = now - t0;
  gFps = (uint16_t)(((f - f0) * 1000u + dt / 2) / (dt ? dt : 1));
  gPushAvgUs = (f - f0) ? (us - us0) / (f - f0) : 0; gPushMaxUs = pfFlushMax; gSkipsPs = sk - s0;
#if UI_PERF_LOG
  if (t0 && Serial.availableForWrite() >= 96)                  // never block on a full USB FIFO
    Serial.printf("[PERF] fps %u  render %.1fms  push avg %.1fms max %.1fms  tiles/push %lu  skip %lu\n",
                  gFps, pfRenderUs / 1000.0f, (f - f0) ? (us - us0) / 1000.0f / (f - f0) : 0.0f,
                  pfFlushMax / 1000.0f, (unsigned long)((p - p0) ? (ti - ti0) / (p - p0) : 0),
                  (unsigned long)(sk - s0));
#endif
  pfFlushMax = 0; t0 = now; f0 = f; p0 = p; ti0 = ti; us0 = us; s0 = sk;
}

bool uiInit()
{
  for (int m = 0; m < MD_COUNT; m++) {           // page -> (mode, screen) reverse map of MODES[]
    gModeScr[m] = 0;
    for (int i = 0; i < MODES[m].n; i++) { gPageMode[MODES[m].pg[i]] = (uint8_t)m; gPageScr[MODES[m].pg[i]] = (uint8_t)i; }
  }
  for (int i = 0; i < PG_COUNT; i++) nav.focus[i] = groupCount(i) ? 0 : -1;
  nav.ring = true; nav.edit = false; nav.armedId = -1;
#if UI_FB_DOUBLE
  for (int i = 0; i < 2; i++) {
    gSpr[i]->setColorDepth(16); gSpr[i]->setPsram(true);
    gBuf[i] = (uint16_t *)gSpr[i]->createSprite(SCR_W, SCR_H);
  }
  gFlushQ = xQueueCreate(2, sizeof(FlushJob));
  gBufFree[0] = xSemaphoreCreateBinary(); gBufFree[1] = xSemaphoreCreateBinary();
  gFbDouble = gBuf[0] && gBuf[1] && gFlushQ && gBufFree[0] && gBufFree[1];
  if (gFbDouble) {
    xSemaphoreGive(gBufFree[0]); xSemaphoreGive(gBufFree[1]);
    // v6: core 0, priority 1, next to the render task (same priority = time-sliced, so the 565->666
    // conversion of frame N overlaps the drawing of frame N+1). Core 1 runs UART, touch and logic.
    // After this point ONLY lcdflush touches the SPI bus (no other lcd.draw* calls exist).
    gFbDouble = xTaskCreatePinnedToCore(flushTask, "lcdflush", 4096, nullptr, 1, nullptr, 0) == pdPASS;
  }
  if (!gFbDouble) {                              // fall back to the v3 single-buffer path
    gSprA.deleteSprite(); gSprB.deleteSprite(); gBuf[0] = gBuf[1] = nullptr;
    Serial.println("[UI] double buffer unavailable - single buffer");
  }
#endif
  if (!gFbDouble) { fb.setColorDepth(16); fb.setPsram(true); gFbOk = fb.createSprite(SCR_W, SCR_H) != nullptr; }
  else gFbOk = true;
  gFbFull = true;
  return gFbOk;
}

