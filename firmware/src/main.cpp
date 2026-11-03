// Agents deck firmware entry point. Keep this file tiny: board.cpp = hardware,
// protocol.cpp = USB serial link, ui.cpp = LVGL screens.
#include <Arduino.h>
#include <lvgl.h>
#include "board.h"
#include "protocol.h"
#include "ui.h"

void setup() {
  proto_begin();
  board_init();
  ui_create();
}

void loop() {
  board_poll();
  if (board_short_press()) {  // power key tap: sound on/off
    bool off = !board_muted();
    board_set_muted(off);
    ui_toast(off ? "SOUND OFF" : "SOUND ON");
    if (!off) board_beep(2, 15, 90);
  }
  proto_poll();
  lv_timer_handler();
  delay(5);
}
