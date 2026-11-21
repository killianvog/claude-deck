// Agents deck UI — LVGL 8.4, 480x480. Pure rendering: protocol.cpp feeds it.
// All functions must be called from loop() (same task as lv_timer_handler).
// Layout: 3 columns x 2 rows of tall cards, each with the agent's procedural robot (robot.cpp).
// Tapping a card opens that agent's page (prompt, timer, tokens, open on Mac, interrupt).
// While the agent waits on a permission prompt or a question, the page shows answer buttons;
// once it's done, up to three suggested replies (two taps to send, like interrupt).
// After 3 min untouched the backlight goes off; a touch or an agent that needs you wakes it.
#include <Arduino.h>
#include <string.h>
#include <ArduinoJson.h>
#include <lvgl.h>
#include "ui.h"
#include "board.h"
#include "protocol.h"
#include "robot.h"

#include "fonts/brand_fonts.h"

#define F_BIG   &brand_body
#define F_SMALL &brand_label
#define F_TITLE &brand_title
#define F_NAME  &brand_name
#define F_BTN   &brand_btn

// ---- palette: one theme per background ----------------------------------------------
// Orange means one thing only: an agent needs you. No green or red anywhere.
// The theme is picked at build time (-DDECK_THEME=n) or by ui_set_theme() before ui_create().
struct Theme {
  const char *name;
  uint32_t bg, card, line, slot, text, dim, faint, press;
  uint32_t need, need_ink, need_txt;  // pill fill, text on it, orange text on the background
  uint32_t work, work_ink, done, done_ink, idle, idle_ink;
};
static const Theme THEMES[] = {
  {"paper",    0xEFF4EA, 0xF7FAF3, 0x011528, 0xC6CFC3, 0x011528, 0x4E5A63, 0x9AA39F, 0x011528,
               0xFF5A1F, 0x011528, 0xD9430D, 0x1F3DFF, 0xEFF4EA, 0x011528, 0xEFF4EA, 0xDCE3D8, 0x4E5A63},
  {"night",    0x011528, 0x06213D, 0x3A5A80, 0x163352, 0xEFF4EA, 0x8C9AAB, 0x4A6585, 0xEFF4EA,
               0xFF5A1F, 0x011528, 0xFF7A45, 0x1F3DFF, 0xEFF4EA, 0xEFF4EA, 0x011528, 0x1E3A5C, 0x8C9AAB},
  {"blue",     0x1F3DFF, 0x1A35E6, 0x9DACFF, 0x4A63FF, 0xEFF4EA, 0xC5CDFF, 0x7F92FF, 0x011528,
               0xFF5A1F, 0x011528, 0xFFB08F, 0xEFF4EA, 0x1F3DFF, 0x011528, 0xEFF4EA, 0x3B56FF, 0xC5CDFF},
  {"graphite", 0x0E0F11, 0x1A1C20, 0x3A3E46, 0x1C1E22, 0xEDEDED, 0x8A8F98, 0x5A5F68, 0xEDEDED,
               0xFF5A1F, 0x011528, 0xFF7A45, 0x1F3DFF, 0xEFF4EA, 0xEFF4EA, 0x011528, 0x2A2D34, 0x8A8F98},
};
#ifndef DECK_THEME
#define DECK_THEME 3  // graphite, picked 2026-11-20
#endif
static const Theme *TH = &THEMES[DECK_THEME];
void ui_set_theme(const char *name) {
  for (const Theme &t : THEMES) if (!strcmp(t.name, name)) TH = &t;
}
#define C_BG       lv_color_hex(TH->bg)
#define C_CARD     lv_color_hex(TH->card)
#define C_LINE     lv_color_hex(TH->line)      // frames
#define C_SLOT     lv_color_hex(TH->slot)      // empty slots, disabled frames
#define C_TEXT     lv_color_hex(TH->text)
#define C_DIM      lv_color_hex(TH->dim)
#define C_FAINT    lv_color_hex(TH->faint)     // disabled text
#define C_PRESS    lv_color_hex(TH->press)     // tint over a pressed card or button
#define C_NEED     lv_color_hex(TH->need)      // signal orange
#define C_NEED_TXT lv_color_hex(TH->need_txt)
#define C_WORK     lv_color_hex(TH->work)      // electric blue (paper on the blue theme)
#define C_WORK_INK lv_color_hex(TH->work_ink)
#define C_DONE     lv_color_hex(TH->done)
#define C_IDLE     lv_color_hex(TH->idle)
#define PRESS_OPA  38

// ---- geometry (same numbers as the playground mock) -------------------------------
static const int MAX_CARDS = 6;
static const int M = 6, GAP = 6, CW = 152, CH = 231;
static const int PX = 8, SPR = ROBOT_N * PX;  // robot cell size and sprite size in px
static const int UI_PX = 4;                    // pixel size of frames and pills: half a robot cell
static const int PILL_H = 20, LED = 8;
static const int SPR_X = (CW - SPR) / 2, SPR_Y = 22;
static const uint32_t ANIM_MS = 33;
static const int PG_M = 16, PG_W = DECK_W - 2 * PG_M;  // agent page margin and text width
static const int BTN_Y = 396, BTN_H = 68;
static const uint32_t PAGE_IDLE_MS = 60000;  // back to the grid after a minute untouched
static const uint32_t ARM_MS = 3000;         // interrupt: second tap must come within this
static const uint32_t ASK_SETTLE_MS = 600;   // answer buttons ignore taps this long after appearing
static const int ASK_Y = 192, ASK_H = BTN_Y - 8 - ASK_Y, MAX_ANS = 4;  // answer panel, over the page middle
static const uint32_t DIM_MS = 150000, SLEEP_MS = 180000;  // untouched time before dim / off
// CH32 PWM is inverted: 0 = full, 255 = dark. Dim level picked by eye on the board (2026-10-29).
static const uint8_t BL_ON = 0, BL_DIM = 215, BL_OFF = 255;

// A robot on screen: chroma-keyed canvas, a shadow that shrinks while it hops, and the idle "z".
struct Sprite {
  lv_obj_t *canvas, *shadow, *zz;
  lv_color_t *buf;
  int x, y;
  Robot robot;
  RobotState st;
  uint32_t last_frame;
  char name[64];
};

struct Card {
  lv_obj_t *slot, *card, *repo, *branch, *pill, *pill_lbl, *detail;
  lv_obj_t *slot_clock, *slot_time, *slot_mark;  // what an empty slot shows
  Sprite spr;
  RobotState st;
  bool blink_on;  // "needs you": frame and LED blink together, in hard steps
  char id[12];
};
static Card cards[MAX_CARDS];

// One agent's page, over the grid. Filled from its card, then from "det" (deckd sends it for the
// agent we asked to "watch").
enum BtnKind { B_BACK, B_OPEN, B_STOP };
struct Page {
  lv_obj_t *root, *clock, *pill, *pill_lbl, *title, *branch, *act, *el_k, *el_v, *prompt;
  lv_obj_t *td, *tw, *ad, *aw, *btn[3], *stop_lbl;
  Sprite spr;
  RobotState st;
  bool open, blink_on, stopping, ro;  // ro: the Mac can't type into terminals (no Orca)
  char id[12];
  int32_t el;       // seconds into the turn when el_at was stamped
  uint32_t el_at, armed_until;
  int32_t shown_s;  // last value drawn, so the label only changes once a second
  // answer panel: covers DOING NOW .. the stats while deckd sends an "ask" in det
  lv_obj_t *ask, *ask_h, *ask_b, *ask_hint, *ans[MAX_ANS], *ans_lbl[MAX_ANS];
  int32_t ask_q;     // prompt number on screen, 0 = none
  bool ask_perm, ask_reply, ask_sent;
  uint32_t ask_at, reply_until;
  int reply_arm;     // reply waiting for its second tap, -1 = none
  char said[160];    // the panel's text, put back when an armed reply times out
};
static Page page;
static Sprite empty_spr;
static lv_obj_t *empty_view, *offline_view;
enum Power { P_ON, P_DIM, P_OFF };
static Power power = P_ON;
static lv_obj_t *shield;  // over everything while asleep: the waking touch must not press a card
static lv_obj_t *toast, *toast_lbl;
static lv_timer_t *toast_timer;
static const uint32_t TOAST_MS = 1500;
static char needs[MAX_CARDS][12];  // agents that needed you in the last state
static bool linked = true;  // forces first ui_set_linked(false) to apply

// ---- helpers ----------------------------------------------------------------
static RobotState state_for(const char *st) {
  if (!strcmp(st, "need")) return R_NEED;
  if (!strcmp(st, "work")) return R_WORK;
  if (!strcmp(st, "done")) return R_DONE;
  return R_IDLE;
}
// pill fill, and the text/LED colour that sits on it
static lv_color_t color_for(RobotState st) {
  switch (st) { case R_NEED: return C_NEED; case R_WORK: return C_WORK; case R_DONE: return C_DONE; default: return C_IDLE; }
}
static lv_color_t ink_for(RobotState st) {
  switch (st) {
    case R_NEED: return lv_color_hex(TH->need_ink);
    case R_WORK: return lv_color_hex(TH->work_ink);
    case R_DONE: return lv_color_hex(TH->done_ink);
    default:     return lv_color_hex(TH->idle_ink);
  }
}
static const char *label_for(RobotState st) {
  switch (st) { case R_NEED: return "NEEDS YOU"; case R_WORK: return "WORKING"; case R_DONE: return "DONE"; default: return "IDLE"; }
}

// "repo/branch" -> repo, branch ("" when there is no slash)
static void split_name(const char *name, char *repo, size_t n, const char **branch) {
  strlcpy(repo, name, n);
  char *slash = strchr(repo, '/');
  if (slash) *slash = 0;
  *branch = slash ? name + (slash - repo) + 1 : "";
}

// ---- pixel-art frames: hard-edged rects on a UI_PX grid, stepped corners, no radius -----
static void px_rect(lv_draw_ctx_t *ctx, int x, int y, int w, int h, lv_color_t c, lv_opa_t opa = LV_OPA_COVER) {
  if (w <= 0 || h <= 0) return;
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = c;
  d.bg_opa = opa;
  lv_area_t a = {(lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + w - 1), (lv_coord_t)(y + h - 1)};
  lv_draw_rect(ctx, &d, &a);
}
// filled shape with `steps` (1 or 2) stair-steps per corner; the parts never overlap,
// so a translucent fill stays even
static void px_fill(lv_draw_ctx_t *ctx, const lv_area_t &a, int steps, lv_color_t c, lv_opa_t opa = LV_OPA_COVER) {
  const int s = UI_PX, x = a.x1, y = a.y1, w = lv_area_get_width(&a), h = lv_area_get_height(&a);
  px_rect(ctx, x + steps * s, y, w - 2 * steps * s, h, c, opa);
  for (int i = 0; i < steps; i++) {
    int inset = (steps - i) * s;  // outermost column first
    px_rect(ctx, x + i * s, y + inset, s, h - 2 * inset, c, opa);
    px_rect(ctx, x + w - (i + 1) * s, y + inset, s, h - 2 * inset, c, opa);
  }
}
// outline of the 2-step shape, `t` px thick, drawn inside the area. Opaque only: the
// corner pieces overlap the edges.
static void px_ring(lv_draw_ctx_t *ctx, const lv_area_t &a, lv_color_t c, int t = 2) {
  const int s = UI_PX, x = a.x1, y = a.y1, w = lv_area_get_width(&a), h = lv_area_get_height(&a);
  px_rect(ctx, x + 2 * s, y, w - 4 * s, t, c);          // edges
  px_rect(ctx, x + 2 * s, y + h - t, w - 4 * s, t, c);
  px_rect(ctx, x, y + 2 * s, t, h - 4 * s, c);
  px_rect(ctx, x + w - t, y + 2 * s, t, h - 4 * s, c);
  // each corner is a stair: (2s,0) -> (2s,s) -> (s,s) -> (s,2s) -> (0,2s), mirrored
  for (int fx = 0; fx < 2; fx++)
    for (int fy = 0; fy < 2; fy++) {
      auto r = [&](int lx, int ly, int lw, int lh) {
        px_rect(ctx, fx ? x + w - lx - lw : x + lx, fy ? y + h - ly - lh : y + ly, lw, lh, c);
      };
      r(2 * s, 0, t, s + t);
      r(s, s, s + t, t);
      r(s, s, t, s + t);
      r(0, 2 * s, s + t, t);
    }
}

static void card_draw(lv_event_t *e) {
  lv_obj_t *obj = lv_event_get_target(e);
  Card *c = (Card *)lv_event_get_user_data(e);
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  lv_area_t a;
  lv_obj_get_coords(obj, &a);
  px_fill(ctx, a, 2, C_CARD);
  if (lv_obj_has_state(obj, LV_STATE_PRESSED)) px_fill(ctx, a, 2, C_PRESS, PRESS_OPA);
  if (c->st == R_NEED) px_ring(ctx, a, C_NEED, c->blink_on ? UI_PX : 2);  // the frame pulses, stays orange
  else                 px_ring(ctx, a, C_LINE);
}
static void slot_draw(lv_event_t *e) {
  lv_area_t a;
  lv_obj_get_coords(lv_event_get_target(e), &a);
  px_ring(lv_event_get_draw_ctx(e), a, C_SLOT);
}
static void draw_pill(lv_event_t *e, RobotState st, bool blink_on) {
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  lv_area_t a;
  lv_obj_get_coords(lv_event_get_target(e), &a);
  px_fill(ctx, a, 1, color_for(st));
  bool lit = st != R_NEED || blink_on;
  px_rect(ctx, a.x1 + 2 * UI_PX, a.y1 + (PILL_H - LED) / 2, LED, LED, ink_for(st), lit ? LV_OPA_COVER : LV_OPA_20);
}
static void pill_draw(lv_event_t *e) {
  Card *c = (Card *)lv_event_get_user_data(e);
  draw_pill(e, c->st, c->blink_on);
}
static void page_pill_draw(lv_event_t *e) { draw_pill(e, page.st, page.blink_on); }

static bool can_stop() { return !page.ro && (page.st == R_WORK || page.st == R_NEED); }
static bool armed() { return page.armed_until && (int32_t)(lv_tick_get() - page.armed_until) < 0; }
static bool reply_armed(int i) { return page.reply_arm == i && (int32_t)(lv_tick_get() - page.reply_until) < 0; }

static void btn_draw(lv_event_t *e) {
  lv_obj_t *obj = lv_event_get_target(e);
  BtnKind k = (BtnKind)(intptr_t)lv_event_get_user_data(e);
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  lv_area_t a;
  lv_obj_get_coords(obj, &a);
  bool pressed = lv_obj_has_state(obj, LV_STATE_PRESSED);
  if (k == B_STOP && can_stop() && armed()) {  // waiting for the second tap: solid, in the text colour
    px_fill(ctx, a, 2, C_TEXT);
    return;
  }
  px_fill(ctx, a, 2, C_CARD);
  if (pressed) px_fill(ctx, a, 2, C_PRESS, PRESS_OPA);
  px_ring(ctx, a, k == B_STOP && !can_stop() ? C_SLOT : C_LINE);
}

// ALLOW is the one filled (blue) button, DENY and a question's options are outlined.
// A reply waiting for its second tap turns blue too. Label colours follow in label_on_fill().
static bool ans_filled(int i) { return (page.ask_perm && i == 0) || (page.ask_reply && reply_armed(i)); }
static void ans_draw(lv_event_t *e) {
  lv_obj_t *obj = lv_event_get_target(e);
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  lv_area_t a;
  lv_obj_get_coords(obj, &a);
  bool pressed = lv_obj_has_state(obj, LV_STATE_PRESSED);
  if (ans_filled(i)) {
    px_fill(ctx, a, 2, C_WORK);
    if (pressed) px_fill(ctx, a, 2, C_PRESS, PRESS_OPA);
    return;
  }
  px_fill(ctx, a, 2, C_CARD);
  if (pressed) px_fill(ctx, a, 2, C_PRESS, PRESS_OPA);
  px_ring(ctx, a, C_LINE);
}
static void label_on_fill(lv_obj_t *l, bool filled) { lv_obj_set_style_text_color(l, filled ? C_WORK_INK : C_TEXT, 0); }

static void toast_draw(lv_event_t *e) {
  lv_area_t a;
  lv_obj_get_coords(lv_event_get_target(e), &a);
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  px_fill(ctx, a, 2, C_CARD);
  px_ring(ctx, a, C_LINE);
}

static lv_obj_t *box(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  // lv_obj is clickable by default: a shadow or pill would swallow taps meant for its card
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  return o;
}
static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *f, lv_color_t c) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, c, 0);
  return l;
}

// ---- sprites ----------------------------------------------------------------
static void sprite_create(Sprite &s, lv_obj_t *parent, int x, int y) {
  s.x = x; s.y = y; s.name[0] = 0; s.last_frame = UINT32_MAX;
  s.shadow = box(parent);
  // light themes: a soft navy shadow; dark ones: black, stronger, so it shows on the dark card
  bool dark = lv_color_brightness(C_BG) < 128;
  lv_obj_set_style_bg_color(s.shadow, dark ? lv_color_black() : C_LINE, 0);
  lv_obj_set_style_bg_opa(s.shadow, dark ? 160 : 46, 0);
  // 18 KB per sprite: too big for internal RAM, so it goes in PSRAM
  s.buf = (lv_color_t *)board_alloc_big(LV_CANVAS_BUF_SIZE_TRUE_COLOR_CHROMA_KEYED(SPR, SPR));
  s.canvas = lv_canvas_create(parent);
  lv_canvas_set_buffer(s.canvas, s.buf, SPR, SPR, LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED);
  lv_obj_set_pos(s.canvas, x, y);
  lv_obj_clear_flag(s.canvas, LV_OBJ_FLAG_CLICKABLE);
  s.zz = label(parent, F_SMALL, C_DIM);
  lv_label_set_text(s.zz, "z");
}

static void sprite_set(Sprite &s, const char *name, RobotState st) {
  if (strcmp(s.name, name)) {
    strlcpy(s.name, name, sizeof(s.name));
    robot_generate(s.robot, s.name);
  }
  s.st = st;
  s.last_frame = UINT32_MAX;  // redraw on the next tick
}

static void sprite_tick(Sprite &s, uint32_t now) {
  static RobotFrame f;
  robot_frame(s.robot, s.st, now, f);
  if (f.frame == s.last_frame) return;
  s.last_frame = f.frame;

  for (int r = 0; r < ROBOT_N; r++)
    for (int c = 0; c < ROBOT_N; c++) {
      lv_color_t col = f.g[r][c] ? lv_color_hex(f.g[r][c]) : LV_COLOR_CHROMA_KEY;
      for (int py = 0; py < PX; py++) {
        lv_color_t *row = s.buf + (r * PX + py) * SPR + c * PX;
        for (int px = 0; px < PX; px++) row[px] = col;
      }
    }
  lv_obj_invalidate(s.canvas);
  lv_obj_set_y(s.canvas, s.y - f.hop);

  int sw = PX * 8 * (24 - f.hop) / 24;
  lv_obj_set_size(s.shadow, sw, PX / 2);
  lv_obj_set_pos(s.shadow, s.x + (SPR - sw) / 2, s.y + SPR + PX / 2);

  if (s.st == R_IDLE) {
    bool up = ((now + s.robot.phase) / 900) % 2;
    lv_obj_set_pos(s.zz, s.x + PX * 11, s.y + (up ? -2 : 3));
    lv_obj_clear_flag(s.zz, LV_OBJ_FLAG_HIDDEN);
  } else lv_obj_add_flag(s.zz, LV_OBJ_FLAG_HIDDEN);
}

static void page_close();

static void reply_disarm() {
  if (page.reply_arm < 0) return;
  lv_obj_invalidate(page.ans[page.reply_arm]);
  label_on_fill(page.ans_lbl[page.reply_arm], false);
  page.reply_arm = -1;
  lv_label_set_text(page.ask_h, "CLAUDE SAID");
  lv_obj_set_style_text_color(page.ask_h, C_DIM, 0);
  lv_label_set_text(page.ask_b, page.said);
}
static void fmt_secs(char *out, size_t n, int32_t s) {
  if (s < 60)        snprintf(out, n, "%lds", (long)s);
  else if (s < 3600) snprintf(out, n, "%ldm %02lds", (long)(s / 60), (long)(s % 60));
  else               snprintf(out, n, "%ldh %02ldm", (long)(s / 3600), (long)(s / 60 % 60));
}
static void page_tick(uint32_t now, bool blink) {
  sprite_tick(page.spr, now);
  if (page.st == R_NEED && page.blink_on != blink) { page.blink_on = blink; lv_obj_invalidate(page.pill); }
  int32_t s = page.el + (page.st == R_WORK ? (int32_t)((now - page.el_at) / 1000) : 0);
  if (page.el >= 0 && s != page.shown_s) {
    page.shown_s = s;
    char buf[16];
    if (page.st == R_IDLE) strlcpy(buf, "-", sizeof(buf));
    else fmt_secs(buf, sizeof(buf), s);
    lv_label_set_text(page.el_v, buf);
  }
  if (page.reply_arm >= 0 && !reply_armed(page.reply_arm)) reply_disarm();
  if (page.armed_until && !armed()) {  // second tap never came
    page.armed_until = 0;
    lv_label_set_text(page.stop_lbl, "INTERRUPT");
    lv_obj_set_style_text_color(page.stop_lbl, C_TEXT, 0);
    lv_obj_invalidate(page.btn[B_STOP]);
  }
  if (lv_disp_get_inactive_time(nullptr) > PAGE_IDLE_MS) page_close();
}

// ---- sleep ------------------------------------------------------------------
static void set_power(Power p) {
  if (p == power) return;
  power = p;
  board_set_backlight(p == P_ON ? BL_ON : p == P_DIM ? BL_DIM : BL_OFF);
  if (p == P_OFF) {
    lv_obj_clear_flag(shield, LV_OBJ_FLAG_HIDDEN);
    Serial.println("[ui] screen asleep");
  }
}
static void wake() {
  lv_disp_trig_activity(nullptr);
  set_power(P_ON);
}
// The shield takes the whole touch that woke the screen, and goes away when the finger lifts.
static void shield_event(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_PRESSED) wake();
  else lv_obj_add_flag(shield, LV_OBJ_FLAG_HIDDEN);
}

static void anim_cb(lv_timer_t *) {
  uint32_t idle = lv_disp_get_inactive_time(nullptr);
  set_power(idle >= SLEEP_MS ? P_OFF : idle >= DIM_MS ? P_DIM : P_ON);
  if (power == P_OFF) return;  // nothing to see: don't spend CPU animating
  uint32_t now = lv_tick_get();
  bool blink = (now / 400) % 2 == 0;
  if (page.open) return page_tick(now, blink);  // the page covers the grid: don't animate under it
  for (Card &c : cards) {
    if (lv_obj_has_flag(c.card, LV_OBJ_FLAG_HIDDEN)) continue;
    sprite_tick(c.spr, now);
    if (c.st == R_NEED && c.blink_on != blink) { c.blink_on = blink; lv_obj_invalidate(c.card); }
  }
  if (!lv_obj_has_flag(empty_view, LV_OBJ_FLAG_HIDDEN)) sprite_tick(empty_spr, now);
}

// ---- agent page -------------------------------------------------------------
static Card *card_by_id(const char *id) {
  for (Card &c : cards)
    if (c.id[0] && !strcmp(c.id, id)) return &c;
  return nullptr;
}

static void page_set_status(RobotState st) {
  RobotState was = page.st;
  page.st = st;
  lv_obj_set_style_text_color(page.pill_lbl, ink_for(st), 0);
  lv_label_set_text(page.pill_lbl, label_for(st));
  lv_obj_invalidate(page.pill);
  lv_label_set_text(page.el_k, st == R_WORK ? "THINKING FOR" : "THOUGHT FOR");
  if (was != st || !can_stop()) {
    page.stopping = false;
    page.armed_until = 0;
  }
  lv_label_set_text(page.stop_lbl, page.stopping ? "STOPPING..." : armed() ? "TAP AGAIN" : "INTERRUPT");
  lv_obj_set_style_text_color(page.stop_lbl, !can_stop() ? C_FAINT : armed() ? C_BG : C_TEXT, 0);
  if (can_stop()) lv_obj_add_flag(page.btn[B_STOP], LV_OBJ_FLAG_CLICKABLE);
  else            lv_obj_clear_flag(page.btn[B_STOP], LV_OBJ_FLAG_CLICKABLE);
  lv_obj_invalidate(page.btn[B_STOP]);
  page.shown_s = -1;
}

// Title and status come from the card; "det" (the rest) arrives with the next state.
static void page_fill_from_card(Card &c) {
  // not lv_label_get_text(c.repo): LONG_DOT writes its "..." into the card label's own text
  char repo[64];
  const char *branch;
  split_name(c.spr.name, repo, sizeof(repo), &branch);
  lv_label_set_text(page.title, repo);
  lv_label_set_text(page.branch, branch);
  sprite_set(page.spr, c.spr.name, c.st);
  page_set_status(c.st);
}

void ui_open_agent(const char *id) {
  Card *c = card_by_id(id);
  if (!c) return;
  bool same = page.open && !strcmp(page.id, id);
  strlcpy(page.id, id, sizeof(page.id));
  page_fill_from_card(*c);
  if (!same) {
    const char *dots = "...";
    for (lv_obj_t *l : {page.act, page.prompt, page.el_v, page.td, page.tw, page.ad, page.aw}) lv_label_set_text(l, dots);
    page.el = -1;
    page.stopping = false;
    page.armed_until = 0;
    page.ask_q = 0;
    page.reply_arm = -1;
    lv_obj_add_flag(page.ask, LV_OBJ_FLAG_HIDDEN);
  }
  page.open = true;
  lv_disp_trig_activity(nullptr);
  lv_obj_clear_flag(page.root, LV_OBJ_FLAG_HIDDEN);
  proto_send_cmd("watch", page.id);
}

static void page_close() {
  if (!page.open) return;
  page.open = false;
  lv_obj_add_flag(page.root, LV_OBJ_FLAG_HIDDEN);
  for (Card &c : cards) c.spr.last_frame = UINT32_MAX;  // they froze while covered
  proto_send_cmd("watch", "");
}

// Prompts: rows of two buttons at the bottom, the question gets the room above them.
// Replies: what Claude said on two lines, then one full-width row per reply.
static void page_apply_ask(JsonObject a) {
  int32_t q = a ? (a["q"] | 0) : 0;
  if (q == page.ask_q) return;  // same prompt: keep what's drawn (and a "SENDING..." after a tap)
  page.ask_q = q;
  page.reply_arm = -1;
  if (!q) return lv_obj_add_flag(page.ask, LV_OBJ_FLAG_HIDDEN);
  page.ask_perm = !strcmp(a["k"] | "", "perm");
  page.ask_reply = !strcmp(a["k"] | "", "reply");
  page.ask_sent = false;
  page.ask_at = lv_tick_get();
  lv_label_set_text(page.ask_h, a["h"] | "");
  lv_obj_set_style_text_color(page.ask_h, !page.ask_reply || a["warn"] ? C_NEED_TXT : C_DIM, 0);
  strlcpy(page.said, a["b"] | "", sizeof(page.said));
  lv_label_set_text(page.ask_b, page.said);
  JsonArray o = a["o"];
  int n = o ? LV_MIN((int)o.size(), MAX_ANS) : 0;
  const int lh = lv_font_get_line_height(F_BIG);
  int bw, bh, top, cols;
  if (page.ask_reply) {
    n = LV_MIN(n, 3);
    cols = 1, bw = PG_W, top = 20 + 2 * lh + 8;
    bh = n ? (ASK_H - 4 - top - (n - 1) * 8) / n : 0;
  } else {
    int rows = (n + 1) / 2;
    cols = 2, bw = (PG_W - 8) / 2, bh = rows > 1 ? 56 : BTN_H;
    top = ASK_H - 4 - rows * bh - (rows - 1) * 8;
  }
  for (int i = 0; i < MAX_ANS; i++) {
    if (i >= n) { lv_obj_add_flag(page.ans[i], LV_OBJ_FLAG_HIDDEN); continue; }
    lv_obj_set_size(page.ans[i], bw, bh);
    lv_obj_set_pos(page.ans[i], PG_M + (i % cols) * (bw + 8), top + (i / cols) * (bh + 8));
    lv_obj_set_size(page.ans_lbl[i], bw - 24, lv_font_get_line_height(F_BTN));
    lv_label_set_text(page.ans_lbl[i], o[i] | "");
    label_on_fill(page.ans_lbl[i], ans_filled(i));
    lv_obj_center(page.ans_lbl[i]);
    lv_obj_clear_flag(page.ans[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(page.ans[i]);
  }
  // the question gets every full line above the buttons (all of them when there are none)
  int room = page.ask_reply ? 2 * lh : (n ? top - 8 : ASK_H - 40) - 20;
  lv_obj_set_height(page.ask_b, LV_MAX(1, room / lh) * lh);
  if (n) lv_obj_add_flag(page.ask_hint, LV_OBJ_FLAG_HIDDEN);
  else {
    lv_label_set_text(page.ask_hint, a["hint"] | "ANSWER ON THE MAC");
    lv_obj_set_y(page.ask_hint, page.ask_reply ? 20 : ASK_H - 36);  // replies: right under the header
    lv_obj_clear_flag(page.ask_hint, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_clear_flag(page.ask, LV_OBJ_FLAG_HIDDEN);
}

static void page_apply_det(JsonObject d) {
  lv_label_set_text(page.act, d["a"] | "");
  const char *p = d["p"] | "";
  lv_label_set_text(page.prompt, *p ? p : "-");
  if (page.ro != (bool)(d["ro"] | 0)) {
    page.ro = d["ro"] | 0;
    page_set_status(page.st);  // redraws interrupt as enabled or greyed out
  }
  page.el = d["el"] | 0;
  page.el_at = lv_tick_get();
  page.shown_s = -1;
  char buf[24];
  lv_label_set_text(page.td, d["td"] | "0");
  lv_label_set_text(page.tw, d["tw"] | "0");
  snprintf(buf, sizeof(buf), "all %s", (const char *)(d["ad"] | "0"));
  lv_label_set_text(page.ad, buf);
  snprintf(buf, sizeof(buf), "all %s", (const char *)(d["aw"] | "0"));
  lv_label_set_text(page.aw, buf);
  page_apply_ask(d["ask"]);
}

// ---- touch ------------------------------------------------------------------
static void card_clicked(lv_event_t *e) {
  Card *c = (Card *)lv_event_get_user_data(e);
  if (c->id[0]) ui_open_agent(c->id);
}
static void btn_clicked(lv_event_t *e) {
  switch ((BtnKind)(intptr_t)lv_event_get_user_data(e)) {
    case B_BACK: page_close(); break;
    case B_OPEN: proto_send_cmd("focus", page.id); break;
    case B_STOP:
      if (!can_stop() || page.stopping) break;
      if (armed()) {
        page.armed_until = 0;
        page.stopping = true;
        proto_send_cmd("interrupt", page.id);
        lv_label_set_text(page.stop_lbl, "STOPPING...");
      } else {
        page.armed_until = lv_tick_get() + ARM_MS;
        lv_label_set_text(page.stop_lbl, "TAP AGAIN");
        lv_obj_set_style_text_color(page.stop_lbl, C_BG, 0);
      }
      lv_obj_invalidate(page.btn[B_STOP]);
      break;
  }
}
static void ans_clicked(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  // a prompt can pop up just as a finger comes down on that spot for something else
  if (page.ask_sent || lv_tick_get() - page.ask_at < ASK_SETTLE_MS) return;
  if (page.ask_reply && !reply_armed(i)) {  // first tap: show the whole reply, wait for the second
    reply_disarm();
    page.reply_arm = i;
    page.reply_until = lv_tick_get() + ARM_MS;
    char buf[48];
    snprintf(buf, sizeof(buf), "\"%s\"", lv_label_get_text(page.ans_lbl[i]));
    lv_label_set_text(page.ask_h, "TAP AGAIN TO SEND");
    lv_obj_set_style_text_color(page.ask_h, C_WORK, 0);
    lv_label_set_text(page.ask_b, buf);
    label_on_fill(page.ans_lbl[i], true);
    lv_obj_invalidate(page.ans[i]);
    return;
  }
  page.reply_arm = -1;
  page.ask_sent = true;
  proto_send_answer(page.id, page.ask_q, i);
  for (lv_obj_t *b : page.ans) lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
  if (page.ask_reply) {  // keep the quoted reply in view, the header says what's happening
    lv_label_set_text(page.ask_h, "SENDING...");
    return;
  }
  lv_label_set_text(page.ask_hint, "SENDING...");
  lv_obj_clear_flag(page.ask_hint, LV_OBJ_FLAG_HIDDEN);
}

// The pressed look lives in card_draw, not in a style, so LVGL doesn't know it changed:
// without this only the robot's (animated) area would repaint and show a pressed patch.
static void card_press_changed(lv_event_t *e) { lv_obj_invalidate(lv_event_get_target(e)); }

// ---- build ------------------------------------------------------------------
static lv_obj_t *text_at(lv_obj_t *parent, const lv_font_t *f, lv_color_t c, int x, int y, int w, int lines = 1) {
  lv_obj_t *l = label(parent, f, c);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_size(l, w, lines * lv_font_get_line_height(f));
  lv_obj_set_pos(l, x, y);
  return l;
}

static void page_create(lv_obj_t *scr) {
  Page &p = page;
  p.root = box(scr);
  lv_obj_set_size(p.root, DECK_W, DECK_H);
  lv_obj_set_style_bg_color(p.root, C_BG, 0);
  lv_obj_set_style_bg_opa(p.root, LV_OPA_COVER, 0);
  lv_obj_add_flag(p.root, LV_OBJ_FLAG_CLICKABLE);  // eat taps so the hidden cards don't get them

  sprite_create(p.spr, p.root, PG_M, PG_M);

  p.clock = label(p.root, F_BIG, C_TEXT);
  lv_label_set_text(p.clock, "");
  lv_obj_align(p.clock, LV_ALIGN_TOP_RIGHT, -PG_M, PG_M);
  p.pill = box(p.root);
  lv_obj_set_size(p.pill, LV_SIZE_CONTENT, PILL_H);
  lv_obj_align(p.pill, LV_ALIGN_TOP_RIGHT, -PG_M, PG_M + 28);
  lv_obj_set_style_pad_left(p.pill, 2 * UI_PX + LED + 6, 0);
  lv_obj_set_style_pad_right(p.pill, 2 * UI_PX, 0);
  lv_obj_add_event_cb(p.pill, page_pill_draw, LV_EVENT_DRAW_MAIN, nullptr);
  p.pill_lbl = label(p.pill, F_SMALL, C_TEXT);
  lv_obj_align(p.pill_lbl, LV_ALIGN_LEFT_MID, 0, 0);

  p.title  = text_at(p.root, F_TITLE, C_TEXT, PG_M, 124, PG_W);
  p.branch = text_at(p.root, F_SMALL, C_DIM, PG_M, 166, PG_W);

  lv_label_set_text(text_at(p.root, F_SMALL, C_DIM, PG_M, 196, PG_W), "DOING NOW");
  p.act = text_at(p.root, F_BIG, C_TEXT, PG_M, 212, PG_W);
  lv_label_set_text(text_at(p.root, F_SMALL, C_DIM, PG_M, 248, PG_W), "LAST PROMPT");
  p.prompt = text_at(p.root, F_BIG, C_TEXT, PG_M, 264, PG_W, 2);

  // stats: turn time | this agent today (all agents under it) | this week
  const int cx[] = {PG_M, 192, 336}, sy = 318;
  p.el_k = text_at(p.root, F_SMALL, C_DIM, cx[0], sy, 168);
  lv_label_set_text(text_at(p.root, F_SMALL, C_DIM, cx[1], sy, 136), "TODAY");
  lv_label_set_text(text_at(p.root, F_SMALL, C_DIM, cx[2], sy, 128), "THIS WEEK");
  p.el_v = text_at(p.root, F_BIG, C_TEXT, cx[0], sy + 16, 168);
  p.td   = text_at(p.root, F_BIG, C_TEXT, cx[1], sy + 16, 136);
  p.tw   = text_at(p.root, F_BIG, C_TEXT, cx[2], sy + 16, 128);
  p.ad   = text_at(p.root, F_SMALL, C_DIM, cx[1], sy + 40, 136);
  p.aw   = text_at(p.root, F_SMALL, C_DIM, cx[2], sy + 40, 128);

  // answer panel, opaque so it hides what it covers; filled by page_apply_ask
  p.ask = box(p.root);
  lv_obj_set_size(p.ask, DECK_W, ASK_H);
  lv_obj_set_pos(p.ask, 0, ASK_Y);
  lv_obj_set_style_bg_color(p.ask, C_BG, 0);
  lv_obj_set_style_bg_opa(p.ask, LV_OPA_COVER, 0);
  p.ask_h = text_at(p.ask, F_SMALL, C_NEED, PG_M, 4, PG_W);
  p.ask_b = text_at(p.ask, F_BIG, C_TEXT, PG_M, 20, PG_W);
  p.ask_hint = text_at(p.ask, F_BIG, C_DIM, PG_M, ASK_H - 36, PG_W);
  for (int i = 0; i < MAX_ANS; i++) {
    lv_obj_t *b = box(p.ask);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, ans_draw, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)i);
    lv_obj_add_event_cb(b, ans_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_add_event_cb(b, card_press_changed, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(b, card_press_changed, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(b, card_press_changed, LV_EVENT_PRESS_LOST, nullptr);
    p.ans_lbl[i] = label(b, F_BTN, C_TEXT);
    lv_label_set_long_mode(p.ans_lbl[i], LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(p.ans_lbl[i], LV_TEXT_ALIGN_CENTER, 0);
    p.ans[i] = b;
  }
  p.ask_q = 0;
  p.reply_arm = -1;
  lv_obj_add_flag(p.ask, LV_OBJ_FLAG_HIDDEN);

  const int bx[] = {PG_M, PG_M + 80, PG_M + 288}, bw[] = {68, 196, 160};
  const char *bl[] = {"<", "OPEN ON MAC", "INTERRUPT"};
  for (int k = 0; k < 3; k++) {
    lv_obj_t *b = box(p.root);
    lv_obj_set_size(b, bw[k], BTN_H);
    lv_obj_set_pos(b, bx[k], BTN_Y);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, btn_draw, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)k);
    lv_obj_add_event_cb(b, btn_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    lv_obj_add_event_cb(b, card_press_changed, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(b, card_press_changed, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(b, card_press_changed, LV_EVENT_PRESS_LOST, nullptr);
    lv_obj_t *l = label(b, F_BTN, C_TEXT);
    lv_label_set_text(l, bl[k]);
    lv_obj_center(l);
    p.btn[k] = b;
    if (k == B_STOP) p.stop_lbl = l;
  }
  p.st = R_IDLE;
  lv_obj_add_flag(p.root, LV_OBJ_FLAG_HIDDEN);
}

// The bracket mark: a 6 x 5 pixel grid, `u` px per pixel, top-left at x,y. `inner` px are
// added between its two halves, so it can frame a word.
static void bracket_create(lv_obj_t *parent, int x, int y, int u, int inner, lv_color_t c) {
  static const uint8_t PIX[][4] = {{1, 0, 1, 1}, {4, 0, 1, 1}, {0, 1, 1, 3}, {5, 1, 1, 3}, {1, 4, 1, 1}, {4, 4, 1, 1}};
  for (auto &p : PIX) {
    lv_obj_t *b = box(parent);
    lv_obj_set_style_bg_color(b, c, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_pos(b, x + p[0] * u + (p[0] > 2 ? inner : 0), y + p[1] * u);
    lv_obj_set_size(b, p[2] * u, p[3] * u);
  }
}

// The name framed by the bracket, centred at `y`. The name's x-height spans the
// bracket's middle three rows, its baseline sits on the bottom row.
static void lockup_create(lv_obj_t *parent, int y) {
  const int u = 8, gap = 12;
  const char *name = "claude deck";
  const lv_font_t *f = F_TITLE;
  lv_point_t sz;
  lv_txt_get_size(&sz, name, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  const int inner = 2 * gap + sz.x - 2 * u;  // the bracket's own 2-pixel middle is part of it
  const int x0 = (DECK_W - (6 * u + inner)) / 2;
  bracket_create(parent, x0, y, u, inner, C_TEXT);
  lv_obj_t *l = label(parent, f, C_TEXT);
  lv_label_set_text(l, name);
  lv_obj_set_pos(l, x0 + 2 * u + gap, y + 4 * u - (f->line_height - f->base_line));
}

void ui_create() {
  lv_obj_t *scr = lv_scr_act();
  lv_obj_clean(scr);
  lv_obj_set_style_bg_color(scr, C_BG, 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  for (int i = 0; i < MAX_CARDS; i++) {
    Card &c = cards[i];
    c.id[0] = 0;
    int x = M + (i % 3) * (CW + GAP), y = M + (i / 3) * (CH + GAP);

    // faint outline where a card would go, so a half-full screen keeps its grid. The first
    // free slot shows the clock, the others an empty bracket: "[ ]" = room for an agent.
    c.slot = box(scr);
    lv_obj_set_size(c.slot, CW, CH);
    lv_obj_set_pos(c.slot, x, y);
    lv_obj_add_event_cb(c.slot, slot_draw, LV_EVENT_DRAW_MAIN, nullptr);
    lv_obj_add_flag(c.slot, LV_OBJ_FLAG_HIDDEN);
    c.slot_clock = box(c.slot);
    lv_obj_set_size(c.slot_clock, CW, CH);
    c.slot_time = label(c.slot_clock, F_TITLE, C_TEXT);
    lv_obj_align(c.slot_time, LV_ALIGN_TOP_MID, 0, 78);
    lv_obj_t *sub = label(c.slot_clock, F_SMALL, C_DIM);
    lv_label_set_text(sub, "CLAUDE DECK");
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 128);
    c.slot_mark = box(c.slot);
    lv_obj_set_size(c.slot_mark, CW, CH);
    bracket_create(c.slot_mark, (CW - 6 * 6) / 2, (CH - 5 * 6) / 2, 6, 0, C_SLOT);

    // frames are drawn by card_draw/pill_draw, the objects themselves stay transparent
    c.card = box(scr);
    lv_obj_set_size(c.card, CW, CH);
    lv_obj_set_pos(c.card, x, y);
    lv_obj_add_event_cb(c.card, card_draw, LV_EVENT_DRAW_MAIN, &c);
    lv_obj_add_flag(c.card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c.card, card_clicked, LV_EVENT_CLICKED, &c);
    lv_obj_add_event_cb(c.card, card_press_changed, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(c.card, card_press_changed, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(c.card, card_press_changed, LV_EVENT_PRESS_LOST, nullptr);

    sprite_create(c.spr, c.card, SPR_X, SPR_Y);

    c.repo = label(c.card, F_NAME, C_TEXT);
    c.branch = label(c.card, F_SMALL, C_DIM);
    c.detail = label(c.card, F_SMALL, C_DIM);
    lv_obj_t *texts[] = {c.repo, c.branch, c.detail};
    const int ys[] = {136, 160, 210};
    for (int k = 0; k < 3; k++) {
      lv_label_set_long_mode(texts[k], LV_LABEL_LONG_DOT);
      // LONG_DOT only truncates with a fixed height; with content height it wraps instead
      lv_obj_set_size(texts[k], CW - 20, lv_font_get_line_height(lv_obj_get_style_text_font(texts[k], 0)));
      lv_obj_set_pos(texts[k], 12, ys[k]);
    }

    c.pill = box(c.card);
    lv_obj_set_size(c.pill, LV_SIZE_CONTENT, PILL_H);
    lv_obj_set_pos(c.pill, 12, 183);
    lv_obj_set_style_pad_left(c.pill, 2 * UI_PX + LED + 6, 0);  // room for the LED
    lv_obj_set_style_pad_right(c.pill, 2 * UI_PX, 0);
    lv_obj_add_event_cb(c.pill, pill_draw, LV_EVENT_DRAW_MAIN, &c);
    c.pill_lbl = label(c.pill, F_SMALL, C_TEXT);
    lv_obj_align(c.pill_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_add_flag(c.card, LV_OBJ_FLAG_HIDDEN);
  }

  empty_view = box(scr);
  lv_obj_set_size(empty_view, DECK_W, DECK_H);
  sprite_create(empty_spr, empty_view, (DECK_W - SPR) / 2, 150);
  sprite_set(empty_spr, "claude-deck", R_IDLE);
  lv_obj_t *el = label(empty_view, F_BIG, C_DIM);
  lv_label_set_text(el, "No agents running");
  lv_obj_align(el, LV_ALIGN_TOP_MID, 0, 270);
  lv_obj_add_flag(empty_view, LV_OBJ_FLAG_HIDDEN);

  page_create(scr);

  offline_view = box(scr);
  lv_obj_set_size(offline_view, DECK_W, DECK_H);
  lv_obj_set_style_bg_color(offline_view, C_BG, 0);
  lv_obj_set_style_bg_opa(offline_view, LV_OPA_COVER, 0);  // also the boot screen
  lockup_create(offline_view, 160);
  lv_obj_t *o1 = label(offline_view, F_BIG, C_TEXT);
  lv_label_set_text(o1, "Waiting for Mac...");
  lv_obj_align(o1, LV_ALIGN_TOP_MID, 0, 250);
  lv_obj_t *o2 = label(offline_view, F_SMALL, C_DIM);
  lv_label_set_text(o2, "run: tools/deck bridge start");
  lv_obj_align(o2, LV_ALIGN_TOP_MID, 0, 278);

  shield = box(scr);
  lv_obj_set_size(shield, DECK_W, DECK_H);
  lv_obj_add_flag(shield, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(shield, shield_event, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(shield, shield_event, LV_EVENT_RELEASED, nullptr);
  lv_obj_add_event_cb(shield, shield_event, LV_EVENT_PRESS_LOST, nullptr);
  lv_obj_add_flag(shield, LV_OBJ_FLAG_HIDDEN);

  toast = box(scr);
  lv_obj_set_size(toast, 240, BTN_H);
  lv_obj_center(toast);
  lv_obj_add_event_cb(toast, toast_draw, LV_EVENT_DRAW_MAIN, nullptr);
  toast_lbl = label(toast, F_BIG, C_TEXT);
  lv_obj_center(toast_lbl);
  lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN);

  lv_timer_create(anim_cb, ANIM_MS, nullptr);
  ui_set_linked(false);
}

static void toast_hide(lv_timer_t *) {
  lv_obj_add_flag(toast, LV_OBJ_FLAG_HIDDEN);
  toast_timer = nullptr;
}

void ui_toast(const char *text) {
  wake();
  lv_obj_add_flag(shield, LV_OBJ_FLAG_HIDDEN);  // no finger to lift: let the next touch through
  lv_label_set_text(toast_lbl, text);
  lv_obj_center(toast_lbl);
  lv_obj_clear_flag(toast, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(toast);
  if (toast_timer) lv_timer_reset(toast_timer);
  else {
    toast_timer = lv_timer_create(toast_hide, TOAST_MS, nullptr);
    lv_timer_set_repeat_count(toast_timer, 1);
  }
}

// ---- state update ---------------------------------------------------------------
// An agent that newly needs you ticks and wakes the screen; one that keeps needing you doesn't.
static void wake_for_new_needs(JsonArray s) {
  char now_needs[MAX_CARDS][12] = {};
  bool fresh = false;
  int k = 0;
  for (JsonObject o : s) {
    if (k >= MAX_CARDS) break;
    if (strcmp(o["st"] | "", "need")) continue;
    const char *id = o["id"] | "";
    strlcpy(now_needs[k++], id, sizeof(now_needs[0]));
    bool seen = false;
    for (auto &old : needs) seen |= !strcmp(old, id);
    fresh |= !seen;
  }
  memcpy(needs, now_needs, sizeof(needs));
  // the first state after boot lists agents that were already waiting: tick only for new ones
  static bool booted = false;
  if (fresh && booted) board_beep(2, 15, 90);  // two short ticks: picked by ear (2026-10-31)
  booted = true;
  if (fresh && power != P_ON) {
    wake();
    lv_obj_add_flag(shield, LV_OBJ_FLAG_HIDDEN);  // no finger to lift: let the next touch through
    Serial.println("[ui] woke: an agent needs you");
  }
}

void ui_apply_state(JsonDocument &doc) {
  JsonArray s = doc["s"].as<JsonArray>();
  wake_for_new_needs(s);
  int n = 0;
  for (JsonObject o : s) {
    if (n >= MAX_CARDS) break;
    Card &c = cards[n++];
    const char *name = o["n"] | "session";
    c.st = state_for(o["st"] | "idle");
    strlcpy(c.id, o["id"] | "", sizeof(c.id));

    char repo[64];
    const char *branch;
    split_name(name, repo, sizeof(repo), &branch);
    lv_label_set_text(c.repo, repo);
    lv_label_set_text(c.branch, branch);
    lv_label_set_text(c.detail, o["d"] | "");

    lv_obj_set_style_text_color(c.pill_lbl, ink_for(c.st), 0);
    lv_label_set_text(c.pill_lbl, label_for(c.st));
    c.blink_on = true;
    lv_obj_invalidate(c.card);
    sprite_set(c.spr, name, c.st);

    lv_obj_clear_flag(c.card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(c.slot, LV_OBJ_FLAG_HIDDEN);
  }
  const char *t = doc["time"];
  for (int i = n; i < MAX_CARDS; i++) {
    Card &c = cards[i];
    c.id[0] = 0;
    lv_obj_add_flag(c.card, LV_OBJ_FLAG_HIDDEN);
    if (!n) { lv_obj_add_flag(c.slot, LV_OBJ_FLAG_HIDDEN); continue; }
    lv_obj_clear_flag(c.slot, LV_OBJ_FLAG_HIDDEN);
    bool clock = i == n;
    if (clock && t) { lv_label_set_text(c.slot_time, t); lv_obj_align(c.slot_time, LV_ALIGN_TOP_MID, 0, 78); }
    if (clock) { lv_obj_clear_flag(c.slot_clock, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(c.slot_mark, LV_OBJ_FLAG_HIDDEN); }
    else       { lv_obj_add_flag(c.slot_clock, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(c.slot_mark, LV_OBJ_FLAG_HIDDEN); }
  }
  if (n == 0) { lv_obj_clear_flag(empty_view, LV_OBJ_FLAG_HIDDEN); empty_spr.last_frame = UINT32_MAX; }
  else        lv_obj_add_flag(empty_view, LV_OBJ_FLAG_HIDDEN);

  if (const char *t = doc["time"]) lv_label_set_text(page.clock, t);
  if (page.open) {
    Card *c = card_by_id(page.id);
    if (!c) return page_close();  // the session ended
    page_fill_from_card(*c);
    JsonObject d = doc["det"];
    if (d && !strcmp(d["id"] | "", page.id)) page_apply_det(d);
  }
}

void ui_set_linked(bool on) {
  if (on == linked) return;
  linked = on;
  if (on) lv_obj_add_flag(offline_view, LV_OBJ_FLAG_HIDDEN);
  else    lv_obj_clear_flag(offline_view, LV_OBJ_FLAG_HIDDEN);
}

