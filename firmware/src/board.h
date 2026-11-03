#pragma once
// Board layer: CH32V003 IO helper, display (ST7701 RGB), touch (GT911), LVGL 8.4 glue.
// Pin map, init order and panel timings come from Waveshare's V4.0 example 09_LVGL_Widgets.
#include <Arduino.h>

#define DECK_W 480
#define DECK_H 480

void board_init();                    // CH32 + display + touch + LVGL; call once in setup()
void board_inject_tap(int x, int y);  // simulate a finger tap (used by `deck tap`)
void board_dump_framebuffer();        // stream the screen as SNAP: lines (used by `deck snap`)
float board_battery_volts();          // battery voltage, -1 if the CH32 didn't answer
void board_poll();                     // call every loop(); PWRKEY long press and low battery = off, beeps
void board_set_backlight(uint8_t raw); // CH32 PWM register, written as is
void board_beep(int n, int on_ms, int off_ms);  // n beeps, played by board_poll() without blocking
bool board_muted();                    // beeps off, kept in flash across reboots
void board_set_muted(bool on);
bool board_short_press();              // PWRKEY tapped (released before the 2 s power-off hold), once
void *board_alloc_big(size_t bytes);  // PSRAM buffer for the UI (robot canvases); internal RAM is tight
