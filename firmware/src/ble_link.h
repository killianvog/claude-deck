#pragma once
// Bluetooth LE link to deckd: the same JSON lines as USB serial, over the Nordic UART Service
// (NUS, a de-facto standard "serial over BLE"). The Mac writes to RX, the deck notifies on TX.
#include <Arduino.h>

#define DECK_BLE_NAME "Claude Deck"

void ble_begin();                              // call before board_init(), see ble_link.cpp
size_t ble_read(char *buf, size_t max);        // bytes the Mac wrote since the last call
void ble_write_line(const char *s, size_t n);  // sends s + '\n'; no-op when nothing is connected
bool ble_connected();
