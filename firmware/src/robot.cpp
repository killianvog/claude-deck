// Robot generator. Every random decision costs exactly one rng draw, in the same order as the
// playground's JS, so changing the option lists below gives the same robots as the playground
// with the same settings. The list order matters too.
#include <math.h>
#include <string.h>
#include "robot.h"

// ---- settings chosen in the playground ------------------------------------------------
enum { T_NONE, T_BUMP, T_BRIM, T_CROWN, T_ANTENNA };
enum { E_PAIR, E_STACK, E_TALL };
enum { L_STRAIGHT, L_FEET_OUT, L_FEET_IN, L_BENT };
enum { LC_SOLID, LC_STRIPED, LC_BOOTS };

static const int TOPPERS[]    = {T_NONE, T_BUMP, T_BRIM, T_CROWN, T_ANTENNA};
static const int EYES[]       = {E_STACK, E_PAIR};
static const int LEG_STYLES[] = {L_STRAIGHT, L_FEET_OUT, L_FEET_IN, L_BENT};
static const int LEG_COLORS[] = {LC_BOOTS, LC_SOLID};
static const bool USE_COLLAR = true, USE_BODY = true, USE_ROUNDED = true, USE_QUAD = true;
// Entries 2 and 9 were oranges (0xFF9F1C, 0xC9612C): on the deck orange means only "needs you",
// so they became violet and lime. Same slots, so every robot keeps its shape.
static const uint32_t PALETTE[] = {0xF2353D, 0xFF5CC0, 0x8F4FD8, 0xC4A72A, 0x0E6B2B, 0x2E97A6,
                                   0x129BE8, 0x3340F5, 0x4B56C8, 0x86B817, 0xB87A40};
static const uint32_t WHITE = 0xFFFFFF, BLACK = 0x0B0B0B;

#define COUNT(a) (int)(sizeof(a) / sizeof((a)[0]))

// ---- deterministic randomness: FNV-1a seed, xorshift32 ----------------------------------
static uint32_t fnv1a(const char *s, char extra = 0) {
  uint32_t h = 0x811c9dc5;
  for (; *s; s++) { h ^= (uint8_t)*s; h *= 0x01000193; }
  if (extra) { h ^= (uint8_t)extra; h *= 0x01000193; }
  return h;
}

struct Rng {
  uint32_t s;
  explicit Rng(uint32_t seed) : s(seed ? seed : 0x9E3779B9) { next(); next(); }
  uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
  int n(int k) { return (int)(next() % (uint32_t)k); }
  template <class T, int N> T pick(const T (&a)[N]) { return a[next() % N]; }
};

static int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }

struct Gen {
  Robot &r;
  Rng R;
  Gen(Robot &r, uint32_t seed) : r(r), R(seed) {}

  uint32_t color(uint32_t a1 = 0, uint32_t a2 = 0) {
    uint32_t c = R.pick(PALETTE);
    for (int i = 0; i < 6 && (c == a1 || c == a2); i++) c = R.pick(PALETTE);
    return c;
  }
  void sym(int x, int y, uint32_t c) {
    if (y < 0 || y > 11 || x < 0 || x > 5) return;
    r.g[y][x] = c; r.g[y][11 - x] = c;
  }
  void span(int y, int w, uint32_t c) { for (int x = (12 - w) / 2; x < 6; x++) sym(x, y, c); }

  int ly0, legN, lw;
  uint32_t la, lb, lc;
  int lcMode, bootRows;
  uint32_t legColor(int row) {
    if (lcMode == LC_SOLID) return la;
    if (lcMode == LC_BOOTS) return row > 11 - bootRows ? lb : la;
    const uint32_t seq[3] = {la, lb, lc};
    return seq[(row - ly0) % 3];
  }
  void fill(int x0, int x1, int row) { for (int x = x0; x <= x1; x++) sym(x, row, legColor(row)); }
  void leg(int x, int w, int st) {
    static const int SHIFT[] = {-2, 2}, FOOT[] = {1, 2};
    int m = ly0 + legN / 2;
    int x2 = clampi(x + R.pick(SHIFT), 0, 5 - w);
    int foot = R.pick(FOOT);
    for (int row = ly0; row <= 11; row++) {
      if (st == L_BENT) {
        if (row < m) fill(x, x + w - 1, row);
        else if (row == m) fill(x < x2 ? x : x2, (x > x2 ? x : x2) + w - 1, row);
        else fill(x2, x2 + w - 1, row);
      } else fill(x, x + w - 1, row);
    }
    if (st == L_FEET_OUT) fill(x - foot < 0 ? 0 : x - foot, x + w - 1, 11);
    if (st == L_FEET_IN) fill(x, x + w - 1 + foot > 4 ? 4 : x + w - 1 + foot, 11);
  }

  void addEye(int y, int h, int look, const uint32_t *lids, int x0) {
    if (r.n_eyes >= COUNT(r.eyes)) return;
    RobotEye &e = r.eyes[r.n_eyes++];
    e.x0 = x0; e.y = y; e.h = h; e.look = look;
    for (int i = 0; i < 3; i++) e.lids[i] = i < h ? lids[i] : 0;
  }

  void run() {
    static const int HW[] = {10, 12}, HR_TALL[] = {3, 4}, HR_STACK[] = {2, 3}, HR_PAIR[] = {2, 3, 3, 4};
    static const int CW_OFF[] = {0, 2}, BODY_ROWS[] = {0, 0, 1, 2, 2, 3}, BODY_W[] = {4, 6, 8};
    static const int BUMP_W[] = {2, 4}, CROWN_STEP[] = {2, 3}, ANT_X[] = {2, 3, 4};
    static const int BAND[] = {0, 0, 2, 3};  // solid, solid, split, eye
    static const int ER3[] = {0, 1, 1, 2}, ER4[] = {1, 1, 2}, GAP12[] = {2, 4};
    static const int LOOK[] = {-1, 0, 0, 1}, LOOK3[] = {-1, 0, 1}, LW[] = {1, 2, 2};

    int hw = R.pick(HW);
    int eyeStyle = R.pick(EYES);
    int headRows = eyeStyle == E_TALL ? R.pick(HR_TALL) : eyeStyle == E_STACK ? R.pick(HR_STACK) : R.pick(HR_PAIR);
    int topper = R.pick(TOPPERS);
    int topRows = topper == T_ANTENNA ? 2 : topper == T_NONE ? 0 : 1;
    int collarRoll = R.n(3);
    int collar = USE_COLLAR && collarRoll > 0 ? 1 : 0;
    int collarW = hw - R.pick(CW_OFF);
    int bodyRoll = R.pick(BODY_ROWS);
    int bodyRows = USE_BODY ? bodyRoll : 0;
    int bodyW = R.pick(BODY_W);
    int roundRoll = R.n(3);
    while (topRows + headRows + collar + bodyRows + 3 > 12) { if (bodyRows) bodyRows--; else collar = 0; }
    int legRows = 12 - (topRows + headRows + collar + bodyRows);
    if (legRows > 6) legRows = 6;
    int y = 12 - (topRows + headRows + collar + bodyRows + legRows);

    uint32_t tc = color();
    if (topper == T_BUMP) span(y, R.pick(BUMP_W), tc);
    else if (topper == T_BRIM) span(y, hw - 2, tc);
    else if (topper == T_CROWN) { for (int x = (12 - hw) / 2; x < 6; x += R.pick(CROWN_STEP)) sym(x, y, tc); }
    else if (topper == T_ANTENNA) { int ax = R.pick(ANT_X); sym(ax, y, tc); sym(ax, y + 1, color(tc)); }
    y += topRows;

    int band = eyeStyle == E_STACK ? 2 : R.pick(BAND);  // 0 solid, 2 split, 3 eye
    int eyeRow = eyeStyle == E_PAIR ? (headRows == 2 ? R.n(2) : headRows == 3 ? R.pick(ER3) : R.pick(ER4))
               : eyeStyle == E_TALL ? R.n(headRows - 2) : 0;
    int eyeH = eyeStyle == E_TALL ? 3 : 1;
    uint32_t c0 = color(tc);
    uint32_t c1 = color(c0, tc);
    uint32_t head[4], prev = tc;
    for (int row = 0; row < headRows; row++) {
      bool isEye = row >= eyeRow && row < eyeRow + eyeH;
      uint32_t c = band == 0 ? c0 : band == 3 ? (isEye ? c0 : c1) : (row == 0 ? c0 : color(prev));
      head[row] = c; prev = c;
      int w = (row == 0 && USE_ROUNDED && roundRoll == 0 && headRows >= 3) ? hw - 2 : hw;
      span(y + row, w, c);
    }

    int gap = hw == 12 ? R.pick(GAP12) : 2;
    int look = R.pick(LOOK);
    int lx = 6 - gap / 2 - 3, rx = 6 + gap / 2;
    if (eyeStyle == E_STACK) {
      for (int row = 0; row < headRows; row++) {
        int lk = R.pick(LOOK3);
        addEye(y + row, 1, lk, &head[row], lx); addEye(y + row, 1, lk, &head[row], rx);
      }
    } else {
      addEye(y + eyeRow, eyeH, look, &head[eyeRow], lx); addEye(y + eyeRow, eyeH, look, &head[eyeRow], rx);
    }
    y += headRows;

    uint32_t last = head[headRows - 1];
    int lastW = hw;
    if (collar) { uint32_t cc = color(last); span(y, collarW, cc); last = cc; lastW = collarW; y++; }
    if (bodyRows) {
      uint32_t bc = color(last);
      for (int row = 0; row < bodyRows; row++) span(y + row, bodyW, bc);
      last = bc; lastW = bodyW; y += bodyRows;
    }

    ly0 = y; legN = 12 - y; r.ly0 = y;
    int baseX = (12 - lastW) / 2;
    lw = R.pick(LW);
    if (baseX > 5 - lw) lw = 1;
    int legX = baseX + R.n(5 - lw - baseX + 1);
    int style = R.pick(LEG_STYLES);
    lcMode = R.pick(LEG_COLORS);
    la = color(last); lb = color(la); lc = color(lb, la);
    bootRows = legN >= 5 ? 2 : 1;
    int quadRoll = R.n(3);
    if (USE_QUAD && quadRoll == 0 && lastW >= 10) {
      leg(baseX, 1, L_STRAIGHT);
      int span_ = 5 - lw - (baseX + 2) + 1;
      int ix = baseX + 2 + R.n(span_ > 1 ? span_ : 1);
      leg(ix, lw, style == L_BENT ? L_STRAIGHT : style);
    } else leg(legX, lw, style);
  }
};

void robot_generate(Robot &r, const char *name) {
  memset(&r, 0, sizeof r);
  Gen(r, fnv1a(name)).run();
  r.phase = fnv1a(name, '#') % 1000;
}

void robot_frame(const Robot &r, RobotState st, uint32_t t_ms, RobotFrame &out) {
  uint32_t tt = t_ms + r.phase;
  uint32_t frame = tt / 250;
  memcpy(out.g, r.g, sizeof out.g);

  if (st == R_WORK) {  // walk: one side's legs fold up by a row, alternating
    int x0 = frame % 2 ? 0 : 6;
    for (int x = x0; x < x0 + 6; x++) {
      for (int row = r.ly0 + 1; row < 11; row++) out.g[row][x] = out.g[row + 1][x];
      out.g[11][x] = 0;
    }
  }

  out.hop = 0;
  if (st == R_NEED) out.hop = (int)lroundf(10.f * sinf((float)M_PI * (tt % 700) / 700.f));
  if (st == R_DONE && tt % 3200 < 420) out.hop = (int)lroundf(6.f * sinf((float)M_PI * (tt % 3200) / 420.f));

  bool closed = st == R_IDLE || (st == R_WORK && frame % 17 == 0) || (st == R_DONE && frame % 23 == 0);
  static const int GLANCE[] = {-1, 0, 1, 0};
  int glance = GLANCE[(frame / 8) % 4];
  for (int i = 0; i < r.n_eyes; i++) {
    const RobotEye &e = r.eyes[i];
    int look = st == R_NEED ? 0 : st == R_WORK ? glance : e.look;
    for (int j = 0; j < e.h; j++)
      for (int k = 0; k < 3; k++)
        out.g[e.y + j][e.x0 + k] = closed ? (j < e.h - 1 ? e.lids[j] : BLACK) : (k == 1 + look ? BLACK : WHITE);
  }
  // the hop moves the sprite smoothly between frames, so fold it into the frame id
  out.frame = frame * 32 + (uint32_t)(out.hop & 31);
}
