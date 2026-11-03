#include "board.h"
#include <lvgl.h>
#include <Wire.h>
#include <Arduino_GFX_Library.h>
#include <TouchDrvGT911.hpp>
#include <mbedtls/base64.h>
#include <WS_CH32_IO.h>
#include <Preferences.h>
#include "ble_link.h"

// ---- pins (Waveshare ESP32-S3-Touch-LCD-4 V4.0) -----------------------------
// Source: github.com/waveshareteam/ESP32-S3-Touch-LCD-4, branch main (V4.0), commit aa604c1,
// examples/arduino/09_LVGL_Widgets/09_LVGL_Widgets.ino and hardware/HARDWARE_REFERENCE.md.
// The RGB pins and porches below are unchanged from V3.
#define PIN_I2C_SDA 15     // shared I2C: CH32V003 0x24, GT911 0x5D/0x14, RTC 0x51
#define PIN_I2C_SCL 7
#define PIN_PWRKEY 16     // power button, low = pressed (found by probing, see board_poll)
#define PANEL_ROTATION 2   // as in Waveshare's example: board is mounted upside down vs panel

static Arduino_DataBus *bus = new Arduino_SWSPI(
    GFX_NOT_DEFINED /* DC */, 42 /* CS */, 2 /* SCK */, 1 /* MOSI */, GFX_NOT_DEFINED /* MISO */);

static Arduino_ESP32RGBPanel *rgbpanel = new Arduino_ESP32RGBPanel(
    40 /* DE */, 39 /* VSYNC */, 38 /* HSYNC */, 41 /* PCLK */,
    46 /* R0 */, 3 /* R1 */, 8 /* R2 */, 18 /* R3 */, 17 /* R4 */,
    14 /* G0 */, 13 /* G1 */, 12 /* G2 */, 11 /* G3 */, 10 /* G4 */, 9 /* G5 */,
    5 /* B0 */, 45 /* B1 */, 48 /* B2 */, 47 /* B3 */, 21 /* B4 */,
    1 /* hsync_polarity */, 10 /* hsync_front_porch */, 8 /* hsync_pulse_width */, 50 /* hsync_back_porch */,
    1 /* vsync_polarity */, 10 /* vsync_front_porch */, 8 /* vsync_pulse_width */, 20 /* vsync_back_porch */);

static Arduino_RGB_Display *gfx = new Arduino_RGB_Display(
    DECK_W, DECK_H, rgbpanel, PANEL_ROTATION, true /* auto_flush */,
    bus, GFX_NOT_DEFINED /* RST */, st7701_type1_init_operations, sizeof(st7701_type1_init_operations));

static TouchDrvGT911 touch;
static bool touch_ok = false;

// ---- LVGL glue ----------------------------------------------------------------
static lv_disp_draw_buf_t draw_buf;

static void disp_flush(lv_disp_drv_t *disp, const lv_area_t *a, lv_color_t *px) {
  uint32_t w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
#if (LV_COLOR_16_SWAP != 0)
  gfx->draw16bitBeRGBBitmap(a->x1, a->y1, (uint16_t *)&px->full, w, h);
#else
  gfx->draw16bitRGBBitmap(a->x1, a->y1, (uint16_t *)&px->full, w, h);
#endif
  lv_disp_flush_ready(disp);
}

// injected tap: reported as pressed for a few reads, then released
static volatile int inj_x = -1, inj_y = -1, inj_reads = 0;

void board_inject_tap(int x, int y) {
  inj_x = constrain(x, 0, DECK_W - 1);
  inj_y = constrain(y, 0, DECK_H - 1);
  inj_reads = 6;  // ~60 ms at LV_INDEV_DEF_READ_PERIOD 10
}

static void touch_read(lv_indev_drv_t *, lv_indev_data_t *data) {
  if (inj_reads > 0) {
    inj_reads = inj_reads - 1;  // not --: C++20 deprecates it on volatile
    data->point.x = inj_x;
    data->point.y = inj_y;
    data->state = inj_reads > 0 ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
    return;
  }
  static int16_t xs[5], ys[5];
  static bool was_down = false;  // log edges only, so `deck logs` shows each real touch once
  if (touch_ok && touch.getPoint(xs, ys, 1) > 0) {
    int16_t x = xs[0], y = ys[0];
    switch (gfx->getRotation()) {  // same mapping as Waveshare's example
      case 1: x = ys[0]; y = gfx->height() - xs[0]; break;
      case 2: x = gfx->width() - xs[0]; y = gfx->height() - ys[0]; break;
      case 3: x = gfx->width() - ys[0]; y = xs[0]; break;
      default: break;
    }
    data->point.x = x;
    data->point.y = y;
    data->state = LV_INDEV_STATE_PR;
    if (!was_down) Serial.printf("[touch] down raw %d,%d -> %d,%d\n", xs[0], ys[0], x, y);
    was_down = true;
  } else {
    data->state = LV_INDEV_STATE_REL;
    if (was_down) Serial.printf("[touch] up at %d,%d\n", data->point.x, data->point.y);
    was_down = false;
  }
}

// GT911 answers on 0x5D or 0x14 depending on its INT level at reset, so look for both
// instead of hard-coding one (vendor V4 example: i2c_scan() + init_gt911_with_probe()).
static uint8_t probe_gt911_addr() {
  for (uint8_t a : {GT911_SLAVE_ADDRESS_L, GT911_SLAVE_ADDRESS_H}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) return a;
  }
  return 0;
}

// Same sequence as the vendor's WS_CH32_IO::initDisplayPower(), except SYS_EN stays high the
// whole time. The vendor writes 0x00 for 200 ms to reset the panel, which also drops SYS_EN:
// on battery that is the power latch, so the board could switch off as PWRKEY is released.
static bool ch32_init() {
  using namespace WS_CH32_IO;
  for (int attempt = 0; attempt < 3; attempt++) {
    if (!probe(Wire) || !writeRegister(Wire, REG_DIRECTION, DIR_DEFAULT) ||
        !writeRegister(Wire, REG_OUTPUT, PIN_SYS_EN)) {  // latch power, hold LCD + touch in reset
      delay(20);
      continue;
    }
    delay(200);
    if (!writeRegister(Wire, REG_OUTPUT, OUT_DISPLAY_ON)) { delay(20); continue; }
    delay(200);
    return true;
  }
  return false;
}

void board_init() {
  // V4: the CH32V003 holds LCD reset, touch reset and SYS_EN, so it must come up before the
  // display and touch. If this fails, expect a blank screen and no touch.
  WS_CH32_IO::recoverI2CBus(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(WS_CH32_IO::DEFAULT_I2C_FREQ);
  delay(20);
  bool ch32_ok = ch32_init();
  Serial.printf("[board] CH32V003 %s\n", ch32_ok ? "ok" : "NOT FOUND (check shared I2C)");
  uint8_t pwm = 0;
  if (ch32_ok && WS_CH32_IO::readRegister(Wire, WS_CH32_IO::REG_PWM, &pwm)) Serial.printf("[board] backlight pwm at boot %u\n", pwm);
  pinMode(PIN_PWRKEY, INPUT);  // pulled up on the board

  // Vendor V4: touch reset goes through the CH32, so no RST/INT pins here (polled).
  uint8_t tp_addr = probe_gt911_addr();
  if (tp_addr) {
    touch.setPins(-1, -1);
    touch_ok = touch.begin(Wire, tp_addr, PIN_I2C_SDA, PIN_I2C_SCL);
  }
  if (touch_ok) touch.setMaxTouchPoint(1);
  Serial.printf("[board] GT911 touch %s at 0x%02X\n", touch_ok ? "ok" : "NOT FOUND", tp_addr);

  if (!gfx->begin()) Serial.println("[board] display init FAILED");
  // After the display: the RGB panel's bounce buffers need internal DMA RAM, and BLE started
  // first left too little (boot loop, 2026-10-29). Gotcha: the radio writes its calibration to
  // flash on its very first boot, which shifts the panel once; it was already stored on this board.
  ble_begin();
  gfx->fillScreen(0x0000);

  lv_init();
  const uint32_t n = DECK_W * DECK_H / 8;
  // Internal RAM renders faster, but on core 3.3 the RGB bounce buffers + LV_MEM_SIZE leave too
  // little of it. disp_flush is a CPU copy into the PSRAM framebuffer, so PSRAM works too.
  Serial.printf("[board] internal heap free %u, largest block %u\n",
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  const size_t bytes = n * sizeof(lv_color_t);
  lv_color_t *b1 = (lv_color_t *)heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  lv_color_t *b2 = (lv_color_t *)heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  const char *where = "internal";
  if (!b1 || !b2) {
    heap_caps_free(b1);
    heap_caps_free(b2);
    b1 = (lv_color_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    b2 = (lv_color_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    where = "PSRAM";
  }
  if (!b1 || !b2) Serial.println("[board] draw buffer alloc FAILED");
  else Serial.printf("[board] draw buffers 2 x %u bytes in %s\n", bytes, where);
  lv_disp_draw_buf_init(&draw_buf, b1, b2, n);

  static lv_disp_drv_t disp_drv;
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res = DECK_W;
  disp_drv.ver_res = DECK_H;
  disp_drv.flush_cb = disp_flush;
  disp_drv.draw_buf = &draw_buf;
  lv_disp_drv_register(&disp_drv);

  static lv_indev_drv_t indev_drv;
  lv_indev_drv_init(&indev_drv);
  indev_drv.type = LV_INDEV_TYPE_POINTER;
  indev_drv.read_cb = touch_read;
  lv_indev_drv_register(&indev_drv);

  Serial.printf("[board] ready, LVGL %d.%d.%d, PSRAM free %u\n",
                lv_version_major(), lv_version_minor(), lv_version_patch(), ESP.getFreePsram());
}

// Battery voltage through the CH32's ADC (1/3 divider). Takes ~20 ms, so poll it slowly.
void board_set_backlight(uint8_t raw) { WS_CH32_IO::setPwm(Wire, raw); }

float board_battery_volts() {
  float v;
  return WS_CH32_IO::readBatteryVoltage(Wire, &v, nullptr, 4) ? v : -1;
}

// Buzzer: BEE_EN on the CH32's outputs, in the same register as SYS_EN (the battery power latch).
// Always write the full known value so a beep can never drop SYS_EN.
static int beeps_left = 0, beep_on = 0, beep_off = 0;
static bool beeping = false, muted = false, mute_loaded = false;
static uint32_t beep_next = 0;

static void buzzer(bool on) {
  using namespace WS_CH32_IO;
  writeRegister(Wire, REG_OUTPUT, on ? (OUT_DISPLAY_ON | PIN_BEE_EN) : OUT_DISPLAY_ON);
  beeping = on;
}

bool board_muted() {
  if (!mute_loaded) {
    Preferences p;
    p.begin("deck", true);
    muted = p.getBool("mute", false);
    p.end();
    mute_loaded = true;
  }
  return muted;
}

void board_set_muted(bool on) {
  muted = on, mute_loaded = true;
  Preferences p;
  p.begin("deck", false);
  p.putBool("mute", on);
  p.end();
  Serial.printf("[board] sound %s\n", on ? "off" : "on");
}

void board_beep(int n, int on_ms, int off_ms) {
  Serial.printf("[board] beep x%d%s\n", n, board_muted() ? " (muted)" : "");
  if (muted) return;
  beeps_left = n, beep_on = on_ms, beep_off = off_ms;
  beep_next = millis();
}

static void beep_poll() {
  if ((!beeps_left && !beeping) || (int32_t)(millis() - beep_next) < 0) return;
  if (beeping) {
    buzzer(false);
    beep_next = millis() + beep_off;
  } else {
    buzzer(true);
    beeps_left--;
    beep_next = millis() + beep_on;
  }
}

// PWRKEY reads on GPIO16, not in the vendor docs. The button
// switches the battery on in hardware; switching off is ours: hold it 2 s, the CH32 drops SYS_EN
// and the panel resets. On USB power the board can't die, so it deep-sleeps until the next press.
static const uint32_t PWR_HOLD_MS = 2000;
static void battery_poll();

static void power_off(const char *why) {
  Serial.printf("[board] power off (%s)\n", why);
  WS_CH32_IO::writeRegister(Wire, WS_CH32_IO::REG_OUTPUT, WS_CH32_IO::OUT_RESET);
  // still running = on USB. Sleep only after release, or the held key wakes it straight away.
  while (digitalRead(PIN_PWRKEY) == LOW) delay(10);
  delay(50);
  Serial.flush();
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_PWRKEY, 0);
  esp_deep_sleep_start();
}

static bool short_press = false;
bool board_short_press() {
  bool p = short_press;
  short_press = false;
  return p;
}

void board_poll() {
  battery_poll();
  beep_poll();
  static bool armed = false;  // the press that powered us on may still be held at boot: ignore it
  static uint32_t down_at = 0;
  if (digitalRead(PIN_PWRKEY) == HIGH) {
    if (armed && down_at && millis() - down_at >= 30) short_press = true;  // 30 ms: contact bounce
    armed = true;
    down_at = 0;
    return;
  }
  if (!armed) return;
  if (!down_at) down_at = millis();
  else if (millis() - down_at >= PWR_HOLD_MS) power_off("PWRKEY held");
}

// Low battery: the cell's own protection cuts at ~2.9 V, which wears it. Switch off at 3.4 V
// instead (the last ~30 min of an 8.7 h run). The ADC wobbles by ~50 mV, so it takes 3 low
// readings in a row. On USB, charging lifts the reading above 3.4 V within seconds (seen: a
// flat cell read 3.77 V just after plugging in), so it doesn't trip there.
static const float BAT_OFF_V = 3.40f;
static const uint32_t BAT_EVERY_MS = 10000;

static void battery_poll() {
  static uint32_t last = 0;
  static int low = 0;
  if (last && millis() - last < BAT_EVERY_MS) return;
  last = millis();
  float v = board_battery_volts();
  Serial.printf("[board] battery %.2f V\n", v);
  low = (v > 0 && v < BAT_OFF_V) ? low + 1 : 0;
  if (low >= 3) power_off("battery low");
}

// ---- screenshot ---------------------------------------------------------------
// Protocol: "SNAP:BEGIN <w> <h> <rotation>" then one "SNAP:<row>:<base64 RGB565 LE>" per
// row of the raw framebuffer (panel orientation), then "SNAP:END". deckd turns it into a PNG.
void *board_alloc_big(size_t bytes) {
  void *p = heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM);
  if (!p) Serial.printf("[board] PSRAM alloc of %u bytes FAILED\n", (unsigned)bytes);
  return p;
}

void board_dump_framebuffer() {
  lv_refr_now(NULL);
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) { Serial.println("SNAP:ERR no framebuffer"); return; }
  static unsigned char out[1400];
  Serial.printf("SNAP:BEGIN %d %d %d\n", DECK_W, DECK_H, PANEL_ROTATION);
  for (int y = 0; y < DECK_H; y++) {
    size_t olen = 0;
    mbedtls_base64_encode(out, sizeof(out), &olen, (const unsigned char *)(fb + y * DECK_W), DECK_W * 2);
    Serial.printf("SNAP:%d:", y);
    Serial.write(out, olen);
    Serial.write('\n');
  }
  Serial.println("SNAP:END");
}
