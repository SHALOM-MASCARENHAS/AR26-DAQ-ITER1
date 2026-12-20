// ---------------- v8.3 GRAPHS: TinyML prediction, freeze + scrub, bigger layout, no text overlap ----------------
static int frameCheck(const std::string &tag)                     // render + full layout check, no PNG
{
  const int f0 = g_fail; gRec = true; gT.clear(); gC.clear(); gG.clear(); gGlyphMiss = 0;
  render(); gRec = false; layoutCheck(tag);
  CHECK(gGlyphMiss == 0, "%s: %u glyph(s) drawn from a smaller size", tag.c_str(), (unsigned)gGlyphMiss);
  return g_fail - f0;
}
static void tapAt(int x, int y) { Ev e{EV_PRESS, (int16_t)x, (int16_t)y}; uiHandle(e); e.type = EV_RELEASE; uiHandle(e); e.type = EV_TAP; uiHandle(e); }
static void testGraphs83()
{
  cfg = CFG_DEFAULT; themeApply();
  // geometry: bigger lanes than v8.2 (33 px at 5 traces, 45 at 4)
  { const int l5 = (GLN_H - 4 * 4) / 5, l4 = (GLN_H - 3 * 4) / 4;
    CHECK(l5 >= 36 && l4 >= 46, "v8.3: lanes 5 x %d px, 4 x %d px (v8.2: 33 / 45)", l5, l4);
    CHECK(GCH_H == 48 && GPL_Y == 62 && GPL_Y + GPL_H == Y1, "v8.3: chips 48 px, plot card 62..312"); }
  // 0. press and HOLD a slot chip = clear it (touch). Short tap still = next parameter.
  { cfg = CFG_DEFAULT; uiGoPage(PG_GRAPH, 1); const Rect r = GROUPS[PG_GRAPH].w[1].r;      // slot 2 = SPEED
    Ev e{EV_PRESS, (int16_t)(r.x + 20), (int16_t)(r.y + 20)}; uiHandle(e); logic(300);
    CHECK(cfg.gp[1] == GP_SPEED, "v8.3.1: 0.3 s press does not clear yet");
    gRec = true; gT.clear(); gC.clear(); gG.clear(); render(); gRec = false; layoutCheck("v8.3.1 hold progress");
    logic(400); CHECK(cfg.gp[1] == GP_OFF, "v8.3.1: hold 0.7 s on a slot = cleared (got %s)", GDEF[cfg.gp[1]].name);
    e.type = EV_RELEASE; uiHandle(e); e.type = EV_TAP; uiHandle(e);
    CHECK(cfg.gp[1] == GP_OFF, "v8.3.1: the release after a hold does not also pick the next parameter");
    CHECK(cfgValid(cfg), "v8.3.1: cleared set is valid");
    tapAt(r.x + 20, r.y + 20); CHECK(cfg.gp[1] != GP_OFF, "v8.3.1: a short tap still picks the next parameter (%s)", GDEF[cfg.gp[1]].name);
    cfg = CFG_DEFAULT; e = Ev{EV_PRESS, (int16_t)(r.x + 20), (int16_t)(r.y + 20)}; uiHandle(e); logic(200);
    e.type = EV_MOVE; e.y = (int16_t)(r.y + r.h + 40); uiHandle(e); logic(600); e.type = EV_RELEASE; uiHandle(e);
    CHECK(cfg.gp[1] == GP_SPEED, "v8.3.1: sliding off the chip cancels the hold");
    const Rect w = GROUPS[PG_GRAPH].w[7].r; cfg.gwin = 1; e = Ev{EV_PRESS, (int16_t)(w.x + 10), (int16_t)(w.y + 10)}; uiHandle(e); logic(900); e.type = EV_RELEASE; uiHandle(e);
    CHECK(cfg.gwin == 1 && !memcmp(cfg.gp, CFG_DEFAULT.gp, 5), "v8.3.1: holding WINDOW does nothing");
    cfg = CFG_DEFAULT; }
  // 1. the C inference reproduces the trained model (test vector written by train.py)
  { float y[PM_NO]; predForward(PM_TEST_X, y); float e = 0; for (int i = 0; i < PM_NO; i++) e = fmaxf(e, fabsf(y[i] - PM_TEST_Y[i]));
    CHECK(e < 1e-4f, "v8.3: C model == python model (max diff %.2g)", e); }
  // 2. page-only + rate: inference only on GRAPHS, live <= 10 Hz, none when off / SWEEP / other pages
  scenario(SC_SIM); uiGoPage(PG_MAIN, 1); logic(500);
  { const uint32_t r0 = gPredRuns; for (int k = 0; k < 100; k++) { logic(20); render(); } CHECK(gPredRuns == r0, "v8.3: no inference while MAIN is open (%u)", (unsigned)(gPredRuns - r0)); }
  uiGoPage(PG_GRAPH, 1); graphSet(GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_OFF);
  for (int k = 0; k < 20; k++) { logic(20); render(); }
  CHECK(!gPredLive.ok, "v8.3: no prediction before 0.9 s of history (%u ms open)", 400u);
  for (int k = 0; k < 40; k++) { logic(20); render(); }
  CHECK(gPredLive.ok, "v8.3: prediction once 0.9 s of history exists");
  { const uint32_t r0 = gPredRuns; for (int t = 0; t < 3000; ) { const uint32_t per = pagePeriodMs(PG_GRAPH); logic(per); t += per; render(); }
    const uint32_t n = gPredRuns - r0; CHECK(n >= 27 && n <= 31, "v8.3: live inference at 10 Hz (%u in 3 s)", (unsigned)n); }
  cfg.gpred = 0; { const uint32_t r0 = gPredRuns; for (int k = 0; k < 50; k++) { logic(20); render(); } CHECK(gPredRuns == r0 && !gPredLive.ok, "v8.3: AI OFF = no inference"); }
  cfg.gpred = 1; cfg.gmode = 1; { const uint32_t r0 = gPredRuns; for (int k = 0; k < 50; k++) { logic(20); render(); } CHECK(gPredRuns == r0, "v8.3: SWEEP = no inference"); }
  cfg.gmode = 0;
  // 3. accuracy on SIM laps (the shipped model is SIM-trained): beats "value stays the same" at 2 s
  { double e[PR_CH] = {}, b[PR_CH] = {}; int n = 0; std::vector<std::pair<uint32_t, GPred>> q;
    for (int t = 0; t < 120000; t += 20) {
      logic(20);
      if (t % 500 == 0) { GPred P; if (predRun(g_host_ms, P)) q.push_back({g_host_ms, P}); }
      while (!q.empty() && (int32_t)(g_host_ms - q.front().first) >= 2000) {
        const GPred &P = q.front().second; bool all = true; float act[PR_CH];
        for (int c = 0; c < PR_CH; c++) all &= graphValAt(PR_IN_P[c], q.front().first + 2000, act[c]);
        if (all) { for (int c = 0; c < PR_CH; c++) { const double d = P.v[c][PR_H - 1] - act[c], h = P.v0[c] - act[c]; e[c] += d * d; b[c] += h * h; } n++; }
        q.erase(q.begin());
      }
    }
    static const char *const NM[PR_CH] = {"speed", "throttle", "brake", "rpm"};
    printf("\nv8.3 TinyML on SIM (%d predictions, 2 s ahead): rms error vs hold-value\n", n);
    for (int c = 0; c < PR_CH; c++) {
      const double re = sqrt(e[c] / n), rb = sqrt(b[c] / n); printf("  %-8s %8.2f vs %8.2f\n", NM[c], re, rb);
      CHECK(n > 200 && re < 0.75 * rb, "v8.3: %s prediction beats hold-value at 2 s (%.2f vs %.2f)", NM[c], re, rb);
    }
  }
  // 4. cost: host time per inference (relative), device estimate printed with the reasoning in NOTES.md
  { GPred P; const double t0 = nowUs(); int ok = 0; for (int k = 0; k < 20000; k++) ok += predRun(g_host_ms, P); const double us = (nowUs() - t0) / 20000;
    printf("v8.3 TinyML: %.2f us per inference on the host (x86), %d MACs, %u B weights\n", us, PM_NI * PM_NH + PM_NH * PM_NO,
           (unsigned)(sizeof PM_W1 + sizeof PM_B1 + sizeof PM_W2 + sizeof PM_B2 + sizeof PM_SD));
    CHECK(ok == 20000, "v8.3: inference stable on live data"); }
  // 5. FREEZE: PUSH on the plot, recording pauses, knob scrubs, no edit timeout, PUSH = live
  graphSet(GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_GLAT); cfg.gwin = 1; settle();
  nav.focus[PG_GRAPH] = 5; nav.edit = false; key(UK_PUSH);
  CHECK(gGrFrz.on && nav.edit, "v8.3: PUSH on the plot = FROZEN + knob scrubs");
  CHECK(pagePeriodMs(PG_GRAPH) == 100, "v8.3: frozen page redraws at 100 ms (input redraws at once)");
  { const uint32_t s0 = gGrSamples, h0 = gGr[GS_FAST].head; logic(2000); CHECK(gGrSamples == s0 && gGr[GS_FAST].head == (int)h0, "v8.3: recording paused while frozen"); }
  key(UK_ENC, -3); CHECK(gGrFrz.off == 3 * graphWinMs() / 80, "v8.3: knob -3 = cursor 3 steps back (%u ms)", (unsigned)gGrFrz.off);
  key(UK_UP); CHECK(gGrFrz.off == 2 * graphWinMs() / 80, "v8.3: UP = one step later (%u ms)", (unsigned)gGrFrz.off);
  for (int k = 0; k < 10; k++) key(UK_ENC, -100);
  CHECK(gGrFrz.off == graphFrzMaxOff(), "v8.3: cursor clamps at window - 1 s (%u)", (unsigned)gGrFrz.off);
  for (int k = 0; k < 10; k++) key(UK_ENC, 100);
  CHECK(gGrFrz.off == 0, "v8.3: cursor clamps at the freeze moment");
  key(UK_ENC, -18); logic(EDIT_TIMEOUT_MS + 2000); CHECK(nav.edit && gGrFrz.on, "v8.3: no edit timeout while scrubbing a frozen plot");
  render(); CHECK(gPredCur.ok && gPredHold.ok, "v8.3: frozen: prediction at the cursor and at the freeze moment");
  { float v; CHECK(graphValAt(GP_RPM, gGrFrz.tF - gGrFrz.off, v), "v8.3: chips read the value at the cursor"); }
  key(UK_PUSH); CHECK(!gGrFrz.on && !nav.edit, "v8.3: PUSH again = live");
  { const uint32_t s0 = gGrSamples; logic(500); CHECK(gGrSamples > s0, "v8.3: recording resumes after freeze"); }
  // touch: tap the plot freezes, drag scrubs (no page change, even past the swipe distance), tap = live
  { const Rect r = R_GFRZ; tapAt(r.x + r.w / 2, r.y + r.h / 2); CHECK(gGrFrz.on, "v8.3: tap on the plot = freeze");
    Ev e{EV_PRESS, (int16_t)(r.x + r.w - 20), (int16_t)(r.y + 60)}; uiHandle(e);
    for (int x = r.x + r.w - 20; x > r.x + 60; x -= 8) { e.type = EV_MOVE; e.x = (int16_t)x; uiHandle(e); }
    e.type = EV_SWIPE_R; uiHandle(e); e.type = EV_RELEASE; uiHandle(e);
    CHECK(uiPage == PG_GRAPH && gGrFrz.on && gGrFrz.off > graphWinMs() / 2, "v8.3: drag on the frozen plot = cursor (%u ms), no page change", (unsigned)gGrFrz.off);
    tapAt(r.x + 40, r.y + 40); CHECK(!gGrFrz.on, "v8.3: tap on the frozen plot = live"); }
  { key(UK_PUSH); CHECK(gGrFrz.on, "v8.3: freeze again"); key(UK_LEFT); CHECK(gGrFrz.on && !nav.edit, "v8.3: LEFT ends scrubbing, stays frozen"); key(UK_DOWN); CHECK(uiPage != PG_GRAPH && !gGrFrz.on, "v8.3: leaving the page ends the freeze");
    uiGoPage(PG_GRAPH, 1); }
  // 6. gear markers come from the gear channel
  uiGoPage(PG_GRAPH, 1); logic(25000);
  { GMark m[32]; const int n = graphGearMarks(g_host_ms, GLX, graphHistW(), m, 32); CHECK(n >= 2, "v8.3: gear changes marked in 20 s of laps (%d)", n); }
  // 7. NO TEXT OVERLAP, enforced: every frame of a 40 s drive in every layout, live and frozen at many cursor spots
  struct LC { const char *tag; uint8_t p[5]; uint8_t win, mode, pred; };
  const LC lc[] = {
    {"5tr",   {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_GLAT}, 1, 0, 1}, {"4tr", {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, 0}, 1, 0, 1},
    {"1tr",   {GP_SPEED, 0, 0, 0, 0}, 0, 0, 1}, {"3tr60", {GP_BRAKE, GP_GEAR, GP_RPM, 0, 0}, 3, 0, 1},
    {"5slow", {GP_ECT, GP_VBAT, GP_BTFL, GP_BTFR, GP_RIDE}, 2, 0, 1}, {"off", {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_GLONG}, 1, 0, 0},
    {"sweep", {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_DELTA}, 1, 1, 1}, {"gap", {0, GP_TPS, 0, GP_RPM, 0}, 0, 0, 1},
  };
  int frames = 0, bad = 0;
  for (const LC &L : lc) {
    memcpy(cfg.gp, L.p, 5); cfg.gwin = L.win; cfg.gmode = L.mode; cfg.gpred = L.pred; nav.edit = false; nav.focus[PG_GRAPH] = 5;
    for (int t = 0; t < 40; t++) { logic(1000); char tg[48]; snprintf(tg, sizeof tg, "overlap %s live t%d", L.tag, t); bad += frameCheck(tg) ? 1 : 0; frames++; }
    graphFreeze(true); nav.edit = true;
    for (int k = 0; k <= 80; k += 4) { key(UK_ENC, k ? -4 : 0); char tg[48]; snprintf(tg, sizeof tg, "overlap %s frozen off%u", L.tag, (unsigned)gGrFrz.off); bad += frameCheck(tg) ? 1 : 0; frames++; }
    graphFreeze(false); nav.edit = false;
  }
  for (uint8_t th = 0; th < TH_COUNT; th++) { cfg.theme = th; themeApply(); memcpy(cfg.gp, lc[0].p, 5); cfg.gwin = 1; cfg.gmode = 0; cfg.gpred = 1;
    for (int t = 0; t < 5; t++) { logic(700); char tg[48]; snprintf(tg, sizeof tg, "overlap theme %u t%d", th, t); bad += frameCheck(tg) ? 1 : 0; frames++; } }
  cfg.theme = TH_APEX; themeApply();
  printf("v8.3 overlap sweep: %d frames, %d with a layout failure\n", frames, bad);
  CHECK(bad == 0, "v8.3: text overlap sweep (%d of %d frames failed)", bad, frames);
  // 8. AA + SPI cost with the forecast drawn
  memcpy(cfg.gp, lc[0].p, 5); cfg.gwin = 1; cfg.gmode = 0; cfg.gpred = 1; settle();
  { uint32_t aaMax = 0; for (int k = 0; k < 60; k++) { logic(20); gAaPx = 0; render(); if (gAaPx > aaMax) aaMax = gAaPx; }
    printf("v8.3 GRAPHS + AI: AA px max %u (~%.1f ms CPU)\n", (unsigned)aaMax, aaMax * 150.0f / 240e3f);
    CHECK(aaMax * 150.0f / 240e3f < 8.0f, "v8.3: AA cost with prediction %.1f ms per frame", aaMax * 150.0f / 240e3f); }
  { int mx = 0; const int avg = graphLoad(3000, &mx); printf("v8.3 GRAPHS + AI ROLL: avg %d tiles (%.1f ms SPI) per %u ms frame, max %.1f ms\n", avg, spiMs(avg), (unsigned)pagePeriodMs(PG_GRAPH), spiMs(mx));
    CHECK(spiMs(avg) < 0.6f * pagePeriodMs(PG_GRAPH), "v8.3: ROLL + AI SPI %.1f ms per %u ms frame", spiMs(avg), (unsigned)pagePeriodMs(PG_GRAPH)); }
  // 9. previews
  struct PS { const char *tag; uint8_t p[5]; uint8_t win, pred; int frz; };
  const PS ps[] = {
    {"v83_1_predict_4",  {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, 0}, 1, 1, -1},
    {"v83_2_predict_5",  {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_GLAT}, 1, 1, -1},
    {"v83_3_frozen",     {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, 0}, 1, 1, 18},
    {"v83_4_frozen_5",   {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_GEAR}, 1, 1, 40},
    {"v83_5_pred_off",   {GP_RPM, GP_SPEED, GP_TPS, GP_BRAKE, GP_GLAT}, 1, 0, -1},
    {"v83_6_two_10s",    {GP_SPEED, GP_BRAKE, 0, 0, 0}, 0, 1, -1},
    {"v83_7_60s",        {GP_RPM, GP_SPEED, GP_GEAR, 0, 0}, 3, 1, -1},
    {"v83_8_slow",       {GP_ECT, GP_VBAT, GP_BTFL, GP_RPM, 0}, 2, 1, -1},
  };
  for (const PS &s : ps) {
    memcpy(cfg.gp, s.p, 5); cfg.gwin = s.win; cfg.gpred = s.pred; cfg.gmode = 0; nav.edit = false; nav.focus[PG_GRAPH] = s.frz >= 0 ? 5 : 0;
    graphFreeze(false);
    for (int k = 0; k < 60; k++) { logic(50); render(); }        // scales settle
    for (int g = 0; g < 400 && !(V.brkF < 2 && V.tps > 90 && V.spdF > 80); g++) logic(50);   // a straight before braking
    for (int k = 0; k < 8; k++) { logic(50); render(); }
    if (s.frz >= 0) { logic(1600); key(UK_PUSH); key(UK_ENC, -s.frz); }
    settle(); shot(s.tag);
    graphFreeze(false); nav.edit = false;
  }
  for (uint8_t th : {(uint8_t)TH_APEX, (uint8_t)TH_DAY, (uint8_t)TH_NEON, (uint8_t)TH_STEALTH}) {
    cfg.theme = th; themeApply(); memcpy(cfg.gp, ps[0].p, 5); cfg.gwin = 1; cfg.gpred = 1; settle(); for (int k = 0; k < 10; k++) { logic(50); render(); }
    char tg[48]; snprintf(tg, sizeof tg, "v83_theme_%s", THEMES[th].name); for (char *c = tg; *c; c++) if (*c == ' ') *c = '_'; shot(tg);
  }
  cfg = CFG_DEFAULT; themeApply(); scenario(SC_NONE);
}
