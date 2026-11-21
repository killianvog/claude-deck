#pragma once
// Rendering only. Call from loop() context (same task as lv_timer_handler).
#include <ArduinoJson.h>

void ui_set_theme(const char *name);  // paper | night | blue | graphite, before ui_create()
void ui_create();
void ui_apply_state(JsonDocument &doc);   // {"t":"state","time","s":[{id,n,st,d},...],"det":{...}}
void ui_open_agent(const char *id);       // show that agent's page (card tap, or {"t":"open"})
void ui_set_linked(bool on);              // "Waiting for Mac" overlay when false
void ui_toast(const char *text);          // wakes the screen and shows text for a moment
