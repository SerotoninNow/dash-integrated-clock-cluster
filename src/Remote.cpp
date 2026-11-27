#include "Remote.h"
#include "config.h"
#include <NimBLEDevice.h>

namespace {

const size_t CMD_LEN = 64;
QueueHandle_t cmdQueue;
NimBLECharacteristic* statusChr = nullptr;
volatile bool isConnected = false;
volatile bool disconnectFlag = false;

class ServerCB : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer*) override { isConnected = true; }
  void onDisconnect(NimBLEServer*) override {
    isConnected = false;
    disconnectFlag = true;
    NimBLEDevice::startAdvertising();
  }
};

class CmdCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c) override {
    std::string v = c->getValue();
    char buf[CMD_LEN] = {0};
    strncpy(buf, v.c_str(), CMD_LEN - 1);
    xQueueSend(cmdQueue, buf, 0);
  }
};

}  // namespace

namespace Remote {

void begin() {
  cmdQueue = xQueueCreate(16, CMD_LEN);

  NimBLEDevice::init(BLE_NAME);
  NimBLEDevice::setMTU(247);
  NimBLEServer* srv = NimBLEDevice::createServer();
  srv->setCallbacks(new ServerCB());

  NimBLEService* svc = srv->createService(BLE_SVC_UUID);
  NimBLECharacteristic* cmd = svc->createCharacteristic(
      BLE_CMD_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  cmd->setCallbacks(new CmdCB());
  statusChr = svc->createCharacteristic(
      BLE_STATUS_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  svc->start();

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SVC_UUID);
  adv->setScanResponse(true);
  adv->start();
}

bool poll(char* out, size_t len) {
  char buf[CMD_LEN];
  if (xQueueReceive(cmdQueue, buf, 0) != pdTRUE) return false;
  strncpy(out, buf, len - 1);
  out[len - 1] = 0;
  return true;
}

void publish(const String& status) {
  if (!statusChr) return;
  statusChr->setValue((const uint8_t*)status.c_str(), status.length());
  if (isConnected) statusChr->notify();
}

bool connected() { return isConnected; }

bool justDisconnected() {
  if (!disconnectFlag) return false;
  disconnectFlag = false;
  return true;
}

}  // namespace Remote
