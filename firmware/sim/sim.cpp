// Desktop simulator: renders the real ui.cpp + protocol.cpp with LVGL on the Mac, no board needed.
// usage: sim <out_prefix> [state.json ...]  -> <out_prefix>-offline.raw, <out_prefix>-<n>.raw (RGB565 480x480)
// SIM_FRAMES=N adds <out_prefix>-anim-<k>.raw frames of the last state.
// Driven by `tools/deck preview`, which turns the .raw files into PNGs.
#include <Arduino.h>
#include <lvgl.h>
#include <fstream>
#include <iterator>
#include "ui.h"
#include "protocol.h"
#include "board.h"

FakeSerial Serial;
static uint16_t fb[DECK_W * DECK_H];
void board_inject_tap(int, int) {}
void board_dump_framebuffer() {}
void board_set_backlight(uint8_t) {}
void board_beep(int, int, int) {}
void *board_alloc_big(size_t n) { return calloc(1, n); }
size_t ble_read(char *, size_t) { return 0; }
void ble_write_line(const char *, size_t) {}

static void flush(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *p) {
  for (int y = a->y1; y <= a->y2; y++)
    for (int x = a->x1; x <= a->x2; x++) fb[y * DECK_W + x] = (p++)->full;
  lv_disp_flush_ready(d);
}
static void run(int ms) {
  for (int i = 0; i < ms / 5; i++) { lv_tick_inc(5); proto_poll(); lv_timer_handler(); }
}
static void dump(const std::string &f) {
  std::ofstream o(f, std::ios::binary);
  o.write((const char *)fb, sizeof fb);
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: sim <out_prefix> [state.json ...]\n"); return 2; }
  std::string pre = argv[1];
  lv_init();
  static lv_disp_draw_buf_t db;
  static lv_color_t buf[DECK_W * 60];
  lv_disp_draw_buf_init(&db, buf, NULL, DECK_W * 60);
  static lv_disp_drv_t dd;
  lv_disp_drv_init(&dd);
  dd.hor_res = DECK_W; dd.ver_res = DECK_H; dd.flush_cb = flush; dd.draw_buf = &db;
  lv_disp_drv_register(&dd);

  proto_begin();
  if (const char *th = getenv("DECK_THEME")) ui_set_theme(th);
  ui_create();
  run(200);
  dump(pre + "-offline.raw");
  std::string last;  // resent during SIM_FRAMES, like deckd's heartbeat, so the link never times out
  for (int i = 2; i < argc; i++) {
    std::ifstream f(argv[i]);
    std::string s((std::istreambuf_iterator<char>(f)), {});
    s.erase(std::remove(s.begin(), s.end(), '\n'), s.end());
    // fixtures may omit "t" and "time"
    if (s.find("\"t\"") == std::string::npos) s = "{\"t\":\"state\",\"time\":\"12:34\"," + s.substr(s.find('{') + 1);
    Serial.in += s + "\n";
    last = s;
    // "_open":"<id>" shows that agent's page, as a card tap would
    size_t o = s.find("\"_open\":\"");
    if (o != std::string::npos) {
      o += 9;
      Serial.in += "{\"t\":\"open\",\"id\":\"" + s.substr(o, s.find('"', o) - o) + "\"}\n" + s + "\n";
    }
    run(400);
    dump(pre + "-" + std::to_string(i - 1) + ".raw");
  }
  // SIM_FRAMES=N: then N more frames of the last state, 66 ms apart (for `tools/deck gif`)
  int frames = getenv("SIM_FRAMES") ? atoi(getenv("SIM_FRAMES")) : 0;
  for (int k = 0; k < frames; k++) {
    if (k % 15 == 0 && !last.empty()) Serial.in += last + "\n";
    run(66);
    dump(pre + "-anim-" + std::to_string(k) + ".raw");
  }
  fputs(Serial.out.c_str(), stdout);
  return 0;
}
