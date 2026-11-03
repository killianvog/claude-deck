#include "ble_link.h"
#include <BLEDevice.h>
#include <BLEServer.h>
#include <freertos/stream_buffer.h>

// Nordic UART Service UUIDs. deckd scans for the service UUID, not the name.
#define NUS_SERVICE "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define NUS_RX      "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  // Mac -> deck (write)
#define NUS_TX      "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  // deck -> Mac (notify)

static BLEServer *server;
static BLECharacteristic *tx;
static StreamBufferHandle_t rx_buf;   // written by the NimBLE task, read from loop()
static volatile bool connected = false;
static volatile uint16_t mtu = 23;    // ATT default until the Mac negotiates more

struct ServerCb : BLEServerCallbacks {
  void onConnect(BLEServer *) override {
    connected = true;
    Serial.println("[ble] connected");
  }
  void onDisconnect(BLEServer *) override {
    connected = false;
    mtu = 23;
    Serial.println("[ble] disconnected");
  }
  void onMtuChanged(BLEServer *, ble_gap_conn_desc *, uint16_t m) override { mtu = m; }
};

struct RxCb : BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    // A full buffer drops bytes; the line parser then drops the broken line and the
    // next 3 s heartbeat carries the whole state again.
    xStreamBufferSend(rx_buf, c->getData(), c->getLength(), 0);
  }
};

// Gotcha: the radio stores its calibration in NVS on the first boot after a flash. Flash writes
// shift the RGB panel (see CLAUDE.md), so this has to run before board_init() starts the display.
void ble_begin() {
  rx_buf = xStreamBufferCreate(8192, 1);
  BLEDevice::init(DECK_BLE_NAME);
  if (!BLEDevice::getInitialized()) {  // e.g. out of internal RAM: keep running on USB only
    Serial.println("[ble] init FAILED, USB only");
    return;
  }
  BLEDevice::setMTU(247);
  server = BLEDevice::createServer();
  server->setCallbacks(new ServerCb());
  server->advertiseOnDisconnect(true);

  BLEService *svc = server->createService(NUS_SERVICE);
  tx = svc->createCharacteristic(NUS_TX, BLECharacteristic::PROPERTY_NOTIFY);
  BLECharacteristic *rx = svc->createCharacteristic(
      NUS_RX, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new RxCb());
  svc->start();

  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(NUS_SERVICE);
  adv->setScanResponse(true);  // the name goes in the scan response, the 128-bit UUID fills the ad
  BLEDevice::startAdvertising();
  Serial.println("[ble] advertising as \"" DECK_BLE_NAME "\"");
}

size_t ble_read(char *buf, size_t max) {
  return rx_buf ? xStreamBufferReceive(rx_buf, buf, max, 0) : 0;
}

bool ble_connected() { return connected; }

void ble_write_line(const char *s, size_t n) {
  if (!connected) return;
  size_t chunk = mtu > 3 ? mtu - 3 : 20;
  // deckd reassembles lines on '\n', so splitting across notifications is fine
  for (size_t i = 0; i < n; i += chunk) {
    tx->setValue((uint8_t *)s + i, min(chunk, n - i));
    tx->notify();
  }
  tx->setValue((uint8_t *)"\n", 1);
  tx->notify();
}
