#include <Arduino.h>
#include <NimBLEDevice.h>

const int RELAY1 = 15, RELAY2 = 16;   // relays switch ON when the pin is LOW

class ScanCB : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice* d) override {
    if (d->haveName())
      Serial.printf("%-28s %4d dBm  %s\n", d->getName().c_str(),
                    d->getRSSI(), d->getAddress().toString().c_str());
  }
};

void setup() {
  Serial.begin(115200);
  digitalWrite(RELAY1, HIGH); digitalWrite(RELAY2, HIGH);   // off before enabling
  pinMode(RELAY1, OUTPUT);    pinMode(RELAY2, OUTPUT);
  delay(1000);

  NimBLEDevice::init("");
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(new ScanCB(), false);
  scan->setActiveScan(true);
  scan->setInterval(100);
  scan->setWindow(99);
  Serial.println("Scanning for named BLE devices...");
}

void loop() {
  static bool on = false;
  on = !on;
  digitalWrite(RELAY1, on ? LOW : HIGH);          // relay 1 + LED toggle every scan
  Serial.printf("---- relay 1 %s ----\n", on ? "ON" : "OFF");
  NimBLEDevice::getScan()->start(5, false);       // scan 5 s
  NimBLEDevice::getScan()->clearResults();
}