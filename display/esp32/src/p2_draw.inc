
// =====================================================================================
// ===================== text engine + design system (v7) ==============================
// =====================================================================================
LGFX_Sprite fb(&lcd);                 // 480x320 RGB565 frame (borrows the PSRAM back buffer)

static inline uint16_t mix565(uint16_t a, uint16_t b, uint8_t t)   // t=0 -> a, 255 -> b
{
  int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
  int r = ar + ((br - ar) * t) / 255, g = ag + ((bg - ag) * t) / 255, bl = ab + ((bb - ab) * t) / 255;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

#ifdef HOST_PREVIEW
void hostText(const char *s, int x, int y, int w, int h);   // layout recorder (host checks only)
void hostCard(int x, int y, int w, int h);
void hostGfx(int x, int y, int w, int h);                  // bars / graphics that text must never cross
static uint32_t gGlyphMiss = 0;                             // glyphs drawn from a smaller size (or missing)
static bool gHostMute = false;                              // v8: decorative copies (glow halo) are not layout text
#endif

// Font sizes = cap height in px (height of 'H' and of the digits). Layout code only uses these.
enum : uint8_t { F9 = 9, F11 = 11, F13 = 13, F16 = 16, F20 = 20, F25 = 25, F32 = 32, F40 = 40, F52 = 52, F68 = 68, F88 = 88, F116 = 116 };

static int fontIdx(int cap)                       // largest size whose cap height <= cap
{
  int k = 0;
  for (int i = 0; i < SFONT_N; i++) if (SFONTS[i]->cap <= cap) k = i;
  return k;
}
static inline const SGlyph *glyphIn(const SFont *f, uint8_t c)
{
  if (c < f->first || c > f->last) return nullptr;
  const SGlyph *g = &f->g[c - f->first];
  return (g->w || g->adv) ? g : nullptr;
}
struct GlyphRef { const SFont *f; const SGlyph *g; int dy; };
// v8: the theme's NUMBER font (caps 25..116, same cap heights as Saira). nullptr slots / missing glyphs -> Saira.
static const SFont *const *gNum = nullptr;
static const SFont *const *const TFONT_SETS[] = {nullptr, TFONT_BARBI, TFONT_CHAKRA, TFONT_RAJ, TFONT_OXA, TFONT_TEKO};
static void themeSet(uint8_t t, uint8_t dial)
{
  if (t >= TH_COUNT) t = 0;
  TH = THEMES[t];
  gNum = TFONT_SETS[(unsigned)TH.font < sizeof(TFONT_SETS) / sizeof(TFONT_SETS[0]) ? (unsigned)TH.font : 0u];
  gDial = dial < DIAL_COUNT ? dial : (uint8_t)DIAL_RING;
}
static inline const SGlyph *numGlyph(int k, uint8_t c)
{ return (gNum && gNum[k]) ? glyphIn(gNum[k], c) : nullptr; }
// The big sizes (52..116) only hold digits and a few letters. A character missing there is taken from
// the next smaller size that has it, sitting on the same baseline (layout tests flag every such use).
static bool glyphRes(int k, char ch, GlyphRef &r, bool count)
{
  uint8_t c = (uint8_t)ch; if (c >= 'a' && c <= 'z') c = (uint8_t)(c - 32);
  if (const SGlyph *tg = numGlyph(k, c)) { r.f = gNum[k]; r.g = tg; r.dy = 0; return true; }
  for (int i = k; i >= 0; i--) {
    const SGlyph *g = glyphIn(SFONTS[i], c);
    if (!g) continue;
    r.f = SFONTS[i]; r.g = g; r.dy = SFONTS[k]->cap - SFONTS[i]->cap;
#ifdef HOST_PREVIEW
    if (count && i != k) gGlyphMiss++;
#else
    (void)count;
#endif
    return true;
  }
#ifdef HOST_PREVIEW
  if (count) gGlyphMiss++;
#endif
  return false;
}

static int txtW(const char *s, int cap)
{
  const int k = fontIdx(cap); int w = 0; GlyphRef r;
  for (; *s; s++) w += glyphRes(k, *s, r, false) ? r.g->adv : SFONTS[k]->space;
  return w;
}
static int capOf(int cap) { return SFONTS[fontIdx(cap)]->cap; }

// Alpha-blit one glyph into the frame buffer. The LGFX 16-bit sprite stores byte-swapped RGB565.
// Fully covered pixels are written directly, edge pixels blended with what is already there, so text
// is correct on any background (cards, bars, chips) without the caller naming the background colour.
static void blitGlyph(const SFont *f, const SGlyph *g, int px, int y, uint16_t col, int cx0, int cy0, int cx1, int cy1)
{
  if (!g->w || !g->h) return;
  uint16_t *buf = (uint16_t *)fb.getBuffer(); if (!buf) return;
  const int gx = px + g->x0, gy = y + g->top;
  const int x0 = gx > cx0 ? gx : cx0, x1 = gx + g->w < cx1 ? gx + g->w : cx1;
  const int y0 = gy > cy0 ? gy : cy0, y1 = gy + g->h < cy1 ? gy + g->h : cy1;
  if (x0 >= x1 || y0 >= y1) return;
  const int stride = (g->w + 1) >> 1;
  const uint8_t *bits = f->bits + g->off;
  const uint16_t cs = (uint16_t)((col >> 8) | (col << 8));
  const int cr = col >> 11, cg = (col >> 5) & 63, cb = col & 31;
  for (int yy = y0; yy < y1; yy++) {
    const uint8_t *row = bits + (size_t)(yy - gy) * stride;
    uint16_t *d = buf + (size_t)yy * SCR_W;
    for (int xx = x0; xx < x1; xx++) {
      const int i = xx - gx;
      const uint8_t a = (i & 1) ? (row[i >> 1] & 15) : (row[i >> 1] >> 4);
      if (!a) continue;
      if (a == 15) { d[xx] = cs; continue; }
      uint16_t v = d[xx]; v = (uint16_t)((v >> 8) | (v << 8));
      int r = v >> 11, gg = (v >> 5) & 63, b = v & 31;
      r += ((cr - r) * a) / 15; gg += ((cg - gg) * a) / 15; b += ((cb - b) * a) / 15;
      v = (uint16_t)((r << 11) | (gg << 5) | b);
      d[xx] = (uint16_t)((v >> 8) | (v << 8));
    }
  }
}

// ---- v8.1 anti-aliased primitives -------------------------------------------------------------------
// The panel is 480x320 (165 ppi), so every curve / diagonal edge drawn with the plain LovyanGFX integer
// fills shows stair steps. These primitives compute the exact pixel COVERAGE of the shape's edge and blend
// it with what is already in the frame, so edges look like a higher-resolution screen. Interior pixels are
// written solid (no blend cost). They write straight into the sprite buffer (RGB565, byte-swapped as the
// panel wants it) and honour the current clip rect. Geometry is continuous: pixel (x, y) covers
// [x, x+1) x [y, y+1). Shapes that share an edge must be ONE polygon (two AA halves leave a faint seam).
#ifdef HOST_PREVIEW
static uint32_t gAaPx = 0;                          // host: pixels touched by AA primitives (CPU cost estimate)
#define AA_COUNT(n) (gAaPx += (uint32_t)(n))
#else
#define AA_COUNT(n) ((void)0)
#endif
static inline uint16_t sw16(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }
struct AAClip { int x0, y0, x1, y1, w; uint16_t *buf; };
static inline AAClip aaClip()
{
  int32_t cx, cy, cw, ch; fb.getClipRect(&cx, &cy, &cw, &ch);
  AAClip k; k.x0 = (int)cx; k.y0 = (int)cy; k.x1 = (int)(cx + cw); k.y1 = (int)(cy + ch);
  k.w = (int)fb.width(); k.buf = (uint16_t *)fb.getBuffer();
  if (k.x0 < 0) k.x0 = 0; if (k.y0 < 0) k.y0 = 0;
  if (k.x1 > k.w) k.x1 = k.w; if (k.y1 > (int)fb.height()) k.y1 = (int)fb.height();
  return k;
}
static inline void aaPx(const AAClip &k, int x, int y, uint16_t col, float a)
{
  if (a <= 0.004f || x < k.x0 || x >= k.x1 || y < k.y0 || y >= k.y1) return;
  uint16_t &p = k.buf[y * k.w + x];
  p = a >= 0.996f ? sw16(col) : sw16(mix565(sw16(p), col, (uint8_t)(a * 255.0f + 0.5f)));
}
static inline void aaRun(const AAClip &k, int x0, int x1, int y, uint16_t col)      // solid [x0, x1)
{
  if (y < k.y0 || y >= k.y1) return;
  if (x0 < k.x0) x0 = k.x0; if (x1 > k.x1) x1 = k.x1;
  const uint16_t s = sw16(col); uint16_t *p = k.buf + y * k.w;
  for (int x = x0; x < x1; x++) p[x] = s;
}
static inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// convex polygon (any winding), 4 sub-scanlines per row, exact horizontal coverage on each
static void aaPoly(const float *px, const float *py, int n, uint16_t col)
{
  if (!fb.getBuffer() || n < 3) return;
  const AAClip k = aaClip();
  float ymin = py[0], ymax = py[0];
  for (int i = 1; i < n; i++) { if (py[i] < ymin) ymin = py[i]; if (py[i] > ymax) ymax = py[i]; }
  int ya = (int)floorf(ymin), yb = (int)ceilf(ymax);
  if (ya < k.y0) ya = k.y0; if (yb > k.y1) yb = k.y1;
  constexpr int S = 4;
  for (int y = ya; y < yb; y++) {
    float L[S], R[S], lmin = 1e9f, lmax = -1e9f, rmin = 1e9f, rmax = -1e9f; int ns = 0;
    for (int s = 0; s < S; s++) {
      const float sy = y + (s + 0.5f) / S; float xl = 1e9f, xr = -1e9f;
      for (int i = 0; i < n; i++) {
        const int j = i + 1 < n ? i + 1 : 0; const float y0 = py[i], y1 = py[j];
        if ((sy >= y0 && sy < y1) || (sy >= y1 && sy < y0)) {
          const float x = px[i] + (sy - y0) * (px[j] - px[i]) / (y1 - y0);
          if (x < xl) xl = x; if (x > xr) xr = x;
        }
      }
      L[s] = xl; R[s] = xr;
      if (xl < xr) { ns++; if (xl < lmin) lmin = xl; if (xl > lmax) lmax = xl; if (xr < rmin) rmin = xr; if (xr > rmax) rmax = xr; }
    }
    if (!ns) continue;
    auto cov = [&](int x) { float a = 0; for (int s = 0; s < S; s++) { const float o = fminf(R[s], x + 1.0f) - fmaxf(L[s], (float)x); if (o > 0) a += o; } return a / S; };
    const int xa = (int)floorf(lmin), xe = (int)ceilf(rmax);
    if (ns == S && ceilf(lmax) < floorf(rmin)) {
      const int c0 = (int)ceilf(lmax), c1 = (int)floorf(rmin);
      for (int x = xa; x < c0; x++) aaPx(k, x, y, col, cov(x));
      aaRun(k, c0, c1, y, col);
      for (int x = c1; x < xe; x++) aaPx(k, x, y, col, cov(x));
      AA_COUNT((c0 - xa) + (xe - c1));
    } else {
      for (int x = xa; x < xe; x++) aaPx(k, x, y, col, cov(x));
      AA_COUNT(xe - xa);
    }
  }
}
static inline void aaQuad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, uint16_t c)
{ const float px[4] = {x0, x1, x2, x3}, py[4] = {y0, y1, y2, y3}; aaPoly(px, py, 4, c); }
// integer pixel-centre triangle (drop-in for fb.fillTriangle)
static inline void aaTri(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c)
{ const float px[3] = {x0 + 0.5f, x1 + 0.5f, x2 + 0.5f}, py[3] = {y0 + 0.5f, y1 + 0.5f, y2 + 0.5f}; aaPoly(px, py, 3, c); }
// line of width w between pixel centres, square ends extended by w/2 (drop-in for fb.drawLine with w = 1)
static void aaLineF(float x0, float y0, float x1, float y1, float w, uint16_t c)
{
  float dx = x1 - x0, dy = y1 - y0; const float l = sqrtf(dx * dx + dy * dy);
  if (l < 0.01f) { dx = 1; dy = 0; } else { dx /= l; dy /= l; }
  const float h = w * 0.5f, ex = dx * h, ey = dy * h, nx = -dy * h, ny = dx * h;
  aaQuad(x0 - ex + nx, y0 - ey + ny, x1 + ex + nx, y1 + ey + ny, x1 + ex - nx, y1 + ey - ny, x0 - ex - nx, y0 - ey - ny, c);
}
static inline void aaLine(int x0, int y0, int x1, int y1, uint16_t c) { aaLineF(x0 + 0.5f, y0 + 0.5f, x1 + 0.5f, y1 + 0.5f, 1.0f, c); }

// annular sector: radii r0..r1 (r0 = 0 -> pie / disc), angles a0..a1 in degrees, screen y down (clockwise).
// Cost: only the sector's bounding box is scanned; with no wedge (full ring / disc) the interior is written as
// solid runs, so only the 1-2 px wide edges pay for coverage maths.
static void aaArc(float cx, float cy, float r0, float r1, float a0, float a1, uint16_t col, bool softEnds = true)
{
  if (!fb.getBuffer() || r1 <= 0) return;
  if (a1 < a0) { const float t = a0; a0 = a1; a1 = t; }
  const AAClip k = aaClip();
  const bool full = a1 - a0 >= 359.99f, wide = a1 - a0 > 180.0f;
  const float u0x = cosf(a0 * (float)DEG_TO_RAD), u0y = sinf(a0 * (float)DEG_TO_RAD);
  const float u1x = cosf(a1 * (float)DEG_TO_RAD), u1y = sinf(a1 * (float)DEG_TO_RAD);
  const float ro = r1 + 0.5f, ri = r0 > 0 ? r0 - 0.5f : -1.0f;
  const float ro2 = ro * ro, oin2 = (r1 - 0.5f) * (r1 - 0.5f), iout2 = r0 > 0 ? (r0 + 0.5f) * (r0 + 0.5f) : 0.0f;
  // bounding box of the sector (end points, plus the axis extremes the sweep passes)
  float bx0 = cx - ro, bx1 = cx + ro, by0 = cy - ro, by1 = cy + ro;
  if (!full) {
    float xs[12], ys[12]; int n = 0;
    const float rr[2] = {r0 > 0 ? r0 : 0.0f, r1};
    for (float rad : rr) { xs[n] = cx + rad * u0x; ys[n++] = cy + rad * u0y; xs[n] = cx + rad * u1x; ys[n++] = cy + rad * u1y; }
    for (int q = (int)ceilf(a0 / 90.0f); q * 90.0f <= a1 && n < 12; q++) {
      const int m = ((q % 4) + 4) % 4;
      xs[n] = cx + (m == 0 ? r1 : (m == 2 ? -r1 : 0)); ys[n++] = cy + (m == 1 ? r1 : (m == 3 ? -r1 : 0));
    }
    bx0 = bx1 = xs[0]; by0 = by1 = ys[0];
    for (int i = 1; i < n; i++) { bx0 = fminf(bx0, xs[i]); bx1 = fmaxf(bx1, xs[i]); by0 = fminf(by0, ys[i]); by1 = fmaxf(by1, ys[i]); }
    bx0 -= 1.5f; bx1 += 1.5f; by0 -= 1.5f; by1 += 1.5f;
  }
  int ya = (int)floorf(by0), yb = (int)ceilf(by1), xa = (int)floorf(bx0), xb = (int)ceilf(bx1);
  if (ya < k.y0) ya = k.y0; if (yb > k.y1) yb = k.y1; if (xa < k.x0) xa = k.x0; if (xb > k.x1) xb = k.x1;
  uint32_t evals = 0;
  for (int y = ya; y < yb; y++) {
    const float dy = y + 0.5f - cy, dy2 = dy * dy; if (dy2 >= ro2) continue;
    const float xo = sqrtf(ro2 - dy2), xi = (ri > 0 && fabsf(dy) < ri) ? sqrtf(ri * ri - dy2) : 0.0f;
    const float so = oin2 > dy2 ? sqrtf(oin2 - dy2) : -1.0f, si = iout2 > dy2 ? sqrtf(iout2 - dy2) : 0.0f;
    int sa = (int)floorf(cx - xo), sb = (int)ceilf(cx - xi + 0.5f), sc = (int)floorf(cx + xi - 0.5f), sd = (int)ceilf(cx + xo);
    if (xi <= 0 || sc <= sb) { sb = sd; sc = sd; }                     // one span
    if (sa < xa) sa = xa; if (sd > xb) sd = xb;
    for (int x = sa; x < sd; x++) {
      if (x == sb) { x = sc - 1; continue; }                            // skip the hole
      const float dx = x + 0.5f - cx, d2 = dx * dx + dy2;
      float ca = 1.0f;                                                  // angular coverage first: cheap, rejects most
      if (!full) {
        const float c0 = clamp01(u0x * dy - u0y * dx + 0.5f), c1 = clamp01(dx * u1y - dy * u1x + 0.5f);
        if (softEnds) ca = wide ? fmaxf(c0, c1) : fminf(c0, c1);
        else ca = (wide ? (c0 >= 0.5f || c1 >= 0.5f) : (c0 >= 0.5f && c1 > 0.5f)) ? 1.0f : 0.0f;   // hard cut: slices tile exactly
        if (ca <= 0.004f) continue;
      }
      float c;
      if (d2 <= oin2 && d2 >= iout2) {
        if (full && so > 0) {                                           // solid run to the end of this band
          int e = dx < 0 ? (si > 0 ? (int)floorf(cx - si - 0.5f) : (int)floorf(cx + so - 0.5f)) : (int)floorf(cx + so - 0.5f);
          if (e >= sd) e = sd - 1; if (e < x) e = x;
          aaRun(k, x, e + 1, y, col); x = e; continue;
        }
        c = ca;
      } else {
        if (d2 >= ro2 || (ri > 0 && d2 <= ri * ri)) continue;
        const float d = sqrtf(d2); c = clamp01(ro - d) * ca; if (ri > -1.0f) c *= clamp01(d - ri); evals++;
      }
      if (c >= 0.996f) { k.buf[y * k.w + x] = sw16(col); continue; }   // interior: plain store (x, y already clipped)
      if (c > 0.004f) { evals++; aaPx(k, x, y, col, c); }
    }
  }
  AA_COUNT(evals);
}
static inline void aaCircle(int x, int y, int r, uint16_t c) { aaArc(x + 0.5f, y + 0.5f, 0, r + 0.5f, 0, 360, c); }   // = fillCircle
static inline void aaRing(int x, int y, int r, uint16_t c) { aaArc(x + 0.5f, y + 0.5f, r - 0.5f, r + 0.5f, 0, 360, c); }  // = drawCircle
// solid bar of fractional width wf from x: whole pixels + one coverage-blended column (smooth motion)
static void hFillF(int x, int y, float wf, int h, uint16_t c)
{
  if (wf <= 0 || h <= 0 || !fb.getBuffer()) return;
  const int n = (int)wf; const float fr = wf - n;
  if (n > 0) fb.fillRect(x, y, n, h, c);
  if (fr > 0.004f) { const AAClip k = aaClip(); for (int j = 0; j < h; j++) aaPx(k, x + n, y + j, c, fr); }
}
// rounded rectangle on the pixel box [x, x+w) x [y, y+h) (drop-in for fb.fillRoundRect)
static void aaRRect(int x, int y, int w, int h, int r, uint16_t c)
{
  if (w <= 0 || h <= 0) return;
  if (r > w / 2) r = w / 2; if (r > h / 2) r = h / 2;
  if (r <= 0) { fb.fillRect(x, y, w, h, c); return; }
  if (r <= 2) { fb.fillRoundRect(x, y, w, h, r, c); return; }       // 2 px corners: AA invisible, not worth the cost
  fb.fillRect(x + r, y, w - 2 * r, h, c);
  fb.fillRect(x, y + r, r, h - 2 * r, c); fb.fillRect(x + w - r, y + r, r, h - 2 * r, c);
  aaArc(x + r, y + r, 0, r, 180, 270, c);           aaArc(x + w - r, y + r, 0, r, 270, 360, c);
  aaArc(x + w - r, y + h - r, 0, r, 0, 90, c);      aaArc(x + r, y + h - r, 0, r, 90, 180, c);
}
// 1 px rounded outline inside the same box (drop-in for fb.drawRoundRect)
static void aaRRectLine(int x, int y, int w, int h, int r, uint16_t c)
{
  if (w <= 1 || h <= 1) return;
  if (r > w / 2) r = w / 2; if (r > h / 2) r = h / 2;
  if (r <= 0) { fb.drawRect(x, y, w, h, c); return; }
  fb.drawFastHLine(x + r, y, w - 2 * r, c); fb.drawFastHLine(x + r, y + h - 1, w - 2 * r, c);
  fb.drawFastVLine(x, y + r, h - 2 * r, c); fb.drawFastVLine(x + w - 1, y + r, h - 2 * r, c);
  const float a = r - 1.0f > 0 ? r - 1.0f : 0.01f;
  aaArc(x + r, y + r, a, r, 180, 270, c);           aaArc(x + w - r, y + r, a, r, 270, 360, c);
  aaArc(x + w - r, y + h - r, a, r, 0, 90, c);      aaArc(x + r, y + h - r, a, r, 90, 180, c);
}

// y = TOP of the capitals (digits/upper case). Returns the drawn width.
static int txt(const char *s, int x, int y, int cap, uint16_t col, Align al = AL_L)
{
  const int k = fontIdx(cap); const SFont *F = SFONTS[k];
  const int w = txtW(s, cap);
  if (al == AL_R) x -= w; else if (al == AL_C) x -= w / 2;
#ifdef HOST_PREVIEW
  if (!gHostMute) hostText(s, x, y, w, F->cap);
#endif
  int32_t cx, cy, cw, ch; fb.getClipRect(&cx, &cy, &cw, &ch);
  int px = x; GlyphRef r;
  for (; *s; s++) {
    if (!glyphRes(k, *s, r, true)) { px += F->space; continue; }
    blitGlyph(r.f, r.g, px, y + r.dy, col, cx, cy, cx + cw, cy + ch);
    px += r.g->adv;
  }
  return w;
}
// vertically centred on cy
static inline int txtM(const char *s, int x, int cy, int cap, uint16_t col, Align al = AL_L)
{ return txt(s, x, cy - capOf(cap) / 2, cap, col, al); }
// baseline = yb; shrinks through the size list until the text fits maxW. Returns the cap used.
static bool hasAll(const char *s, int k)          // every glyph of s exists in size k (big sizes are digits-only)
{
  for (; *s; s++) { uint8_t c = (uint8_t)*s; if (c >= 'a' && c <= 'z') c = (uint8_t)(c - 32); if (c != ' ' && !glyphIn(SFONTS[k], c) && !numGlyph(k, c)) return false; }
  return true;
}
// "no data" is drawn small: a giant "--" reads as a fault, a small one as "nothing yet"
static bool isNoData(const char *s) { return s[0] == '-' && (s[1] == '-' || s[1] == 0 || s[1] == ':') && !(s[1] && s[2] >= '0' && s[2] <= '9'); }
static int txtFit(const char *s, int x, int yb, int maxW, int capMax, uint16_t col, Align al = AL_L)
{
  if (isNoData(s) && capMax > F32) capMax = F32;
  int k = fontIdx(capMax);
  while (k > 0 && (txtW(s, SFONTS[k]->cap) > maxW || !hasAll(s, k))) k--;
  const int c = SFONTS[k]->cap;
  txt(s, x, yb - c, c, col, al);
  return c;
}

// ---- design system: 8 px grid, content box X0..X1 x Y0..Y1, mode colour bar on the left edge ----
static constexpr int EDGE_W = 5, X0 = 13, X1 = 472, Y0 = 8, Y1 = 312, GAP = 8, CW_FULL = X1 - X0;
static constexpr int RAD = 8;                     // card corner radius

// v8: the card SHAPE is the theme's signature. Everything stays inside (x, y, w, h), so layouts and the
// host "nothing outside its card" checks are identical for every theme. deco = theme ornaments (accent tick,
// brackets, glow) - off for bar fills and buttons.
static void shape(int x, int y, int w, int h, uint16_t fill, bool deco)
{
  if (w <= 0 || h <= 0) return;
  const int r = TH.rad < h / 2 ? TH.rad : h / 2;
  switch (TH.style) {
    case CS_SKEW: {                                  // parallelogram, 7 px lean, orange tick top-left
      const int k = h / 7 < 7 ? (h / 7 < 2 ? 2 : h / 7) : 7;
      aaQuad(x + k, y, x + w, y, x + w - k, y + h, x, y + h, fill);   // one AA polygon: clean slanted edges
      if (deco && w > 60) aaQuad(x + k + 2, y, x + k + 24, y, x + k + 24 - 3.0f * k / h, y + 3, x + k + 2 - 3.0f * k / h, y + 3, TH.accent);
      break; }
    case CS_CHAMFER: {                               // cut top-left / bottom-right corners, hairline edge
      const int k = h >= 40 ? 9 : 5;
      if (deco) {                                    // hairline = outer hexagon in C_LINE, card body inset 1 px
        const float ox[6] = {(float)x + k, (float)x + w, (float)x + w, (float)x + w - k, (float)x, (float)x};
        const float oy[6] = {(float)y, (float)y, (float)y + h - k, (float)y + h, (float)y + h, (float)y + k};
        aaPoly(ox, oy, 6, C_LINE);
        const float e = 0.4142f;                     // inset of a 45-degree corner for a 1 px border
        const float ix[6] = {x + k + e, x + w - 1.0f, x + w - 1.0f, x + w - k - e, x + 1.0f, x + 1.0f};
        const float iy[6] = {y + 1.0f, y + 1.0f, y + h - k - e, y + h - 1.0f, y + h - 1.0f, y + k + e};
        aaPoly(ix, iy, 6, fill);
      } else {
        const float ox[6] = {(float)x + k, (float)x + w, (float)x + w, (float)x + w - k, (float)x, (float)x};
        const float oy[6] = {(float)y, (float)y, (float)y + h - k, (float)y + h, (float)y + h, (float)y + k};
        aaPoly(ox, oy, 6, fill);
      }
      break; }
    case CS_TAB:                                     // F1 wheel tile: square-ish, coloured top tab
      aaRRect(x, y, w, h, r, fill);
      if (deco) fb.fillRect(x + 1, y, w - 2, 3, TH.accent);
      break;
    case CS_LINE:                                    // no box: hairline on top, a short accent where it is a card
      if (fill != C_PANEL) fb.fillRect(x, y, w, h, fill);
      if (deco) { fb.drawFastHLine(x, y, w, C_LINE); }
      break;
    case CS_GLOW: {                                  // neon: bright edge + 2 inner falloff rings (inner glow, no blur cost)
      aaRRect(x, y, w, h, r, fill);
      if (deco) {
        aaRRectLine(x + 2, y + 2, w - 4, h - 4, r, mix565(fill, TH.accent, 45));
        aaRRectLine(x + 1, y + 1, w - 2, h - 2, r, mix565(fill, TH.accent, 110));
        aaRRectLine(x, y, w, h, r, mix565(TH.accent, 0xFFFF, 40));
      }
      break; }
    case CS_LIGHT:                                   // daylight: white card with a 2 px drop shade
      aaRRect(x, y, w, h, r, deco ? mix565(C_BG, 0x0000, 45) : fill);
      if (deco) aaRRect(x, y, w, h - 2, r, fill);
      break;
    case CS_BRACKET:                                 // engineer: square card, corner brackets
      fb.fillRect(x, y, w, h, fill);
      if (deco && w > 24 && h > 24) {
        const uint16_t e = C_LINE; const int L = 8;
        fb.fillRect(x, y, L, 2, e); fb.fillRect(x, y, 2, L, e);
        fb.fillRect(x + w - L, y, L, 2, e); fb.fillRect(x + w - 2, y, 2, L, e);
        fb.fillRect(x, y + h - 2, L, 2, e); fb.fillRect(x, y + h - L, 2, L, e);
        fb.fillRect(x + w - L, y + h - 2, L, 2, e); fb.fillRect(x + w - 2, y + h - L, 2, L, e);
      }
      break;
    case CS_BEZEL:                                   // GT cluster: rounded pod, chrome rim, top highlight
      aaRRect(x, y, w, h, r, fill);
      if (deco) { aaRRectLine(x, y, w, h, r, C_LINE); fb.drawFastHLine(x + r, y + 1, w - 2 * r, mix565(C_LINE, 0xFFFF, 60)); }
      break;
    case CS_LCD:                                     // segment-LCD window: square, thin printed frame
      fb.fillRect(x, y, w, h, fill);
      if (deco) fb.drawRect(x, y, w, h, C_LINE);
      break;
    default:
      aaRRect(x, y, w, h, r, fill);
      break;
  }
}
static void card(int x, int y, int w, int h, uint16_t fill = C_PANEL)
{
  shape(x, y, w, h, fill, true);
#ifdef HOST_PREVIEW
  hostCard(x, y, w, h);
#endif
}
static inline void label(const char *s, int x, int y, uint16_t c = C_LABEL) { txt(s, x, y, F13, c); }   // y = cap top
static inline void cardLabel(const char *s, int x, int y, uint16_t c = C_LABEL) { txt(s, x + 12, y + 11, F13, c); }

// Card with a label (top-left) and a big value (bottom-right, baseline 12 px above the card bottom).
// The value shrinks to fit; the unit sits after it in grey.
static void valueCard(int x, int y, int w, int h, const char *lbl, const char *val, const char *unit, uint16_t col,
                      int capMax, uint16_t fill = C_PANEL)
{
  card(x, y, w, h, fill);
  if (lbl && lbl[0]) cardLabel(lbl, x, y);
  const int yb = y + h - 12;
  int uw = 0;
  if (unit && unit[0]) { uw = txtW(unit, F16) + 6; txt(unit, x + w - 12, yb - F16, F16, C_LABEL, AL_R); }
  int maxCap = capMax, room = h - 12 - (lbl && lbl[0] ? 30 : 12);
  while (maxCap > F13 && capOf(maxCap) > room) maxCap = capOf(maxCap) - 1;
  txtFit(val, x + w - 12 - uw, yb, w - 24 - uw, maxCap, col, AL_R);
}

// label left, value right, one line. y = row top, row height 32 (cap 20 values) / 28 (cap 16)
static void statRow(int x, int y, int w, const char *lbl, const char *val, uint16_t col, int capV = F20)
{
  const int yb = y + (capV >= F20 ? 26 : 22);
  txt(lbl, x, yb - F13, F13, C_LABEL);
  const int lw = txtW(lbl, F13) + 12;
  txtFit(val, x + w, yb, w - lw, capV, col, AL_R);
}

static void hbar(int x, int y, int w, int h, float frac, uint16_t col, uint16_t track = C_TRACK)
{
  const int r = h >= 12 ? 4 : h / 2;
#ifdef HOST_PREVIEW
  hostGfx(x, y, w, h);
#endif
  aaRRect(x, y, w, h, r, track);
  const int fw = (int)(clampf(frac, 0, 1) * w + 0.5f);
  if (fw >= 2) aaRRect(x, y, fw, h, r, col);
}

static void chip(int x, int y, int w, int h, const char *t, uint16_t fill, uint16_t fg)
{
  aaRRect(x, y, w, h, h / 2 > 10 ? 10 : h / 2, fill);
  const int cap = h >= 44 ? F25 : (h >= 30 ? F16 : F13);
  const int c = capOf(cap); int k = fontIdx(cap);
  while (k > 0 && txtW(t, SFONTS[k]->cap) > w - 16) k--;
  txt(t, x + w / 2, y + (h - SFONTS[k]->cap) / 2, SFONTS[k]->cap, fg, AL_C); (void)c;
}

static void button(const Rect &r, const char *lbl, BtnStyle st, bool pressed)
{
  uint16_t fill = C_PANEL2, fg = C_WHITE;
  switch (st) {
    case BS_GO:     fill = C_GO_BG; break;
    case BS_DANGER: fill = C_STOP_BG; break;
    case BS_ARMED:  fill = C_RED; break;
    case BS_OFF:    fill = C_PANEL; fg = C_DIM; break;
    default: break;
  }
  if (pressed) fill = mix565(fill, C_WHITE, 60);
  shape(r.x, r.y, r.w, r.h, fill, st == BS_NORMAL || st == BS_OFF);
#ifdef HOST_PREVIEW
  hostCard(r.x, r.y, r.w, r.h);
#endif
  int k = fontIdx(r.h >= 52 ? F25 : F20);
  while (k > 0 && txtW(lbl, SFONTS[k]->cap) > r.w - 20) k--;
  txt(lbl, r.x + r.w / 2, r.y + (r.h - SFONTS[k]->cap) / 2, SFONTS[k]->cap, fg, AL_C);
}

// time formats: lap "1:23.45", >= 10 min "12:34.5"; delta "+0.43" / "-12.3" (one decimal past 10 s)
void fmtLap(uint32_t ms, char *out, size_t n)
{
  const uint32_t m = ms / 60000, s = ms / 1000 % 60, cs = ms / 10 % 100;
  if (m >= 100) snprintf(out, n, "99:59.9");
  else if (m >= 10) snprintf(out, n, "%lu:%02lu.%lu", (unsigned long)m, (unsigned long)s, (unsigned long)(cs / 10));
  else snprintf(out, n, "%lu:%02lu.%02lu", (unsigned long)m, (unsigned long)s, (unsigned long)cs);
}
static void fmtDelta(int32_t ms, char *out, size_t n)
{
  const int32_t a = ms < 0 ? -ms : ms; const char sg = ms < 0 ? '-' : '+';
  if (a >= 100000) snprintf(out, n, "%c99.9", sg);
  else if (a >= 10000) snprintf(out, n, "%c%ld.%ld", sg, (long)(a / 1000), (long)(a / 100 % 10));
  else snprintf(out, n, "%c%ld.%02ld", sg, (long)(a / 1000), (long)(a / 10 % 100));
}
static void fmtSec(uint32_t ms, char *out, size_t n)   // sector "23.45", >= 60 s as lap format
{
  if (ms >= 60000) fmtLap(ms, out, n);
  else snprintf(out, n, "%lu.%02lu", (unsigned long)(ms / 1000), (unsigned long)(ms / 10 % 100));
}
