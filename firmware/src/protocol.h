#pragma once
// Protocol with deckd.py: JSON lines over USB serial (115200 nominal, native USB ignores baud)
// or Bluetooth LE (ble_link.h). Same messages on both; logs and SNAP: lines are USB only.
//
// Mac -> device                         device -> Mac
//   {"t":"state",...}   render state       {"cmd":"hello","fw":<build unix time>}
//   {"t":"ping"}        reply hello        {"cmd":"watch","id":"<session>"}   agent page opened ("" = closed):
//   {"t":"tap","x":..,"y":..}  fake touch, USB only                            deckd adds "det" for it to each state
//   {"t":"snap"}        dump screen        {"cmd":"focus","id":"<session>"}   "open on Mac": its Orca tab
//   {"t":"open","id"}   show agent page    {"cmd":"interrupt","id":"<session>"} Esc in its terminal
//   {"t":"beep","n","on","off"}  n beeps (ms)
//                                          {"cmd":"answer","id","q":<prompt>,"o":<option>}
//                                                answer button: deckd types it if that prompt is still open
//                                                (a suggested reply too: its "q" comes from the same counter)
//                                          {"cmd":"clear"}                    clear finished (no gesture sends it now)
//                                          SNAP:... lines (see board.cpp)
// Any other output (Serial.printf logs) is plain text; deckd keeps it for `deck logs`.

void proto_begin();
void proto_poll();                                  // call every loop()
void proto_send_cmd(const char *cmd, const char *id);
void proto_send_answer(const char *id, int32_t q, int o);
