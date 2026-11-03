#include <Arduino.h>
#include <ArduinoJson.h>
#include "protocol.h"
#include "ui.h"
#include "board.h"
#include "ble_link.h"

#ifndef DECK_FW_BUILD
#define DECK_FW_BUILD 0
#endif

static const uint32_t LINK_TIMEOUT_MS = 8000;  // deckd heartbeats every 3 s
static uint32_t last_rx = 0;
static bool linked = false;

static void send_doc(JsonDocument &d) {
  char line[160];
  size_t n = serializeJson(d, line, sizeof(line));
  // deckd talks over one link at a time; whichever it is, it gets the reply
  Serial.write((const uint8_t *)line, n);
  Serial.print('\n');
  ble_write_line(line, n);
}

void proto_send_cmd(const char *cmd, const char *id) {
  JsonDocument d;
  d["cmd"] = cmd;
  if (id) d["id"] = id;
  if (!strcmp(cmd, "hello")) d["fw"] = (uint32_t)DECK_FW_BUILD;
  send_doc(d);
}

void proto_send_answer(const char *id, int32_t q, int o) {
  JsonDocument d;
  d["cmd"] = "answer";
  d["id"] = id;
  d["q"] = q;
  d["o"] = o;
  send_doc(d);
}

void proto_begin() {
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  Serial.printf("[deck] firmware build %u\n", (unsigned)DECK_FW_BUILD);
  proto_send_cmd("hello", nullptr);
}

static void handle(JsonDocument &doc, bool usb) {
  const char *t = doc["t"] | "";
  if (!strcmp(t, "state")) {
    last_rx = millis();
    if (!linked) { linked = true; ui_set_linked(true); }
    ui_apply_state(doc);
  } else if (!strcmp(t, "ping")) {
    last_rx = millis();
    proto_send_cmd("hello", nullptr);
  } else if (!strcmp(t, "tap")) {
    // BLE has no pairing: anyone in range could connect and "tap" ALLOW on a prompt. USB only.
    if (!usb) { Serial.println("[deck] tap over BLE ignored"); return; }
    board_inject_tap(doc["x"] | 0, doc["y"] | 0);
    Serial.printf("[deck] injected tap %d,%d\n", (int)(doc["x"] | 0), (int)(doc["y"] | 0));
  } else if (!strcmp(t, "bl")) {
    board_set_backlight(doc["v"] | 255);
    Serial.printf("[deck] backlight pwm %d\n", (int)(doc["v"] | 255));
  } else if (!strcmp(t, "beep")) {
    board_beep(doc["n"] | 1, doc["on"] | 80, doc["off"] | 80);
  } else if (!strcmp(t, "open")) {
    ui_open_agent(doc["id"] | "");
  } else if (!strcmp(t, "snap")) {
    board_dump_framebuffer();
  } else {
    Serial.printf("[deck] unknown message t=%s\n", t);
  }
}

// One JSON-lines assembler per link, so bytes from USB and BLE never mix in a line.
struct LineIn {
  bool usb;
  char buf[4096];
  size_t len = 0;
  void feed(char ch) {
    if (ch == '\r') return;
    if (ch != '\n') {
      if (len < sizeof(buf) - 1) buf[len++] = ch;
      else len = 0;  // overlong line: drop
      return;
    }
    buf[len] = 0;
    size_t l = len;
    len = 0;
    if (l == 0 || buf[0] != '{') return;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, buf, l);
    if (err) { Serial.printf("[deck] bad json: %s\n", err.c_str()); return; }
    handle(doc, usb);
  }
};

void proto_poll() {
  static LineIn usb{true}, ble{false};
  while (Serial.available()) usb.feed((char)Serial.read());
  char chunk[256];
  size_t n;
  while ((n = ble_read(chunk, sizeof(chunk))) > 0)
    for (size_t i = 0; i < n; i++) ble.feed(chunk[i]);
  if (linked && millis() - last_rx > LINK_TIMEOUT_MS) {
    linked = false;
    ui_set_linked(false);
  }
}
